#include "app_rtos.h"

#include "ble_service.h"
#include "bts_def.h"
#include "osal_debug.h"
#include "soc_osal.h"

int app_ble_tx_task(void *arg)
{
    (void)arg;
    /* 共享射频 5 s 启动等待与 GATT 服务注册独立在发送任务内完成，不阻塞光耦初始化。 */
    errcode_t ble_rc = ble_service_init(BLE_DEVICE_NAME, app_rx_push);
    if (ble_rc != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: ble_init failed rc=%d\r\n", (int)ble_rc);
    } else {
        app_event_set_ble_ready();
    }

    AppTxFrame item;
    for (;;) {
        if (!app_tx_pop(&item)) {
            continue;
        }
        if (!ble_service_is_ready_to_notify()) {
            continue;
        }
        errcode_t rc = ble_service_notify(item.data, item.len);
        if (rc != ERRCODE_BT_SUCCESS) {
            osal_printk("WLWTXJS: notify failed type=0x%02x seq=%u rc=%d\r\n",
                        (unsigned)item.type, (unsigned)item.seq, (int)rc);
        }
    }
}
