#include "app_rtos.h"

#include "osal_debug.h"
#include "soc_osal.h"
#include "systick.h"

static void enqueue_ack(uint8_t seq, uint8_t cmd, uint8_t result, uint8_t led_state)
{
    uint8_t tx[PROTO_MAX_FRAME];
    size_t n = proto_encode_ack(seq, NODE_ID, cmd, result, led_state, tx, sizeof(tx));
    if (n == 0u) {
        return;
    }
    if (!app_tx_enqueue(tx, (uint16_t)n, PROTO_TYPE_ACK, seq, true)) {
        osal_printk("WLWTXJS: tx queue full drop ack seq=%u\r\n", (unsigned)seq);
    }
}

static void enqueue_query_report(uint8_t seq, const ProtoReport *snap)
{
    uint8_t tx[PROTO_MAX_FRAME];
    size_t n = proto_encode_report(seq, NODE_ID, snap, tx, sizeof(tx));
    if (n == 0u) {
        return;
    }
    if (!app_tx_enqueue(tx, (uint16_t)n, PROTO_TYPE_REPORT, seq, true)) {
        osal_printk("WLWTXJS: tx queue full drop query seq=%u\r\n", (unsigned)seq);
    }
}

static void handle_control(const ProtoFrame *frame, uint64_t now_ms, ProtoDedup *dedup)
{
    uint8_t cmd = frame->data[0];
    uint8_t result;
    uint8_t led_state = PROTO_LED_OFF;

    /* 命中去重缓存说明是网关重发的同一命令，直接重发上次应答，不重复写 GPIO。 */
    if (proto_dedup_lookup(dedup, now_ms, frame->seq, cmd, &result, &led_state)) {
        osal_printk("WLWTXJS: dedup hit seq=%u cmd=0x%02x res=%u led=%u\r\n",
                    (unsigned)frame->seq, (unsigned)cmd, (unsigned)result, (unsigned)led_state);
        enqueue_ack(frame->seq, cmd, result, led_state);
        return;
    }

    if (cmd == PROTO_CMD_LED_ON) {
        result = app_state_set_led(true, &led_state) ? PROTO_RES_OK : PROTO_RES_FAILED;
    } else if (cmd == PROTO_CMD_LED_OFF) {
        result = app_state_set_led(false, &led_state) ? PROTO_RES_OK : PROTO_RES_FAILED;
    } else {
        ProtoReport snap;
        app_state_snapshot(&snap);
        led_state = snap.led;
        result = PROTO_RES_UNSUPPORTED;
    }

    /* 先写去重缓存再投递应答，确保首包应答丢失时重发仍能命中缓存。 */
    proto_dedup_store(dedup, now_ms, frame->seq, cmd, result, led_state);
    enqueue_ack(frame->seq, cmd, result, led_state);
    osal_printk("WLWTXJS: ctrl seq=%u cmd=0x%02x res=%u led=%u\r\n",
                (unsigned)frame->seq, (unsigned)cmd, (unsigned)result, (unsigned)led_state);
}

static void handle_frame(const ProtoFrame *frame, uint64_t now_ms, ProtoDedup *dedup)
{
    if (frame->node_id != NODE_ID) {
        return;
    }
    if (frame->type == PROTO_TYPE_QUERY) {
        ProtoReport snap;
        app_state_snapshot(&snap);
        enqueue_query_report(frame->seq, &snap);
        osal_printk("WLWTXJS: query seq=%u temp10=%d hum=%u door=%u led=%u\r\n",
                    (unsigned)frame->seq, (int)snap.temp10, (unsigned)snap.humidity,
                    (unsigned)snap.door, (unsigned)snap.led);
        return;
    }
    if (frame->type == PROTO_TYPE_CONTROL && frame->len == PROTO_LEN_CONTROL) {
        handle_control(frame, now_ms, dedup);
    }
}

int app_proto_rx_task(void *arg)
{
    (void)arg;
    /* 解析器与去重缓存仅由本任务独占，无需额外加锁。 */
    ProtoParser parser;
    ProtoDedup dedup;
    proto_parser_init(&parser);
    proto_dedup_init(&dedup);

    AppRxChunk chunk;
    for (;;) {
        if (!app_rx_pop(&chunk)) {
            continue;
        }
        uint64_t now_ms = uapi_systick_get_ms();
        uint32_t prev_len = parser.err_len;
        uint32_t prev_type = parser.err_type;
        uint32_t prev_crc = parser.err_crc;

        for (uint16_t i = 0; i < chunk.len; ++i) {
            ProtoFrame frame;
            if (proto_parser_feed(&parser, chunk.data[i], &frame)) {
                handle_frame(&frame, now_ms, &dedup);
            }
        }
        if (parser.err_len != prev_len || parser.err_type != prev_type ||
            parser.err_crc != prev_crc) {
            app_state_update_parser_errs(parser.err_len, parser.err_type, parser.err_crc);
        }
    }
}
