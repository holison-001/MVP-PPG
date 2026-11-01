#include "ppg_protocol.h"

uint16_t ppg_get_u16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
}

uint32_t ppg_get_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8)
         | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

void ppg_put_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

void ppg_put_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static uint16_t crc_byte(uint16_t crc, uint8_t byte)
{
    unsigned bit;
    crc ^= (uint16_t)((uint16_t)byte << 8);
    for (bit = 0; bit < 8u; ++bit) {
        crc = (uint16_t)((crc & 0x8000u) != 0u
                      ? ((uint32_t)crc << 1) ^ 0x1021u
                      : ((uint32_t)crc << 1));
    }
    return crc;
}

uint16_t ppg_crc16(const uint8_t *bytes, size_t len)
{
    uint16_t crc = 0xFFFFu;
    size_t index;
    for (index = 0; index < len; ++index) {
        crc = crc_byte(crc, bytes[index]);
    }
    return crc;
}

/* 전체 프레임이 254바이트 미만이므로 COBS의 0xFF 분할은 필요 없다. */
typedef struct {
    uint8_t *wire;
    size_t write;
    size_t code_at;
    uint8_t code;
    uint16_t crc;
} encoder_t;

static void cobs_byte(encoder_t *encoder, uint8_t byte)
{
    if (byte == 0u) {
        encoder->wire[encoder->code_at] = encoder->code;
        encoder->code_at = encoder->write++;
        encoder->code = 1u;
    } else {
        encoder->wire[encoder->write++] = byte;
        ++encoder->code;
    }
}

static void body_bytes(encoder_t *encoder, const uint8_t *bytes, size_t len)
{
    size_t index;
    for (index = 0; index < len; ++index) {
        encoder->crc = crc_byte(encoder->crc, bytes[index]);
        cobs_byte(encoder, bytes[index]);
    }
}

static size_t encode_parts(const uint8_t *header, size_t header_len,
                           const uint8_t *payload, size_t payload_len,
                           uint8_t *wire, size_t capacity)
{
    encoder_t encoder;
    const size_t body_len = header_len + payload_len;
    if (wire == NULL || (header_len != 0u && header == NULL)
        || (payload_len != 0u && payload == NULL)
        || header_len > 106u || payload_len > 106u
        || body_len > 106u || capacity < body_len + 4u) {
        return 0u;
    }
    encoder.wire = wire;
    encoder.write = 1u;
    encoder.code_at = 0u;
    encoder.code = 1u;
    encoder.crc = 0xFFFFu;
    body_bytes(&encoder, header, header_len);
    body_bytes(&encoder, payload, payload_len);
    cobs_byte(&encoder, (uint8_t)encoder.crc);
    cobs_byte(&encoder, (uint8_t)(encoder.crc >> 8));
    encoder.wire[encoder.code_at] = encoder.code;
    encoder.wire[encoder.write++] = 0u;
    return encoder.write;
}

size_t ppg_frame_encode(const uint8_t *body, size_t body_len,
                        uint8_t *wire, size_t capacity)
{
    return encode_parts(body, body_len, NULL, 0u, wire, capacity);
}

static size_t cobs_decode(uint8_t *buffer, size_t len)
{
    size_t read = 0u;
    size_t write = 0u;
    while (read < len) {
        const uint8_t code = buffer[read++];
        size_t count;
        if (code == 0u || (size_t)(code - 1u) > len - read) {
            return 0u;
        }
        for (count = 1u; count < code; ++count) {
            const uint8_t byte = buffer[read++];
            if (byte == 0u) {
                return 0u;
            }
            buffer[write++] = byte;
        }
        if (code != 0xFFu && read < len) {
            buffer[write++] = 0u;
        }
    }
    return write;
}

bool ppg_request_decode(uint8_t *encoded, size_t encoded_len,
                        ppg_request_t *request)
{
    size_t decoded_len;
    uint8_t payload_len;
    if (encoded == NULL || request == NULL || encoded_len < 13u
        || encoded_len >= PPG_MAX_CONTROL_WIRE) {
        return false;
    }
    decoded_len = cobs_decode(encoded, encoded_len);
    if (decoded_len < 12u || decoded_len > PPG_MAX_CONTROL_DECODED) {
        return false;
    }
    payload_len = encoded[7];
    if (encoded[0] != PPG_TYPE_REQUEST || ppg_get_u16(encoded + 1u) == 0u
        || ppg_get_u32(encoded + 3u) != 0u || encoded[9] != 0u
        || payload_len > PPG_MAX_CONTROL_PAYLOAD
        || decoded_len != 12u + (size_t)payload_len
        || ppg_crc16(encoded, decoded_len - 2u)
           != ppg_get_u16(encoded + decoded_len - 2u)) {
        return false;
    }
    request->id = ppg_get_u16(encoded + 1u);
    request->opcode = encoded[8];
    request->payload_len = payload_len;
    request->payload = encoded + 10u;
    request->decoded = encoded;
    request->decoded_len = decoded_len;
    return true;
}

size_t ppg_control_encode(uint8_t type, uint16_t id, uint32_t uptime,
                         uint8_t opcode, uint8_t result,
                         const uint8_t *payload, uint8_t payload_len,
                         uint8_t *wire, size_t capacity)
{
    uint8_t header[10];
    if (payload_len > PPG_MAX_CONTROL_PAYLOAD
        || (type != PPG_TYPE_REQUEST && type != PPG_TYPE_RESPONSE
            && type != PPG_TYPE_EVENT)
        || (type == PPG_TYPE_EVENT && (id != 0u || result != 0u))
        || (type != PPG_TYPE_EVENT && id == 0u)
        || (type == PPG_TYPE_REQUEST && (uptime != 0u || result != 0u))) {
        return 0u;
    }
    header[0] = type;
    ppg_put_u16(header + 1u, id);
    ppg_put_u32(header + 3u, uptime);
    header[7] = payload_len;
    header[8] = opcode;
    header[9] = result;
    return encode_parts(header, sizeof(header), payload, payload_len,
                        wire, capacity);
}

size_t ppg_data_encode(uint16_t seq, uint32_t poll, uint8_t count,
                      uint8_t overflow, uint8_t flags, const uint8_t *raw,
                      uint8_t *wire, size_t capacity)
{
    uint8_t header[10];
    if (count == 0u || count > PPG_MAX_FIFO_ITEMS || overflow > 127u
        || (flags & 0xF0u) != 0u || raw == NULL) {
        return 0u;
    }
    header[0] = PPG_TYPE_DATA;
    ppg_put_u16(header + 1u, seq);
    ppg_put_u32(header + 3u, poll);
    header[7] = count;
    header[8] = overflow;
    header[9] = flags;
    return encode_parts(header, sizeof(header), raw, (size_t)count * 3u,
                        wire, capacity);
}
