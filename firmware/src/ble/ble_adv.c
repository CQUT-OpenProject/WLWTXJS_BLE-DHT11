#include "errcode.h"
#include "ble_service.h"

#include <string.h>

#include "bts_def.h"
#include "bts_le_gap.h"
#include "osal_debug.h"
#include "securec.h"

/* 传统广播包上限 31 B：Flags(3) + 16-bit Service UUID(4) + Complete Local Name(2 + len)。 */
#define ADV_MAX_LEGACY_LEN      31u
#define ADV_DATA_TYPE_FLAGS     0x01u
#define ADV_DATA_TYPE_UUID16    0x03u
#define ADV_DATA_TYPE_NAME      0x09u
#define ADV_DATA_TYPE_TX_POWER  0x0Au
#define ADV_FLAGS_GENERAL_BLE   0x06u /* LE General Discoverable + BR/EDR Not Supported */
#define ADV_MIN_INTERVAL        0xA0u /* 100 ms (0.625 ms 单位) */
#define ADV_MAX_INTERVAL        0xF0u /* 150 ms */

errcode_t ble_adv_configure_and_start(const char *local_name, uint16_t service_uuid)
{
    uint8_t adv_data[ADV_MAX_LEGACY_LEN] = { 0 };
    uint8_t scan_rsp[ADV_MAX_LEGACY_LEN] = { 0 };
    uint8_t idx = 0u;
    size_t name_len = (local_name != NULL) ? strlen(local_name) : 0u;

    /* Flags */
    adv_data[idx++] = 2u;
    adv_data[idx++] = ADV_DATA_TYPE_FLAGS;
    adv_data[idx++] = ADV_FLAGS_GENERAL_BLE;

    /* Complete List of 16-bit Service Class UUIDs (little-endian) */
    adv_data[idx++] = 3u;
    adv_data[idx++] = ADV_DATA_TYPE_UUID16;
    adv_data[idx++] = (uint8_t)(service_uuid & 0xFFu);
    adv_data[idx++] = (uint8_t)(service_uuid >> 8);

    /* Complete Local Name */
    if (name_len > 0u && idx + 2u + name_len <= sizeof(adv_data)) {
        adv_data[idx++] = (uint8_t)(1u + name_len);
        adv_data[idx++] = ADV_DATA_TYPE_NAME;
        if (memcpy_s(adv_data + idx, sizeof(adv_data) - idx, local_name, name_len) != EOK) {
            return ERRCODE_BT_FAIL;
        }
        idx = (uint8_t)(idx + name_len);
    }

    /* Scan response: TX power level */
    scan_rsp[0] = 2u;
    scan_rsp[1] = ADV_DATA_TYPE_TX_POWER;
    scan_rsp[2] = 0u;

    gap_ble_config_adv_data_t cfg = {
        .adv_length = idx,
        .adv_data = adv_data,
        .scan_rsp_length = 3u,
        .scan_rsp_data = scan_rsp
    };
    errcode_t ret = gap_ble_set_adv_data(BLE_MONITOR_ADV_HANDLE, &cfg);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: set_adv_data failed ret=%d\r\n", (int)ret);
        return ret;
    }

    gap_ble_adv_params_t params = {
        .min_interval = ADV_MIN_INTERVAL,
        .max_interval = ADV_MAX_INTERVAL,
        .duration = 0, /* 持续广播 */
        .peer_addr.type = BT_ADDRESS_TYPE_PUBLIC_DEVICE_ADDRESS,
        .channel_map = 0x07u, /* Channels 37, 38 and 39 */
        .adv_type = GAP_BLE_ADV_CONN_SCAN_UNDIR,
        .adv_filter_policy = GAP_BLE_ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY
    };
    (void)memset_s(params.peer_addr.addr, BD_ADDR_LEN, 0, BD_ADDR_LEN);
    ret = gap_ble_set_adv_param(BLE_MONITOR_ADV_HANDLE, &params);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: set_adv_param failed ret=%d\r\n", (int)ret);
        return ret;
    }
    ret = gap_ble_start_adv(BLE_MONITOR_ADV_HANDLE);
    if (ret != ERRCODE_BT_SUCCESS) {
        osal_printk("WLWTXJS: start_adv failed ret=%d\r\n", (int)ret);
    }
    return ret;
}
