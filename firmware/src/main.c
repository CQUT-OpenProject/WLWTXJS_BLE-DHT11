#include "app_init.h"
#include "app_rtos.h"
#include "board_io.h"
#include "osal_debug.h"
#include "soc_osal.h"

static bool spawn_task(osal_kthread_handler fn, const char *name,
                       unsigned int stack_size, unsigned int prio)
{
    osal_kthread_lock();
    osal_task *task = osal_kthread_create(fn, NULL, name, stack_size);
    if (task != NULL) {
        (void)osal_kthread_set_priority(task, prio);
    }
    osal_kthread_unlock();
    return task != NULL;
}

static void wlwtxjs_entry(void)
{
    osal_printk("WLWTXJS: boot BLE-DHT11 (DHT11 GPIO12, opto GPIO11, LED GPIO2)\r\n");
    if (!board_io_init()) {
        osal_printk("WLWTXJS: sensor_gpio=init_error\r\n");
        return;
    }
    if (!app_ipc_init()) {
        osal_printk("WLWTXJS: ipc_init=error\r\n");
        return;
    }
    osal_printk("WLWTXJS: sensor_gpio=ready led_gpio=ready node_id=%u tasks=4\r\n",
                (unsigned)NODE_ID);

    if (!spawn_task(app_proto_rx_task, "WlwProtoRx", APP_STACK_PROTO_RX, APP_PRIO_PROTO_RX) ||
        !spawn_task(app_ble_tx_task,   "WlwBleTx",   APP_STACK_BLE_TX,   APP_PRIO_BLE_TX)   ||
        !spawn_task(app_opto_task,     "WlwOpto",    APP_STACK_OPTO,     APP_PRIO_OPTO)     ||
        !spawn_task(app_dht_task,      "WlwDht",     APP_STACK_DHT,      APP_PRIO_DHT)) {
        osal_printk("WLWTXJS: task creation failed\r\n");
    }
}

app_run(wlwtxjs_entry);
