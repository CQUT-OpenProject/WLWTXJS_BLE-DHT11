#include "proto.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void assert_hex_eq(const uint8_t *actual, size_t len, const uint8_t *expected, size_t exp_len)
{
    assert(len == exp_len);
    assert(memcmp(actual, expected, exp_len) == 0);
}

static void test_crc16_vectors(void)
{
    const uint8_t check[] = "123456789";
    assert(proto_crc16(check, 9u) == 0x29B1u);

    uint8_t buf[PROTO_MAX_FRAME];
    ProtoReport normal = { .temp10 = 263, .humidity = 71, .door = PROTO_DOOR_OPEN, .led = PROTO_LED_ON };
    const uint8_t exp_normal[] = { 0xAA, 0x55, 0x05, 0x02, 0x05, 0x01, 0x01, 0x07, 0x47, 0x01, 0x01, 0x9C, 0x4E };
    assert_hex_eq(buf, proto_encode_report(5u, 1u, &normal, buf, sizeof(buf)), exp_normal, sizeof(exp_normal));

    ProtoReport neg = { .temp10 = -125, .humidity = 45, .door = PROTO_DOOR_CLOSED, .led = PROTO_LED_OFF };
    const uint8_t exp_neg[] = { 0xAA, 0x55, 0x05, 0x02, 0x06, 0x01, 0xFF, 0x83, 0x2D, 0x00, 0x00, 0xDC, 0x41 };
    assert_hex_eq(buf, proto_encode_report(6u, 1u, &neg, buf, sizeof(buf)), exp_neg, sizeof(exp_neg));

    ProtoReport fail = { .temp10 = PROTO_TEMP_INVALID, .humidity = PROTO_HUM_INVALID, .door = PROTO_DOOR_ERROR, .led = PROTO_LED_OFF };
    const uint8_t exp_fail[] = { 0xAA, 0x55, 0x05, 0x02, 0x07, 0x01, 0x7F, 0xFF, 0xFF, 0xFF, 0x00, 0x43, 0xBC };
    assert_hex_eq(buf, proto_encode_report(7u, 1u, &fail, buf, sizeof(buf)), exp_fail, sizeof(exp_fail));

    uint8_t cmd_on = PROTO_CMD_LED_ON;
    const uint8_t exp_cmd_on[] = { 0xAA, 0x55, 0x01, 0x01, 0x08, 0x01, 0x01, 0x47, 0x58 };
    assert_hex_eq(buf, proto_encode(PROTO_TYPE_CONTROL, 8u, 1u, &cmd_on, 1u, buf, sizeof(buf)), exp_cmd_on, sizeof(exp_cmd_on));

    const uint8_t exp_ack_on[] = { 0xAA, 0x55, 0x03, 0x03, 0x08, 0x01, 0x01, 0x00, 0x01, 0xB4, 0x24 };
    assert_hex_eq(buf, proto_encode_ack(8u, 1u, PROTO_CMD_LED_ON, PROTO_RES_OK, PROTO_LED_ON, buf, sizeof(buf)), exp_ack_on, sizeof(exp_ack_on));

    const uint8_t exp_ack_unsup[] = { 0xAA, 0x55, 0x03, 0x03, 0x0A, 0x01, 0x99, 0x01, 0x00, 0x02, 0x2F };
    assert_hex_eq(buf, proto_encode_ack(10u, 1u, 0x99u, PROTO_RES_UNSUPPORTED, PROTO_LED_OFF, buf, sizeof(buf)), exp_ack_unsup, sizeof(exp_ack_unsup));

    const uint8_t exp_query[] = { 0xAA, 0x55, 0x00, 0x04, 0x0B, 0x01, 0x94, 0xDB };
    assert_hex_eq(buf, proto_encode(PROTO_TYPE_QUERY, 11u, 1u, NULL, 0u, buf, sizeof(buf)), exp_query, sizeof(exp_query));

    ProtoReport embedded = { .temp10 = 170, .humidity = 85, .door = PROTO_DOOR_OPEN, .led = PROTO_LED_OFF };
    const uint8_t exp_embedded[] = { 0xAA, 0x55, 0x05, 0x02, 0xAA, 0x55, 0x00, 0xAA, 0x55, 0x01, 0x00, 0xE1, 0x1E };
    assert_hex_eq(buf, proto_encode_report(0xAAu, 0x55u, &embedded, buf, sizeof(buf)), exp_embedded, sizeof(exp_embedded));
}

static void test_parser_resync_and_byte_swap(void)
{
    ProtoParser p;
    ProtoFrame f;
    proto_parser_init(&p);

    /* 脏字节 + 错 CRC 的字节交换帧 + 嵌入 AA 55 的合法帧 + 空载荷查询帧（模拟粘包） */
    const uint8_t stream[] = {
        0x11, 0xAA, 0x00,
        0xAA, 0x55, 0x05, 0x02, 0x05, 0x01, 0x01, 0x47, 0x07, 0x01, 0x01, 0x9C, 0x4E, /* swapped bytes */
        0xAA, 0x55, 0x05, 0x02, 0xAA, 0x55, 0x00, 0xAA, 0x55, 0x01, 0x00, 0xE1, 0x1E, /* valid w/ embedded AA 55 */
        0xAA, 0x55, 0x00, 0x04, 0x0B, 0x01, 0x94, 0xDB                                /* valid query */
    };
    unsigned decoded = 0u;
    for (size_t i = 0; i < sizeof(stream); ++i) {
        if (proto_parser_feed(&p, stream[i], &f)) {
            if (decoded == 0u) {
                assert(f.type == PROTO_TYPE_REPORT);
                assert(f.seq == 0xAAu);
                assert(f.node_id == 0x55u);
                assert(f.len == 5u);
                assert(f.data[0] == 0x00u && f.data[1] == 0xAAu && f.data[2] == 0x55u);
            } else if (decoded == 1u) {
                assert(f.type == PROTO_TYPE_QUERY);
                assert(f.seq == 0x0Bu);
                assert(f.node_id == 0x01u);
                assert(f.len == 0u);
            }
            decoded++;
        }
    }
    assert(decoded == 2u);
    assert(p.err_crc == 1u);
}

static void test_parser_rejects_bad_len_and_type(void)
{
    ProtoParser p;
    ProtoFrame f;
    proto_parser_init(&p);
    const uint8_t stream[] = {
        0xAA, 0x55, 0x20, 0x02,                               /* LEN > 12 */
        0xAA, 0x55, 0x02, 0x01,                               /* TYPE=01 with wrong LEN=2 */
        0xAA, 0x55, 0x01, 0x01, 0x08, 0x01, 0x01, 0x47, 0x58  /* valid control_led_on */
    };
    int found = 0;
    for (size_t i = 0; i < sizeof(stream); ++i) {
        if (proto_parser_feed(&p, stream[i], &f)) {
            assert(f.type == PROTO_TYPE_CONTROL);
            assert(f.seq == 8u && f.data[0] == PROTO_CMD_LED_ON);
            found++;
        }
    }
    assert(found == 1);
    assert(p.err_len == 1u);
    assert(p.err_type == 1u);
}

static void test_dht11_and_opto(void)
{
    int16_t t10 = 0;
    uint8_t hum = 0;
    const uint8_t good[5] = { 71u, 0u, 26u, 3u, (uint8_t)(71u + 0u + 26u + 3u) };
    assert(proto_dht11_decode(good, &t10, &hum));
    assert(t10 == 263 && hum == 71u);

    const uint8_t bad_crc[5] = { 71u, 0u, 26u, 3u, 0x00u };
    assert(!proto_dht11_decode(bad_crc, &t10, &hum));

    const uint8_t bad_hum[5] = { 101u, 0u, 26u, 0u, 127u };
    assert(!proto_dht11_decode(bad_hum, &t10, &hum));

    ProtoOpto opto;
    proto_opto_init(&opto, 0u, 30u);
    assert(proto_opto_update(&opto, 100u, 0) == PROTO_DOOR_ERROR);
    assert(proto_opto_update(&opto, 120u, 0) == PROTO_DOOR_ERROR);
    assert(proto_opto_update(&opto, 130u, 0) == PROTO_DOOR_OPEN);
    assert(proto_opto_update(&opto, 150u, 1) == PROTO_DOOR_OPEN);
    assert(proto_opto_update(&opto, 180u, 1) == PROTO_DOOR_CLOSED);
    assert(proto_opto_update(&opto, 190u, -1) == PROTO_DOOR_ERROR);
}

static void test_dedup_cache(void)
{
    ProtoDedup d;
    uint8_t res = 0xFFu;
    uint8_t led = 0xFFu;
    proto_dedup_init(&d);

    proto_dedup_store(&d, 1000u, 8u, PROTO_CMD_LED_ON, PROTO_RES_OK, PROTO_LED_ON);
    assert(proto_dedup_lookup(&d, 5999u, 8u, PROTO_CMD_LED_ON, &res, &led));
    assert(res == PROTO_RES_OK && led == PROTO_LED_ON);
    assert(!proto_dedup_lookup(&d, 5999u, 8u, PROTO_CMD_LED_OFF, &res, &led));
    assert(!proto_dedup_lookup(&d, 6000u, 8u, PROTO_CMD_LED_ON, &res, &led));

    /* 写入 9 条记录，验证 8 槽环形覆盖淘汰最早一条。 */
    for (uint8_t i = 0; i < 9u; ++i) {
        proto_dedup_store(&d, 10000u + i, i, PROTO_CMD_LED_ON, PROTO_RES_OK, PROTO_LED_ON);
    }
    assert(!proto_dedup_lookup(&d, 10050u, 0u, PROTO_CMD_LED_ON, &res, &led));
    assert(proto_dedup_lookup(&d, 10050u, 8u, PROTO_CMD_LED_ON, &res, &led));
}

int main(void)
{
    test_crc16_vectors();
    test_parser_resync_and_byte_swap();
    test_parser_rejects_bad_len_and_type();
    test_dht11_and_opto();
    test_dedup_cache();
    puts("All firmware host tests passed.");
    return 0;
}
