#include "app_rtos.h"

#include <string.h>

#include "board_io.h"
#include "osal_debug.h"
#include "soc_osal.h"

/* OSAL 互斥锁与事件对象在 WS63 LiteOS 适配层初始化前须保持全零 */
static osal_mutex g_state_mutex = { 0 };
static osal_event g_sys_event = { 0 };
static unsigned long g_rx_queue = 0;
static unsigned long g_tx_queue = 0;
static volatile bool g_ipc_ready = false;

static ProtoReport g_shared_report = {
    .temp10 = PROTO_TEMP_INVALID,
    .humidity = PROTO_HUM_INVALID,
    .door = PROTO_DOOR_ERROR,
    .led = PROTO_LED_OFF
};

static AppDiagStats g_diag = { 0 };

bool app_ipc_init(void)
{
    if (osal_mutex_init(&g_state_mutex) != OSAL_SUCCESS) {
        osal_printk("WLWTXJS: state mutex init failed\r\n");
        return false;
    }
    if (osal_event_init(&g_sys_event) != OSAL_SUCCESS) {
        osal_printk("WLWTXJS: sys event init failed\r\n");
        return false;
    }
    if (osal_msg_queue_create("wlw_rx", APP_RX_QUEUE_DEPTH, &g_rx_queue,
                              0, sizeof(AppRxChunk)) != OSAL_SUCCESS) {
        osal_printk("WLWTXJS: rx queue init failed\r\n");
        return false;
    }
    if (osal_msg_queue_create("wlw_tx", APP_TX_QUEUE_DEPTH, &g_tx_queue,
                              0, sizeof(AppTxFrame)) != OSAL_SUCCESS) {
        osal_printk("WLWTXJS: tx queue init failed\r\n");
        return false;
    }
    g_shared_report.led = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
    g_ipc_ready = true;
    return true;
}

void app_state_update_door(uint8_t door)
{
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        return;
    }
    g_shared_report.door = door;
    osal_mutex_unlock(&g_state_mutex);
}

void app_state_update_dht(int16_t temp10, uint8_t humidity)
{
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        return;
    }
    g_shared_report.temp10 = temp10;
    g_shared_report.humidity = humidity;
    osal_mutex_unlock(&g_state_mutex);
}

bool app_state_set_led(bool on, uint8_t *led_after)
{
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        if (led_after != NULL) {
            *led_after = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
        }
        return false;
    }
    bool ok = board_led_set(on);
    uint8_t cur = board_led_get() ? PROTO_LED_ON : PROTO_LED_OFF;
    g_shared_report.led = cur;
    osal_mutex_unlock(&g_state_mutex);
    if (led_after != NULL) {
        *led_after = cur;
    }
    return ok;
}

void app_state_snapshot(ProtoReport *out)
{
    if (out == NULL) {
        return;
    }
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        return;
    }
    *out = g_shared_report;
    osal_mutex_unlock(&g_state_mutex);
}

void app_state_update_parser_errs(uint32_t err_len, uint32_t err_type, uint32_t err_crc)
{
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        return;
    }
    g_diag.err_len = err_len;
    g_diag.err_type = err_type;
    g_diag.err_crc = err_crc;
    osal_mutex_unlock(&g_state_mutex);
}

void app_state_get_diag(AppDiagStats *out)
{
    if (out == NULL) {
        return;
    }
    if (osal_mutex_lock(&g_state_mutex) != OSAL_SUCCESS) {
        return;
    }
    *out = g_diag;
    osal_mutex_unlock(&g_state_mutex);
}

void app_rx_push(const uint8_t *data, uint16_t len)
{
    if (!g_ipc_ready || data == NULL || len == 0u) {
        return;
    }
    /* BLE 协议栈写回调内不申请互斥锁，仅以非阻塞方式切块入队。 */
    uint16_t offset = 0u;
    while (offset < len) {
        AppRxChunk chunk = { 0 };
        uint16_t part = (uint16_t)(len - offset);
        if (part > APP_RX_CHUNK_MAX) {
            part = APP_RX_CHUNK_MAX;
        }
        chunk.len = part;
        memcpy(chunk.data, data + offset, part);
        if (osal_msg_queue_write_copy(g_rx_queue, &chunk, sizeof(chunk),
                                      OSAL_MSGQ_NO_WAIT) != OSAL_SUCCESS) {
            g_diag.rx_dropped++;
            break;
        }
        offset = (uint16_t)(offset + part);
    }
}

bool app_rx_pop(AppRxChunk *out)
{
    if (!g_ipc_ready || out == NULL) {
        return false;
    }
    unsigned int size = sizeof(*out);
    return osal_msg_queue_read_copy(g_rx_queue, out, &size,
                                    OSAL_MSGQ_WAIT_FOREVER) == OSAL_SUCCESS;
}

bool app_tx_enqueue(const uint8_t *frame, uint16_t len, uint8_t type, uint8_t seq, bool urgent)
{
    if (!g_ipc_ready || frame == NULL || len == 0u || len > PROTO_MAX_FRAME) {
        return false;
    }
    AppTxFrame item = { 0 };
    item.len = len;
    item.type = type;
    item.seq = seq;
    memcpy(item.data, frame, len);

    /* 控制应答与状态查询采用队头插队，避免排在周期上报帧之后。 */
    int rc;
    if (urgent) {
        rc = osal_msg_queue_write_head_copy(g_tx_queue, &item, sizeof(item), OSAL_MSGQ_NO_WAIT);
    } else {
        rc = osal_msg_queue_write_copy(g_tx_queue, &item, sizeof(item), OSAL_MSGQ_NO_WAIT);
    }
    if (rc != OSAL_SUCCESS) {
        if (osal_mutex_lock(&g_state_mutex) == OSAL_SUCCESS) {
            g_diag.tx_dropped++;
            osal_mutex_unlock(&g_state_mutex);
        }
        return false;
    }
    return true;
}

bool app_tx_pop(AppTxFrame *out)
{
    if (!g_ipc_ready || out == NULL) {
        return false;
    }
    unsigned int size = sizeof(*out);
    return osal_msg_queue_read_copy(g_tx_queue, out, &size,
                                    OSAL_MSGQ_WAIT_FOREVER) == OSAL_SUCCESS;
}

void app_event_set_ble_ready(void)
{
    if (g_ipc_ready) {
        (void)osal_event_write(&g_sys_event, APP_EVT_BLE_READY);
    }
}

bool app_event_wait_ble_ready(unsigned int timeout_ms)
{
    if (!g_ipc_ready) {
        return false;
    }
    int bits = osal_event_read(&g_sys_event, APP_EVT_BLE_READY, timeout_ms, OSAL_WAITMODE_OR);
    return (bits > 0) && (((unsigned int)bits & APP_EVT_BLE_READY) != 0u);
}
