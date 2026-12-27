#include "app_init.h"
#include "ble_service.h"
#include "board_io.h"
#include "bts_def.h"
#include "osal_debug.h"
#include "proto.h"
#include "soc_osal.h"
#include "systick.h"

#include <string.h>

#if defined(__has_include) && __has_include("board.local.h")
#include "board.local.h"
#endif

#ifndef NODE_ID
#define NODE_ID 0x01u
#endif
#ifndef OPTO_OPEN_LEVEL
#define OPTO_OPEN_LEVEL 0u
#endif
#ifndef BLE_DEVICE_NAME
#define BLE_DEVICE_NAME "H3863-01"
#endif

#define REPORT_PERIOD_MS  3000u
#define FIRST_READ_MS     1000u
#define LOOP_TICK_MS      20u
#define OPTO_DEBOUNCE_MS  30u
#define RX_CHUNK_MAX      24u
#define RX_QUEUE_DEPTH    16u

typedef struct {
    uint16_t len;
    uint8_t data[RX_CHUNK_MAX];
} RxChunk;

static unsigned long g_rx_queue = 0;
static bool g_rx_queue_ready = false;

static void on_ble_rx(const uint8_t *data, uint16_t len)
{
    if (!g_rx_queue_ready || data == NULL || len == 0u) {
        return;
    }
    /* BLE 回调只复制到有界队列，收满时不阻塞回调。组帧与 GPIO 操作交给监控任务。 */
    uint16_t offset = 0u;
    while (offset < len) {
        RxChunk chunk = { 0 };
        uint16_t part = (uint16_t)(len - offset);
        if (part > RX_CHUNK_MAX) {
            part = RX_CHUNK_MAX;
        }
        chunk.len = part;
        memcpy(chunk.data, data + offset, part);
        (void)osal_msg_queue_write_copy(g_rx_queue, &chunk, sizeof(chunk), 0);
        offset = (uint16_t)(offset + part);
    }
}

static void send_report(uint8_t seq, const ProtoReport *report)
{
    uint8_t tx[PROTO_MAX_FRAME];
    size_t n = proto_encode_report(seq, NODE_ID, report, tx, sizeof(tx));
    if (n == 0u) {
        return;
    }
    if (ble_service_is_ready_to_notify()) {
        errcode_t rc = ble_service_notify(tx, (uint16_t)n);
        if (rc != ERRCODE_BT_SUCCESS) {
            osal_printk("WLWTXJS: notify report failed rc=%d\r\n", (int)rc);
        }
    }
}

static void send_ack(uint8_t seq, uint8_t cmd, uint8_t result, uint8_t led_state)
{
    uint8_t tx[PROTO_MAX_FRAME];
    size_t n = proto_encode_ack(seq, NODE_ID, cmd, result, led_state, tx, sizeof(tx));
    if (n == 0u) {
        return;
    }
    if (ble_service_is_ready_to_notify()) {
        errcode_t rc = ble_service_notify(tx, (uint16_t)n);
        if (rc != ERRCODE_BT_SUCCESS) {
            osal_printk("WLWTXJS: notify ack failed rc=%d\r\n", (int)rc);
        }
    }
}

static void handle_control(const ProtoFrame *frame, uint64_t now_ms, ProtoDedup *dedup)
{
    uint8_t cmd = frame->data[0];
    uint8_t result;
    uint8_t led_state;

    /* 查到去重缓存说明是网关重发的同一命令，直接重发上次结果，不再操作 GPIO */
    if (proto_dedup_lookup(dedup, now_ms, frame->seq, cmd, &result, &led_state)) {
        osal_printk("WLWTXJS: dedup hit seq=%u cmd=0x%02x res=%u led=%u\r\n",
                    (unsigned)frame->seq, (unsigned)cmd, (unsigned)result, (unsigned)led_state);
        send_ack(frame->seq, cmd, result, led_state);
        return;
    }

    if (cmd == PROTO_CMD_LED_ON) {
        result = board_led_set(true) ? PROTO_RES_OK : PROTO_RES_FAILED;
    } else if (cmd == PROTO_CMD_LED_OFF) {
        result = board_led_set(false) ? PROTO_RES_OK : PROTO_RES_FAILED;
    } else {
        result = PROTO_RES_UNSUPPORTED;
    }
    led_state = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
    /* 先写入缓存再发应答；若本次 Notify 发送失败，后续收到重发命令仍可命中 */
    proto_dedup_store(dedup, now_ms, frame->seq, cmd, result, led_state);
    send_ack(frame->seq, cmd, result, led_state);
    osal_printk("WLWTXJS: ctrl seq=%u cmd=0x%02x res=%u led=%u\r\n",
                (unsigned)frame->seq, (unsigned)cmd, (unsigned)result, (unsigned)led_state);
}

static void handle_frame(const ProtoFrame *frame, uint64_t now_ms,
                         ProtoDedup *dedup, const ProtoReport *latest_report)
{
    if (frame->node_id != NODE_ID) {
        return;
    }
    if (frame->type == PROTO_TYPE_QUERY) {
        /* 查询复用最近的传感器读数，灯态按此刻的 GPIO 写入结果更新。 */
        ProtoReport snap = *latest_report;
        snap.led = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
        send_report(frame->seq, &snap);
        osal_printk("WLWTXJS: query seq=%u temp10=%d hum=%u door=%u led=%u\r\n",
                    (unsigned)frame->seq, (int)snap.temp10, (unsigned)snap.humidity,
                    (unsigned)snap.door, (unsigned)snap.led);
        return;
    }
    if (frame->type == PROTO_TYPE_CONTROL && frame->len == PROTO_LEN_CONTROL) {
        handle_control(frame, now_ms, dedup);
    }
}

static void process_rx_queue(ProtoParser *parser, uint64_t now_ms,
                             ProtoDedup *dedup, const ProtoReport *latest_report)
{
    RxChunk chunk;
    unsigned int chunk_size = sizeof(chunk);
    while (osal_msg_queue_read_copy(g_rx_queue, &chunk, &chunk_size, 0) == 0) {
        /* 解析器跨队列项保留缓冲区，所以一帧分成几段到达也能收全。 */
        for (uint16_t i = 0; i < chunk.len; ++i) {
            ProtoFrame frame;
            if (proto_parser_feed(parser, chunk.data[i], &frame)) {
                handle_frame(&frame, now_ms, dedup, latest_report);
            }
        }
        chunk_size = sizeof(chunk);
    }
}

static void sample_dht11(ProtoReport *report)
{
    uint8_t raw[5];
    int16_t temp10;
    uint8_t humidity;
    if (board_read_dht11(raw) && proto_dht11_decode(raw, &temp10, &humidity)) {
        report->temp10 = temp10;
        report->humidity = humidity;
        return;
    }
    /* 读取或校验失败时上报失败标记，避免把上次读数当成新数据。 */
    report->temp10 = PROTO_TEMP_INVALID;
    report->humidity = PROTO_HUM_INVALID;
}

static int monitor_task(void *arg)
{
    (void)arg;
    if (!board_io_init()) {
        osal_printk("WLWTXJS: sensor_gpio=init_error\r\n");
        return -1;
    }
    osal_printk("WLWTXJS: sensor_gpio=ready led_gpio=ready node_id=%u\r\n", (unsigned)NODE_ID);

    if (osal_msg_queue_create("wlw_rx", RX_QUEUE_DEPTH, &g_rx_queue, 0, sizeof(RxChunk)) != 0) {
        osal_printk("WLWTXJS: rx queue init failed\r\n");
        return -1;
    }
    g_rx_queue_ready = true;

    errcode_t ble_rc = ble_service_init(BLE_DEVICE_NAME, on_ble_rx);
    if (ble_rc != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: ble_init failed rc=%d\r\n", (int)ble_rc);
    }

    ProtoParser parser;
    ProtoOpto opto;
    ProtoDedup dedup;
    ProtoReport report = {
        .temp10 = PROTO_TEMP_INVALID,
        .humidity = PROTO_HUM_INVALID,
        .door = PROTO_DOOR_ERROR,
        .led = PROTO_LED_OFF
    };
    proto_parser_init(&parser);
    proto_opto_init(&opto, OPTO_OPEN_LEVEL, OPTO_DEBOUNCE_MS);
    proto_dedup_init(&dedup);

    uint64_t next_report_ms = uapi_systick_get_ms() + FIRST_READ_MS;
    uint8_t report_seq = 0u;

    for (;;) {
        uint64_t now_ms = uapi_systick_get_ms();
        /* 门磁每轮更新去抖状态，DHT11 到上报时间才采样。 */
        report.door = proto_opto_update(&opto, now_ms, board_read_opto());
        report.led = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;

        process_rx_queue(&parser, now_ms, &dedup, &report);

        if (now_ms >= next_report_ms) {
            next_report_ms = now_ms + REPORT_PERIOD_MS;
            sample_dht11(&report);
            report.door = opto.state;
            /* 刚处理的控灯命令可能改变了灯态，上报前再取一次。 */
            report.led = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
            send_report(report_seq, &report);
            osal_printk("WLWTXJS: report seq=%u temp10=%d hum=%u door=%u led=%u ble=%d err=%u/%u/%u\r\n",
                        (unsigned)report_seq, (int)report.temp10, (unsigned)report.humidity,
                        (unsigned)report.door, (unsigned)report.led,
                        ble_service_is_ready_to_notify() ? 1 : 0,
                        (unsigned)parser.err_len, (unsigned)parser.err_type, (unsigned)parser.err_crc);
            report_seq++;
        }

        (void)osal_msleep(LOOP_TICK_MS);
    }
}

static void wlwtxjs_entry(void)
{
    osal_printk("WLWTXJS: boot BLE-DHT11 (DHT11 GPIO12, opto GPIO11, LED GPIO2)\r\n");
    if (!osal_kthread_create(monitor_task, NULL, "WlwBle", 12288)) {
        osal_printk("WLWTXJS: task creation failed\r\n");
    }
}

app_run(wlwtxjs_entry);
