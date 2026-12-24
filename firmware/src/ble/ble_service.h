#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "errcode.h"

#define BLE_MONITOR_UUID_SERVICE 0xFFF0u
#define BLE_MONITOR_UUID_TX      0xFFF1u
#define BLE_MONITOR_UUID_RX      0xFFF2u
#define BLE_MONITOR_UUID_CCCD    0x2902u

#define BLE_MONITOR_ADV_HANDLE   0x01u

typedef void (*ble_rx_callback_t)(const uint8_t *data, uint16_t len);

errcode_t ble_adv_configure_and_start(const char *local_name, uint16_t service_uuid);
errcode_t ble_service_init(const char *local_name, ble_rx_callback_t on_rx);
bool ble_service_is_ready_to_notify(void);
bool ble_service_is_connected(void);
errcode_t ble_service_notify(const uint8_t *data, uint16_t len);
