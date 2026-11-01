#include "ppg_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 송신 결과를 시험하기 위한 별도 버퍼형 COBS 검사기. */
static size_t decode_wire(const uint8_t *wire, size_t wire_len,
                          uint8_t *decoded)
{
    size_t read = 0u;
    size_t write = 0u;
    assert(wire_len > 1u && wire[wire_len - 1u] == 0u);
    --wire_len;
    while (read < wire_len) {
        uint8_t code = wire[read++];
        uint8_t n;
        assert(code != 0u);
        assert((size_t)(code - 1u) <= wire_len - read);
        for (n = 1u; n < code; ++n) {
            assert(wire[read] != 0u);
            decoded[write++] = wire[read++];
        }
        if (code != 255u && read < wire_len) {
            decoded[write++] = 0u;
        }
    }
    return write;
}

static void test_crc_and_integer_vectors(void)
{
    static const uint8_t check[] = "123456789";
    static const uint8_t bytes[] = { 0x78u, 0x56u, 0x34u, 0x12u };
    uint8_t out[4];
    assert(ppg_crc16(check, 9u) == 0x29B1u);
    assert(ppg_crc16(NULL, 0u) == 0xFFFFu);
    assert(ppg_get_u16(bytes) == 0x5678u);
    assert(ppg_get_u32(bytes) == 0x12345678u);
    ppg_put_u16(out, 0x5678u);
    assert(memcmp(out, bytes, 2u) == 0);
    ppg_put_u32(out, 0x12345678u);
    assert(memcmp(out, bytes, sizeof(out)) == 0);
}

static void test_cobs_vectors(void)
{
    static const uint8_t empty_expected[] = { 3u, 0xFFu, 0xFFu, 0u };
    static const uint8_t zero_expected[] = { 1u, 3u, 0xF0u, 0xE1u, 0u };
    uint8_t wire[PPG_MAX_DATA_WIRE];
    uint8_t raw[106];
    uint8_t decoded[108];
    size_t len;
    unsigned pattern;
    assert(ppg_frame_encode(NULL, 0u, wire, sizeof(wire)) == 4u);
    assert(memcmp(wire, empty_expected, sizeof(empty_expected)) == 0);
    raw[0] = 0u;
    assert(ppg_frame_encode(raw, 1u, wire, sizeof(wire)) == 5u);
    assert(memcmp(wire, zero_expected, sizeof(zero_expected)) == 0);
    for (pattern = 0u; pattern < 256u; ++pattern) {
        size_t i;
        for (i = 0u; i < sizeof(raw); ++i) {
            raw[i] = (uint8_t)(i + pattern);
        }
        len = ppg_frame_encode(raw, sizeof(raw), wire, sizeof(wire));
        assert(len == 110u);
        assert(decode_wire(wire, len, decoded) == 108u);
        assert(memcmp(raw, decoded, sizeof(raw)) == 0);
        assert(ppg_get_u16(decoded + sizeof(raw)) == ppg_crc16(raw, sizeof(raw)));
    }
    memset(raw, 0, sizeof(raw));
    len = ppg_frame_encode(raw, sizeof(raw), wire, sizeof(wire));
    assert(len == 110u);
    assert(decode_wire(wire, len, decoded) == 108u);
    assert(memcmp(raw, decoded, sizeof(raw)) == 0);
    assert(ppg_frame_encode(raw, sizeof(raw), wire, sizeof(wire) - 1u) == 0u);
    assert(ppg_frame_encode(raw, 107u, wire, sizeof(wire)) == 0u);
    assert(ppg_frame_encode(NULL, 1u, wire, sizeof(wire)) == 0u);
    assert(ppg_frame_encode(raw, 1u, NULL, sizeof(wire)) == 0u);
}

static void test_request_round_trip(void)
{
    uint8_t payload[48];
    uint8_t wire[62];
    uint8_t copy[62];
    ppg_request_t request;
    size_t len;
    size_t payload_len;
    size_t i;
    for (i = 0u; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)(i % 3u == 0u ? 0u : i);
    }
    for (payload_len = 0u; payload_len <= sizeof(payload); ++payload_len) {
        len = ppg_control_encode(PPG_TYPE_REQUEST, 0xFFFFu, 0u, 0x10u, 0u,
                                 payload, (uint8_t)payload_len, wire, sizeof(wire));
        assert(len == 14u + payload_len);
        memcpy(copy, wire, len);
        assert(ppg_request_decode(copy, len - 1u, &request));
        assert(request.id == 0xFFFFu);
        assert(request.opcode == 0x10u);
        assert(request.payload_len == payload_len);
        assert(request.decoded == copy);
        assert(request.decoded_len == payload_len + 12u);
        assert(memcmp(request.payload, payload, payload_len) == 0);
        assert(request.payload == copy + 10u);
        /* 전체·부분 바이트 누락은 CRC 또는 COBS 검사에서 거절된다. */
        for (i = 0u; i < len - 1u; ++i) {
            memcpy(copy, wire, len);
            assert(!ppg_request_decode(copy, i, &request));
        }
    }
}

static size_t make_raw_request(uint8_t *body)
{
    memset(body, 0, 58u);
    body[0] = PPG_TYPE_REQUEST;
    ppg_put_u16(body + 1u, 1u);
    body[7] = 4u;
    body[8] = 1u;
    body[10] = 0xAAu;
    body[11] = 0xBBu;
    body[12] = 0u;
    body[13] = 0xCCu;
    return 14u;
}

static void assert_bad_request(const uint8_t *body, size_t body_len)
{
    uint8_t wire[62];
    ppg_request_t request;
    const size_t len = ppg_frame_encode(body, body_len, wire, sizeof(wire));
    assert(len != 0u);
    assert(!ppg_request_decode(wire, len - 1u, &request));
}

static void test_request_rejection(void)
{
    uint8_t body[58];
    uint8_t wire[62];
    uint8_t copy[62];
    ppg_request_t request;
    size_t len = make_raw_request(body);
    size_t i;
    size_t j;
    body[0] = PPG_TYPE_RESPONSE;
    assert_bad_request(body, len);
    body[0] = 0x22u;
    assert_bad_request(body, len);
    make_raw_request(body);
    ppg_put_u16(body + 1u, 0u);
    assert_bad_request(body, len);
    make_raw_request(body);
    body[3] = 1u;
    assert_bad_request(body, len);
    make_raw_request(body);
    body[9] = 1u;
    assert_bad_request(body, len);
    make_raw_request(body);
    body[7] = 3u;
    assert_bad_request(body, len);
    make_raw_request(body);
    body[7] = 49u;
    assert_bad_request(body, len);
    make_raw_request(body);
    len = ppg_frame_encode(body, len, wire, sizeof(wire));
    /* 유효 요청의 모든 비트 한 개 변조를 실행 전에 거절한다. */
    for (i = 0u; i < len - 1u; ++i) {
        for (j = 0u; j < 8u; ++j) {
            memcpy(copy, wire, len);
            copy[i] ^= (uint8_t)(1u << j);
            assert(!ppg_request_decode(copy, len - 1u, &request));
        }
    }
    memcpy(copy, wire, len);
    copy[0] = 255u;
    assert(!ppg_request_decode(copy, len - 1u, &request));
    memcpy(copy, wire, len);
    copy[1] = 0u;
    assert(!ppg_request_decode(copy, len - 1u, &request));
    assert(!ppg_request_decode(wire, len, &request)); /* 종료 바이트 혼입 */
    assert(!ppg_request_decode(NULL, 13u, &request));
    assert(!ppg_request_decode(wire, 61u, NULL));
    assert(!ppg_request_decode(wire, 62u, &request));
}

static void test_data_and_control_boundaries(void)
{
    uint8_t raw[96];
    uint8_t payload[48];
    uint8_t wire[110];
    uint8_t decoded[108];
    size_t len;
    size_t i;
    const uint16_t sequences[] = { 0u, 1u, 65535u, 0u };
    memset(raw, 0x55, sizeof(raw));
    memset(payload, 0, sizeof(payload));
    for (i = 0u; i < sizeof(sequences) / sizeof(sequences[0]); ++i) {
        len = ppg_data_encode(sequences[i], 0xFFFFFFFFu, 32u, 127u, 15u,
                              raw, wire, sizeof(wire));
        assert(len == PPG_MAX_DATA_WIRE);
        assert(decode_wire(wire, len, decoded) == 108u);
        assert(decoded[0] == PPG_TYPE_DATA);
        assert(ppg_get_u16(decoded + 1u) == sequences[i]);
        assert(ppg_get_u32(decoded + 3u) == 0xFFFFFFFFu);
        assert(decoded[7] == 32u && decoded[8] == 127u && decoded[9] == 15u);
        assert(memcmp(decoded + 10u, raw, sizeof(raw)) == 0);
        assert(ppg_get_u16(decoded + 106u) == ppg_crc16(decoded, 106u));
    }
    assert(ppg_data_encode(0u, 0u, 1u, 0u, 0u, raw, wire, 17u) == 17u);
    assert(ppg_data_encode(0u, 0u, 0u, 0u, 0u, raw, wire, 110u) == 0u);
    assert(ppg_data_encode(0u, 0u, 33u, 0u, 0u, raw, wire, 110u) == 0u);
    assert(ppg_data_encode(0u, 0u, 1u, 128u, 0u, raw, wire, 110u) == 0u);
    assert(ppg_data_encode(0u, 0u, 1u, 0u, 16u, raw, wire, 110u) == 0u);
    assert(ppg_data_encode(0u, 0u, 1u, 0u, 0u, NULL, wire, 110u) == 0u);
    len = ppg_control_encode(PPG_TYPE_RESPONSE, 1u, 123u, 3u, 0u,
                             payload, 48u, wire, 62u);
    assert(len == PPG_MAX_CONTROL_WIRE);
    assert(decode_wire(wire, len, decoded) == 60u);
    assert(decoded[0] == PPG_TYPE_RESPONSE && decoded[7] == 48u);
    assert(ppg_control_encode(PPG_TYPE_RESPONSE, 1u, 123u, 3u, 0u,
                              payload, 48u, wire, 61u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_RESPONSE, 1u, 0u, 3u, 0u,
                              payload, 49u, wire, 110u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_EVENT, 0u, 1u, 1u, 0u,
                              NULL, 0u, wire, 14u) == 14u);
    assert(ppg_control_encode(PPG_TYPE_EVENT, 1u, 0u, 1u, 0u,
                              NULL, 0u, wire, 110u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_EVENT, 0u, 0u, 1u, 1u,
                              NULL, 0u, wire, 110u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_REQUEST, 0u, 0u, 1u, 0u,
                              NULL, 0u, wire, 110u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_REQUEST, 1u, 1u, 1u, 0u,
                              NULL, 0u, wire, 110u) == 0u);
    assert(ppg_control_encode(PPG_TYPE_DATA, 1u, 0u, 1u, 0u,
                              NULL, 0u, wire, 110u) == 0u);
}

int main(void)
{
    test_crc_and_integer_vectors();
    test_cobs_vectors();
    test_request_round_trip();
    test_request_rejection();
    test_data_and_control_boundaries();
    puts("프로토콜 시험 통과");
    return 0;
}
