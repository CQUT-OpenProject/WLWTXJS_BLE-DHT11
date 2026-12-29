#include "proto.h"

#include <string.h>

#if defined(__has_include) && __has_include("uapi_crc.h")
#include "uapi_crc.h"
#define PROTO_USE_SDK_CRC16 1
#else
#define PROTO_USE_SDK_CRC16 0
#endif

uint16_t proto_crc16(const uint8_t *data, size_t len)
{
    if (data == NULL) {
        return 0xFFFFu;
    }
#if PROTO_USE_SDK_CRC16
    /* 直接调用 WS63 SDK 自带的 CRC-16 查表实现（多项式 0x1021，初值 0xFFFF） */
    return uapi_crc16(0xFFFFu, data, (uint32_t)len);
#else
    /* 主机单元测试无 WS63 SDK 头文件时的软件回退实现 */
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (unsigned bit = 0; bit < 8u; ++bit) {
            if ((crc & 0x8000u) != 0u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
#endif
}

bool proto_valid_type_len(uint8_t type, uint8_t len)
{
    switch (type) {
    case PROTO_TYPE_CONTROL:
        return len == PROTO_LEN_CONTROL;
    case PROTO_TYPE_REPORT:
        return len == PROTO_LEN_REPORT;
    case PROTO_TYPE_ACK:
        return len == PROTO_LEN_ACK;
    case PROTO_TYPE_QUERY:
        return len == PROTO_LEN_QUERY;
    default:
        return false;
    }
}

size_t proto_encode(uint8_t type, uint8_t seq, uint8_t node_id,
                    const uint8_t *payload, uint8_t payload_len,
                    uint8_t *out, size_t out_cap)
{
    if (out == NULL || payload_len > PROTO_MAX_PAYLOAD || !proto_valid_type_len(type, payload_len)) {
        return 0u;
    }
    if (payload_len > 0u && payload == NULL) {
        return 0u;
    }
    size_t total = PROTO_HEADER_SIZE + (size_t)payload_len + PROTO_CRC_SIZE;
    if (out_cap < total) {
        return 0u;
    }
    out[0] = PROTO_SOF_0;
    out[1] = PROTO_SOF_1;
    out[2] = payload_len;
    out[3] = type;
    out[4] = seq;
    out[5] = node_id;
    if (payload_len > 0u) {
        memcpy(out + PROTO_HEADER_SIZE, payload, payload_len);
    }
    uint16_t crc = proto_crc16(out + 2u, 4u + (size_t)payload_len);
    out[PROTO_HEADER_SIZE + payload_len] = (uint8_t)(crc >> 8);
    out[PROTO_HEADER_SIZE + payload_len + 1u] = (uint8_t)(crc & 0xFFu);
    return total;
}

size_t proto_encode_report(uint8_t seq, uint8_t node_id, const ProtoReport *r,
                           uint8_t *out, size_t out_cap)
{
    if (r == NULL) {
        return 0u;
    }
    uint16_t t_raw = (uint16_t)r->temp10;
    uint8_t payload[PROTO_LEN_REPORT] = {
        (uint8_t)(t_raw >> 8),
        (uint8_t)(t_raw & 0xFFu),
        r->humidity,
        r->door,
        r->led
    };
    return proto_encode(PROTO_TYPE_REPORT, seq, node_id, payload, PROTO_LEN_REPORT, out, out_cap);
}

size_t proto_encode_ack(uint8_t seq, uint8_t node_id, uint8_t cmd,
                        uint8_t result, uint8_t led_state,
                        uint8_t *out, size_t out_cap)
{
    uint8_t payload[PROTO_LEN_ACK] = { cmd, result, led_state };
    return proto_encode(PROTO_TYPE_ACK, seq, node_id, payload, PROTO_LEN_ACK, out, out_cap);
}

static void parser_drop(ProtoParser *p, size_t count)
{
    if (count >= p->len) {
        p->len = 0u;
        return;
    }
    memmove(p->buf, p->buf + count, p->len - count);
    p->len -= count;
}

void proto_parser_init(ProtoParser *p)
{
    if (p != NULL) {
        memset(p, 0, sizeof(*p));
    }
}

bool proto_parser_feed(ProtoParser *p, uint8_t byte, ProtoFrame *out)
{
    if (p == NULL || out == NULL) {
        return false;
    }
    if (p->len >= sizeof(p->buf)) {
        parser_drop(p, 1u);
    }
    p->buf[p->len++] = byte;

    /* 同步头可能被拆成两次到达，缓冲区不足 2 字节时留待下次接收 */
    while (p->len >= 2u) {
        if (p->buf[0] != PROTO_SOF_0) {
            parser_drop(p, 1u);
            continue;
        }
        if (p->buf[1] != PROTO_SOF_1) {
            parser_drop(p, 1u);
            continue;
        }
        if (p->len < 4u) {
            return false;
        }
        /* 先检查长度与消息类型是否合法，通过后再等待整帧收齐 */
        uint8_t payload_len = p->buf[2];
        uint8_t type = p->buf[3];
        if (payload_len > PROTO_MAX_PAYLOAD) {
            p->err_len++;
            parser_drop(p, 1u);
            continue;
        }
        if (!proto_valid_type_len(type, payload_len)) {
            p->err_type++;
            parser_drop(p, 1u);
            continue;
        }
        size_t total = PROTO_HEADER_SIZE + (size_t)payload_len + PROTO_CRC_SIZE;
        if (p->len < total) {
            return false;
        }
        /* CRC 覆盖 LEN 至 DATA 末尾，帧尾两字节按高字节在前拼出校验值 */
        uint16_t expected = proto_crc16(p->buf + 2u, 4u + (size_t)payload_len);
        uint16_t actual = (uint16_t)(((uint16_t)p->buf[PROTO_HEADER_SIZE + payload_len] << 8) |
                                     (uint16_t)p->buf[PROTO_HEADER_SIZE + payload_len + 1u]);
        if (expected != actual) {
            p->err_crc++;
            /* 校验失败只丢弃首字节并继续向后找 AA 55，避免跳过紧邻的下一帧帧头 */
            parser_drop(p, 1u);
            continue;
        }

        out->len = payload_len;
        out->type = type;
        out->seq = p->buf[4];
        out->node_id = p->buf[5];
        if (payload_len > 0u) {
            memcpy(out->data, p->buf + PROTO_HEADER_SIZE, payload_len);
        }
        parser_drop(p, total);
        return true;
    }
    return false;
}

bool proto_dht11_decode(const uint8_t raw[5], int16_t *temp10, uint8_t *humidity_pct)
{
    /* 这里校验 DHT11 传来的 5 字节，BLE 上报随后会另算 CRC。 */
    if (raw == NULL || temp10 == NULL || humidity_pct == NULL) {
        return false;
    }
    uint8_t sum = (uint8_t)(raw[0] + raw[1] + raw[2] + raw[3]);
    int16_t t10 = (int16_t)((int16_t)raw[2] * 10 + (int16_t)raw[3]);
    if (sum != raw[4] || raw[0] > 100u || raw[3] > 9u || t10 > 500) {
        return false;
    }
    *temp10 = t10;
    *humidity_pct = raw[0];
    return true;
}

void proto_opto_init(ProtoOpto *o, uint8_t open_level, uint32_t debounce_ms)
{
    if (o == NULL) {
        return;
    }
    o->open_level = open_level;
    o->debounce_ms = debounce_ms;
    o->candidate_ms = 0u;
    o->candidate = PROTO_DOOR_ERROR;
    o->state = PROTO_DOOR_ERROR;
}

/* 与 CZXT_Coldchain-Tracker/firmware/src/core/inputs.c 去抖语义一致。 */
uint8_t proto_opto_update(ProtoOpto *o, uint64_t now_ms, int level)
{
    if (o == NULL) {
        return PROTO_DOOR_ERROR;
    }
    if (level != 0 && level != 1) {
        o->candidate = PROTO_DOOR_ERROR;
        o->state = PROTO_DOOR_ERROR;
        return o->state;
    }
    uint8_t next = ((uint8_t)level == o->open_level) ? PROTO_DOOR_OPEN : PROTO_DOOR_CLOSED;
    if (next != o->candidate || now_ms < o->candidate_ms) {
        o->candidate_ms = now_ms;
        o->candidate = next;
    }
    if (now_ms - o->candidate_ms >= (uint64_t)o->debounce_ms) {
        o->state = next;
    }
    return o->state;
}

void proto_dedup_init(ProtoDedup *d)
{
    if (d != NULL) {
        memset(d, 0, sizeof(*d));
    }
}

bool proto_dedup_lookup(const ProtoDedup *d, uint64_t now_ms,
                        uint8_t seq, uint8_t cmd,
                        uint8_t *result, uint8_t *led_state)
{
    if (d == NULL) {
        return false;
    }
    for (size_t i = 0; i < PROTO_DEDUP_SLOTS; ++i) {
        const ProtoDedupEntry *e = &d->entries[i];
        if (e->valid && now_ms < e->expire_ms && e->seq == seq && e->cmd == cmd) {
            if (result != NULL) {
                *result = e->result;
            }
            if (led_state != NULL) {
                *led_state = e->led_state;
            }
            return true;
        }
    }
    return false;
}

void proto_dedup_store(ProtoDedup *d, uint64_t now_ms,
                       uint8_t seq, uint8_t cmd,
                       uint8_t result, uint8_t led_state)
{
    if (d == NULL) {
        return;
    }
    size_t slot = PROTO_DEDUP_SLOTS;
    for (size_t i = 0; i < PROTO_DEDUP_SLOTS; ++i) {
        if (!d->entries[i].valid || now_ms >= d->entries[i].expire_ms) {
            slot = i;
            break;
        }
    }
    if (slot == PROTO_DEDUP_SLOTS) {
        slot = d->next_idx;
        d->next_idx = (d->next_idx + 1u) % PROTO_DEDUP_SLOTS;
    }
    d->entries[slot].valid = true;
    d->entries[slot].seq = seq;
    d->entries[slot].cmd = cmd;
    d->entries[slot].result = result;
    d->entries[slot].led_state = led_state;
    d->entries[slot].expire_ms = now_ms + (uint64_t)PROTO_DEDUP_MS;
}
