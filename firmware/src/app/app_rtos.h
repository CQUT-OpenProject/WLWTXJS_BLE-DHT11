#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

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

/* LiteOS 应用任务优先级（数值越小优先级越高，均低于蓝牙/Wi-Fi 系统协议栈任务） */
#define APP_PRIO_PROTO_RX   18u
#define APP_PRIO_BLE_TX     19u
#define APP_PRIO_OPTO       20u
#define APP_PRIO_DHT        22u

/* 各任务栈大小（字节），合计 22 KiB */
#define APP_STACK_PROTO_RX  6144u
#define APP_STACK_BLE_TX    8192u
#define APP_STACK_OPTO      4096u
#define APP_STACK_DHT       4096u

/* 采样与通信节拍参数 */
#define APP_REPORT_PERIOD_MS   3000u
#define APP_FIRST_READ_MS      1000u
#define APP_OPTO_TICK_MS       20u
#define APP_OPTO_DEBOUNCE_MS   30u
#define APP_BLE_WAIT_MS        8000u

/* 跨任务消息队列参数 */
#define APP_RX_CHUNK_MAX    24u
#define APP_RX_QUEUE_DEPTH  16u
#define APP_TX_QUEUE_DEPTH  16u

/* 系统事件位定义 */
#define APP_EVT_BLE_READY   (1u << 0)

typedef struct {
    uint16_t len;
    uint8_t data[APP_RX_CHUNK_MAX];
} AppRxChunk;

typedef struct {
    uint16_t len;
    uint8_t type;
    uint8_t seq;
    uint8_t data[PROTO_MAX_FRAME];
} AppTxFrame;

typedef struct {
    uint32_t err_len;
    uint32_t err_type;
    uint32_t err_crc;
    uint32_t rx_dropped;
    uint32_t tx_dropped;
} AppDiagStats;

/* 跨任务 IPC 与共享状态接口（app_state.c） */
bool app_ipc_init(void);
void app_state_update_door(uint8_t door);
void app_state_update_dht(int16_t temp10, uint8_t humidity);
bool app_state_set_led(bool on, uint8_t *led_after);
void app_state_snapshot(ProtoReport *out);
void app_state_update_parser_errs(uint32_t err_len, uint32_t err_type, uint32_t err_crc);
void app_state_get_diag(AppDiagStats *out);

void app_rx_push(const uint8_t *data, uint16_t len);
bool app_rx_pop(AppRxChunk *out);
bool app_tx_enqueue(const uint8_t *frame, uint16_t len, uint8_t type, uint8_t seq, bool urgent);
bool app_tx_pop(AppTxFrame *out);

void app_event_set_ble_ready(void);
bool app_event_wait_ble_ready(unsigned int timeout_ms);

/* 四个 LiteOS 工作任务入口 */
int app_proto_rx_task(void *arg);
int app_ble_tx_task(void *arg);
int app_opto_task(void *arg);
int app_dht_task(void *arg);
