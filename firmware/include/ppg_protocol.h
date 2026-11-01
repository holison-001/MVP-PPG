#ifndef PPG_PROTOCOL_H
#define PPG_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PPG_TYPE_DATA             0x11u
#define PPG_TYPE_REQUEST          0x12u
#define PPG_TYPE_RESPONSE         0x13u
#define PPG_TYPE_EVENT            0x14u
#define PPG_MAX_FIFO_ITEMS        32u
#define PPG_MAX_CONTROL_PAYLOAD   48u
#define PPG_MAX_CONTROL_DECODED   60u
#define PPG_MAX_CONTROL_WIRE      62u
#define PPG_MAX_DATA_WIRE         110u

typedef struct {
    uint16_t id;
    uint8_t opcode;
    uint8_t payload_len;
    const uint8_t *payload;
    const uint8_t *decoded;
    size_t decoded_len; /* CRC를 포함한다. 포인터 수명은 수신 버퍼와 같다. */
} ppg_request_t;

uint16_t ppg_get_u16(const uint8_t *bytes);
uint32_t ppg_get_u32(const uint8_t *bytes);
void ppg_put_u16(uint8_t *bytes, uint16_t value);
void ppg_put_u32(uint8_t *bytes, uint32_t value);
uint16_t ppg_crc16(const uint8_t *bytes, size_t len);

/* body에는 CRC가 없다. 성공 시 종료 0x00을 포함한 길이, 실패 시 0. */
size_t ppg_frame_encode(const uint8_t *body, size_t body_len,
                        uint8_t *wire, size_t capacity);

/* encoded_len에는 종료 0x00을 넣지 않는다. 같은 버퍼에서 해제한다. */
bool ppg_request_decode(uint8_t *encoded, size_t encoded_len,
                        ppg_request_t *request);

size_t ppg_control_encode(uint8_t type, uint16_t id, uint32_t uptime,
                         uint8_t opcode, uint8_t result,
                         const uint8_t *payload, uint8_t payload_len,
                         uint8_t *wire, size_t capacity);
size_t ppg_data_encode(uint16_t seq, uint32_t poll, uint8_t count,
                      uint8_t overflow, uint8_t flags, const uint8_t *raw,
                      uint8_t *wire, size_t capacity);

#endif
