#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROTO_SOF_0 0xAAu
#define PROTO_SOF_1 0x55u

#define PROTO_TYPE_CONTROL 0x01u
#define PROTO_TYPE_REPORT  0x02u
#define PROTO_TYPE_ACK     0x03u
#define PROTO_TYPE_QUERY   0x04u

#define PROTO_LEN_CONTROL  1u
#define PROTO_LEN_REPORT   5u
#define PROTO_LEN_ACK      3u
#define PROTO_LEN_QUERY    0u
#define PROTO_MAX_PAYLOAD  12u
#define PROTO_HEADER_SIZE  6u   /* SOF(2) + LEN(1) + TYPE(1) + SEQ(1) + ID(1) */
#define PROTO_CRC_SIZE     2u
#define PROTO_MAX_FRAME    (PROTO_HEADER_SIZE + PROTO_MAX_PAYLOAD + PROTO_CRC_SIZE)

#define PROTO_CMD_LED_ON   0x01u
#define PROTO_CMD_LED_OFF  0x02u

#define PROTO_RES_OK          0x00u
#define PROTO_RES_UNSUPPORTED 0x01u
#define PROTO_RES_FAILED      0x02u

#define PROTO_TEMP_INVALID ((int16_t)0x7FFFu)
#define PROTO_HUM_INVALID  0xFFu
#define PROTO_DOOR_CLOSED  0x00u
#define PROTO_DOOR_OPEN    0x01u
#define PROTO_DOOR_ERROR   0xFFu

#define PROTO_LED_OFF      0x00u
#define PROTO_LED_ON       0x01u

#define PROTO_DEDUP_SLOTS  8u
#define PROTO_DEDUP_MS     5000u

typedef struct {
    int16_t temp10;     /* 0.1 C; PROTO_TEMP_INVALID on read failure */
    uint8_t humidity;   /* %RH 0..100; PROTO_HUM_INVALID on read failure */
    uint8_t door;       /* PROTO_DOOR_CLOSED / OPEN / ERROR */
    uint8_t led;        /* PROTO_LED_OFF / ON */
} ProtoReport;

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t node_id;
    uint8_t len;
    uint8_t data[PROTO_MAX_PAYLOAD];
} ProtoFrame;

typedef struct {
    uint8_t buf[PROTO_MAX_FRAME * 2u];
    size_t len;
    uint32_t err_len;
    uint32_t err_type;
    uint32_t err_crc;
} ProtoParser;

typedef struct {
    uint8_t open_level;
    uint32_t debounce_ms;
    uint64_t candidate_ms;
    uint8_t candidate;
    uint8_t state;
} ProtoOpto;

typedef struct {
    bool valid;
    uint8_t seq;
    uint8_t cmd;
    uint8_t result;
    uint8_t led_state;
    uint64_t expire_ms;
} ProtoDedupEntry;

typedef struct {
    ProtoDedupEntry entries[PROTO_DEDUP_SLOTS];
    size_t next_idx;
} ProtoDedup;

uint16_t proto_crc16(const uint8_t *data, size_t len);
bool proto_valid_type_len(uint8_t type, uint8_t len);

size_t proto_encode(uint8_t type, uint8_t seq, uint8_t node_id,
                    const uint8_t *payload, uint8_t payload_len,
                    uint8_t *out, size_t out_cap);
size_t proto_encode_report(uint8_t seq, uint8_t node_id, const ProtoReport *r,
                           uint8_t *out, size_t out_cap);
size_t proto_encode_ack(uint8_t seq, uint8_t node_id, uint8_t cmd,
                        uint8_t result, uint8_t led_state,
                        uint8_t *out, size_t out_cap);

void proto_parser_init(ProtoParser *p);
bool proto_parser_feed(ProtoParser *p, uint8_t byte, ProtoFrame *out);

bool proto_dht11_decode(const uint8_t raw[5], int16_t *temp10, uint8_t *humidity_pct);

void proto_opto_init(ProtoOpto *o, uint8_t open_level, uint32_t debounce_ms);
uint8_t proto_opto_update(ProtoOpto *o, uint64_t now_ms, int level);

void proto_dedup_init(ProtoDedup *d);
bool proto_dedup_lookup(const ProtoDedup *d, uint64_t now_ms,
                        uint8_t seq, uint8_t cmd,
                        uint8_t *result, uint8_t *led_state);
void proto_dedup_store(ProtoDedup *d, uint64_t now_ms,
                       uint8_t seq, uint8_t cmd,
                       uint8_t result, uint8_t led_state);
