#include "app_rtos.h"

#include "ble_service.h"
#include "board_io.h"
#include "osal_debug.h"
#include "soc_osal.h"
#include "systick.h"

int app_opto_task(void *arg)
{
    (void)arg;
    ProtoOpto opto;
    proto_opto_init(&opto, OPTO_OPEN_LEVEL, APP_OPTO_DEBOUNCE_MS);

    for (;;) {
        uint64_t now_ms = uapi_systick_get_ms();
        uint8_t door = proto_opto_update(&opto, now_ms, board_read_opto());
        app_state_update_door(door);
        (void)osal_msleep(APP_OPTO_TICK_MS);
    }
}

static void sample_dht11_into_state(void)
{
    uint8_t raw[5];
    int16_t temp10 = PROTO_TEMP_INVALID;
    uint8_t humidity = PROTO_HUM_INVALID;

    /* DHT11 读取含 18 ms 起始拉低与 4 ms 关中断脉宽采样，绝不在持锁状态下调用。 */
    if (!board_read_dht11(raw) || !proto_dht11_decode(raw, &temp10, &humidity)) {
        temp10 = PROTO_TEMP_INVALID;
        humidity = PROTO_HUM_INVALID;
    }
    app_state_update_dht(temp10, humidity);
}

int app_dht_task(void *arg)
{
    (void)arg;
    /* 等待 BLE 服务就绪事件（带超时兜底，即使蓝牙初始化失败仍照常本地采样打印）。 */
    if (app_event_wait_ble_ready(APP_BLE_WAIT_MS)) {
        osal_printk("WLWTXJS: dht task synced with BLE ready\r\n");
    } else {
        osal_printk("WLWTXJS: dht task BLE wait timeout, starting local loop\r\n");
    }

    (void)osal_msleep(APP_FIRST_READ_MS);
    uint8_t report_seq = 0u;

    for (;;) {
        uint64_t cycle_start = uapi_systick_get_ms();
        sample_dht11_into_state();

        ProtoReport snap;
        AppDiagStats diag;
        app_state_snapshot(&snap);
        app_state_get_diag(&diag);

        uint8_t tx[PROTO_MAX_FRAME];
        size_t n = proto_encode_report(report_seq, NODE_ID, &snap, tx, sizeof(tx));
        if (n > 0u && ble_service_is_ready_to_notify()) {
            (void)app_tx_enqueue(tx, (uint16_t)n, PROTO_TYPE_REPORT, report_seq, false);
        }

        osal_printk("WLWTXJS: report seq=%u temp10=%d hum=%u door=%u led=%u ble=%d err=%u/%u/%u drop=%u/%u\r\n",
                    (unsigned)report_seq, (int)snap.temp10, (unsigned)snap.humidity,
                    (unsigned)snap.door, (unsigned)snap.led,
                    ble_service_is_ready_to_notify() ? 1 : 0,
                    (unsigned)diag.err_len, (unsigned)diag.err_type, (unsigned)diag.err_crc,
                    (unsigned)diag.rx_dropped, (unsigned)diag.tx_dropped);
        report_seq++;

        uint64_t elapsed = uapi_systick_get_ms() - cycle_start;
        uint32_t sleep_ms = (elapsed < APP_REPORT_PERIOD_MS)
                                ? (uint32_t)(APP_REPORT_PERIOD_MS - elapsed)
                                : 10u;
        (void)osal_msleep(sleep_ms);
    }
}
