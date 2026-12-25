#include "errcode.h"
#include "ble_service.h"

#include <string.h>

#include "bts_def.h"
#include "bts_gatt_server.h"
#include "bts_gatt_stru.h"
#include "bts_le_gap.h"
#include "osal_debug.h"
#include "securec.h"
#include "soc_osal.h"

#define INVALID_SERVER_ID 0u
#define INVALID_HANDLE    0u
#define RADIO_STARTUP_MS  5000u

static const char *g_local_name = "H3863-01";
static ble_rx_callback_t g_rx_cb = NULL;
static uint8_t g_server_id = INVALID_SERVER_ID;
static uint16_t g_service_handle = INVALID_HANDLE;
static uint16_t g_tx_val_handle = INVALID_HANDLE;
static uint16_t g_tx_cccd_handle = INVALID_HANDLE;
static uint16_t g_rx_val_handle = INVALID_HANDLE;
static volatile bool g_ble_enabled = false;
static volatile bool g_connected = false;
static volatile bool g_notify_enabled = false;
static volatile uint16_t g_conn_id = 0u;
static uint8_t g_cccd_val[2] = { 0x00u, 0x00u };

static void uuid16_init(uint16_t value, bt_uuid_t *out)
{
    out->uuid_len = 2u;
    out->uuid[0] = (uint8_t)(value >> 8);
    out->uuid[1] = (uint8_t)(value & 0xFFu);
}

static void on_ble_enable(errcode_t status)
{
    osal_printk("WLWTXJS: ble_enable status=%d\r\n", (int)status);
    if (status == ERRCODE_BT_SUCCESS) {
        g_ble_enabled = true;
    }
}

static void on_adv_start(uint8_t adv_id, adv_status_t status)
{
    osal_printk("WLWTXJS: adv started id=%u status=%d\r\n", (unsigned)adv_id, (int)status);
}

static void on_service_start(uint8_t server_id, uint16_t handle, errcode_t status)
{
    osal_printk("WLWTXJS: service_start srv=%u hdl=%u status=%d\r\n",
                (unsigned)server_id, (unsigned)handle, (int)status);
    if (server_id == g_server_id && handle == g_service_handle && status == ERRCODE_BT_SUCCESS) {
        (void)ble_adv_configure_and_start(g_local_name, BLE_MONITOR_UUID_SERVICE);
    }
}

static void on_conn_change(uint16_t conn_id, bd_addr_t *addr,
                           gap_ble_conn_state_t conn_state,
                           gap_ble_pair_state_t pair_state,
                           gap_ble_disc_reason_t disc_reason)
{
    (void)addr;
    (void)pair_state;
    osal_printk("WLWTXJS: ble conn_id=%u state=%d reason=%d\r\n",
                (unsigned)conn_id, (int)conn_state, (int)disc_reason);
    if (conn_state == GAP_BLE_STATE_CONNECTED) {
        g_conn_id = conn_id;
        g_connected = true;
        g_notify_enabled = false;
        g_cccd_val[0] = 0x00u;
        g_cccd_val[1] = 0x00u;
    } else if (conn_state == GAP_BLE_STATE_DISCONNECTED) {
        g_connected = false;
        g_notify_enabled = false;
        g_cccd_val[0] = 0x00u;
        g_cccd_val[1] = 0x00u;
        (void)ble_adv_configure_and_start(g_local_name, BLE_MONITOR_UUID_SERVICE);
    }
}

static void on_mtu_changed(uint8_t server_id, uint16_t conn_id, uint16_t mtu_size, errcode_t status)
{
    (void)server_id;
    osal_printk("WLWTXJS: ble mtu conn_id=%u mtu=%u status=%d\r\n",
                (unsigned)conn_id, (unsigned)mtu_size, (int)status);
}

static void on_read_request(uint8_t server_id, uint16_t conn_id,
                            gatts_req_read_cb_t *req, errcode_t status)
{
    (void)status;
    if (req == NULL || !req->need_rsp) {
        return;
    }
    uint8_t empty = 0u;
    gatts_send_rsp_t rsp = {
        .request_id = req->request_id,
        .status = GATT_STATUS_SUCCESS,
        .offset = 0u,
        .value_len = 0u,
        .value = &empty
    };
    if (req->handle == g_tx_cccd_handle) {
        rsp.value_len = sizeof(g_cccd_val);
        rsp.value = g_cccd_val;
    }
    (void)gatts_send_response(server_id, conn_id, &rsp);
}

static void on_write_request(uint8_t server_id, uint16_t conn_id,
                             gatts_req_write_cb_t *req, errcode_t status)
{
    (void)status;
    if (req == NULL) {
        return;
    }
    uint8_t rsp_status = GATT_STATUS_SUCCESS;
    if (req->handle == g_tx_cccd_handle) {
        if (req->value != NULL && req->length >= 2u) {
            g_cccd_val[0] = req->value[0];
            g_cccd_val[1] = req->value[1];
            g_notify_enabled = (g_cccd_val[0] & 0x01u) != 0u;
            osal_printk("WLWTXJS: notify=%d\r\n", g_notify_enabled ? 1 : 0);
        } else {
            rsp_status = GATT_STATUS_INVALID_PDU;
        }
    } else if (req->handle == g_rx_val_handle) {
        if (req->value != NULL && req->length > 0u && g_rx_cb != NULL) {
            g_rx_cb(req->value, req->length);
        }
    }

    if (req->need_rsp) {
        /* 这是 GATT 写响应。GPIO 的执行结果由监控任务另发应用层 ACK。 */
        gatts_send_rsp_t rsp = {
            .request_id = req->request_id,
            .status = rsp_status,
            .offset = req->offset,
            .value_len = 0u,
            .value = NULL
        };
        (void)gatts_send_response(server_id, conn_id, &rsp);
    }
}

errcode_t ble_service_init(const char *local_name, ble_rx_callback_t on_rx)
{
    if (local_name != NULL && local_name[0] != '\0') {
        g_local_name = local_name;
    }
    g_rx_cb = on_rx;

    /* Follow the H3863 BLE UART example: allow the shared radio stack to start first. */
    osal_printk("WLWTXJS: waiting for radio startup\r\n");
    (void)osal_msleep(RADIO_STARTUP_MS);
    osal_printk("WLWTXJS: registering BLE callbacks\r\n");
    gap_ble_callbacks_t gap_cb = { 0 };
    gap_cb.ble_enable_cb = on_ble_enable;
    gap_cb.start_adv_cb = on_adv_start;
    gap_cb.conn_state_change_cb = on_conn_change;
    errcode_t ret = gap_ble_register_callbacks(&gap_cb);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: gap_ble_register_callbacks failed ret=%d\r\n", (int)ret);
        return ret;
    }

    gatts_callbacks_t gatt_cb = { 0 };
    gatt_cb.start_service_cb = on_service_start;
    gatt_cb.read_request_cb = on_read_request;
    gatt_cb.write_request_cb = on_write_request;
    gatt_cb.mtu_changed_cb = on_mtu_changed;
    ret = gatts_register_callbacks(&gatt_cb);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: gatts_register_callbacks failed ret=%d\r\n", (int)ret);
        return ret;
    }

    g_ble_enabled = false;
    osal_printk("WLWTXJS: enabling BLE\r\n");
    ret = enable_ble();
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: enable_ble failed ret=%d\r\n", (int)ret);
        return ret;
    }
    /* 等待协议栈异步就绪回调（最多 5 s），兼容未触发回调时的同步路径。 */
    for (unsigned i = 0; i < 50u && !g_ble_enabled; ++i) {
        (void)osal_msleep(100);
    }

    osal_printk("WLWTXJS: configuring GATT enabled=%d\r\n", (int)g_ble_enabled);
    ret = gap_ble_set_local_name((const uint8_t *)g_local_name, (uint8_t)strlen(g_local_name));
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: set_local_name failed ret=%d\r\n", (int)ret);
    }

    bt_uuid_t app_uuid = { 0 };
    uuid16_init(BLE_MONITOR_UUID_SERVICE, &app_uuid);
    ret = gatts_register_server(&app_uuid, &g_server_id);
    if (ret != ERRCODE_BT_SUCCESS || g_server_id == INVALID_SERVER_ID) {
        osal_printk("WLWTXJS: gatts_register_server failed ret=%d\r\n", (int)ret);
        return ERRCODE_BT_FAIL;
    }

    osal_printk("WLWTXJS: registered server=%u\r\n", (unsigned)g_server_id);
    bt_uuid_t svc_uuid = { 0 };
    uuid16_init(BLE_MONITOR_UUID_SERVICE, &svc_uuid);
    ret = gatts_add_service_sync(g_server_id, &svc_uuid, true, &g_service_handle);
    if (ret != ERRCODE_BT_SUCCESS || g_service_handle == INVALID_HANDLE) {
        osal_printk("WLWTXJS: add_service_sync failed ret=%d\r\n", (int)ret);
        return ERRCODE_BT_FAIL;
    }

    /* TX Characteristic: NOTIFY | READ + CCCD (默认禁用通知，主机订阅后置位) */
    uint8_t tx_init[1] = { 0x00u };
    bt_uuid_t tx_uuid = { 0 };
    uuid16_init(BLE_MONITOR_UUID_TX, &tx_uuid);
    gatts_add_chara_info_t tx_char = {
        .chara_uuid = tx_uuid,
        .properties = GATT_CHARACTER_PROPERTY_BIT_NOTIFY | GATT_CHARACTER_PROPERTY_BIT_READ,
        .permissions = GATT_ATTRIBUTE_PERMISSION_READ,
        .value_len = sizeof(tx_init),
        .value = tx_init
    };
    gatts_add_character_result_t tx_res = { 0 };
    ret = gatts_add_characteristic_sync(g_server_id, g_service_handle, &tx_char, &tx_res);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: add TX char failed ret=%d\r\n", (int)ret);
        return ret;
    }
    g_tx_val_handle = tx_res.value_handle;

    bt_uuid_t cccd_uuid = { 0 };
    uuid16_init(BLE_MONITOR_UUID_CCCD, &cccd_uuid);
    gatts_add_desc_info_t cccd_desc = {
        .desc_uuid = cccd_uuid,
        .permissions = GATT_ATTRIBUTE_PERMISSION_READ | GATT_ATTRIBUTE_PERMISSION_WRITE,
        .value_len = sizeof(g_cccd_val),
        .value = g_cccd_val
    };
    ret = gatts_add_descriptor_sync(g_server_id, g_service_handle, &cccd_desc, &g_tx_cccd_handle);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: add CCCD failed ret=%d\r\n", (int)ret);
        return ret;
    }

    /* RX Characteristic: WRITE | WRITE_NO_RSP */
    uint8_t rx_init[1] = { 0x00u };
    bt_uuid_t rx_uuid = { 0 };
    uuid16_init(BLE_MONITOR_UUID_RX, &rx_uuid);
    gatts_add_chara_info_t rx_char = {
        .chara_uuid = rx_uuid,
        .properties = GATT_CHARACTER_PROPERTY_BIT_WRITE | GATT_CHARACTER_PROPERTY_BIT_WRITE_NO_RSP,
        .permissions = GATT_ATTRIBUTE_PERMISSION_WRITE,
        .value_len = sizeof(rx_init),
        .value = rx_init
    };
    gatts_add_character_result_t rx_res = { 0 };
    ret = gatts_add_characteristic_sync(g_server_id, g_service_handle, &rx_char, &rx_res);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: add RX char failed ret=%d\r\n", (int)ret);
        return ret;
    }
    g_rx_val_handle = rx_res.value_handle;

    osal_printk("WLWTXJS: gatt ready svc=%u tx=%u cccd=%u rx=%u\r\n",
                (unsigned)g_service_handle, (unsigned)g_tx_val_handle,
                (unsigned)g_tx_cccd_handle, (unsigned)g_rx_val_handle);
    return gatts_start_service(g_server_id, g_service_handle);
}

bool ble_service_is_connected(void)
{
    return g_connected;
}

bool ble_service_is_ready_to_notify(void)
{
    /* 连接后还需要网关写入 CCCD 开启订阅，才能发送 Notify。 */
    return g_connected && g_notify_enabled && g_tx_val_handle != INVALID_HANDLE;
}

errcode_t ble_service_notify(const uint8_t *data, uint16_t len)
{
    if (!ble_service_is_ready_to_notify() || data == NULL || len == 0u) {
        return ERRCODE_BT_FAIL;
    }
    gatts_ntf_ind_t param = {
        .attr_handle = g_tx_val_handle,
        .value_len = len,
        .value = (uint8_t *)data
    };
    return gatts_notify_indicate(g_server_id, g_conn_id, &param);
}
