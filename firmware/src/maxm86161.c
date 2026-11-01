#include "maxm86161.h"
#include "ppg_platform.h"

#include <stddef.h>
#include <string.h>

/*
 * 레지스터 근거: ADI MAXM86161, 19-100523 Rev 1 (2023-04),
 * 18~20, 45~50, 52~56, 63쪽. 데이터시트 초기 의사코드의 오기를 피하고
 * 상세 레지스터 표와 ADI no-OS 드라이버를 교차 확인했다.
 * https://www.analog.com/media/en/technical-documentation/data-sheets/MAXM86161.pdf
 * https://github.com/analogdevicesinc/no-OS/tree/main/drivers/health/maxm86161
 * 이 파일은 레지스터 사실을 사용한 독립 구현이며 no-OS 코드를 복사하지 않았다.
 * LED 전류 범위는 0x2A=0, 각 LED 31mA full-scale로 고정한다.
 * 코드의 전류 대응은 약 31 * code / 255 mA이며 실물 상한을 대신하지 않는다.
 * XNL 추가 자체 보정과 picket-fence 알고리즘은 이 초기 수집판에 포함하지 않는다.
 */
#ifndef MAXM86161_QUALIFIED_PROFILE_MASK
#define MAXM86161_QUALIFIED_PROFILE_MASK 0
#endif
#ifndef MAXM86161_LED_CODE_LIMIT
#define MAXM86161_LED_CODE_LIMIT 0
#endif
#if MAXM86161_QUALIFIED_PROFILE_MASK < 0 || MAXM86161_QUALIFIED_PROFILE_MASK > 7
#error MAXM86161_QUALIFIED_PROFILE_MASK_must_be_0_to_7
#endif
#if MAXM86161_LED_CODE_LIMIT < 0 || MAXM86161_LED_CODE_LIMIT > 255
#error MAXM86161_LED_CODE_LIMIT_must_be_0_to_255
#endif

enum {
    SENSOR_ADDR = 0x62,
    REG_INT_STATUS = 0x00,
    REG_INT_EN1 = 0x02,
    REG_INT_EN2 = 0x03,
    REG_OVF = 0x06,
    REG_FIFO_COUNT = 0x07,
    REG_FIFO_DATA = 0x08,
    REG_FIFO_CFG1 = 0x09,
    REG_FIFO_CFG2 = 0x0A,
    REG_SYS = 0x0D,
    REG_SYNC = 0x10,
    REG_CFG1 = 0x11,
    REG_CFG2 = 0x12,
    REG_CFG3 = 0x13,
    REG_PD_BIAS = 0x15,
    REG_PICKET = 0x16,
    REG_SEQ1 = 0x20,
    REG_SEQ2 = 0x21,
    REG_SEQ3 = 0x22,
    REG_LED1 = 0x23,
    REG_LED2 = 0x24,
    REG_LED3 = 0x25,
    REG_LED_RANGE = 0x2A,
    REG_PART_ID = 0xFF,
    PART_ID = 0x36,
    SYS_RESET = 0x01,
    SYS_SHUTDOWN = 0x0A,
    SYS_RUNNING = 0x08,
    FIFO_FLUSH = 0x10,
    RESET_WAIT_MS = 10
};

static uint8_t applied[12];
static bool configured;

static bool read_reg(uint8_t reg, uint8_t *value)
{
    return platform_i2c_read(SENSOR_ADDR, reg, value, 1);
}

static bool write_reg(uint8_t reg, uint8_t value)
{
    return platform_i2c_write(SENSOR_ADDR, reg, &value, 1);
}

static bool write_verify(uint8_t reg, uint8_t value, uint8_t mask)
{
    uint8_t actual;
    return write_reg(reg, value) && read_reg(reg, &actual) &&
           (actual & mask) == (value & mask);
}

static bool reset_shutdown(void)
{
    uint8_t sys;
    configured = false;
    if (!write_reg(REG_SYS, SYS_RESET))
        return false;
    /* ADI no-OS는 소프트 리셋 뒤 10ms를 기다린다. 완료 비트도 확인한다. */
    platform_delay_ms(RESET_WAIT_MS);
    for (unsigned int retry = 0; retry < 10; ++retry) {
        if (!read_reg(REG_SYS, &sys))
            return false;
        if ((sys & SYS_RESET) == 0)
            return write_verify(REG_SYS, SYS_SHUTDOWN, 0x0F);
        platform_delay_ms(1);
    }
    return false;
}

static bool flush_fifo(void)
{
    uint8_t cfg, count;
    /* FIFO_RO=0: 꽉 차면 새 항목을 버리고 이전 순서를 보존한다. */
    if (!write_reg(REG_FIFO_CFG2, FIFO_FLUSH))
        return false;
    for (unsigned int retry = 0; retry < 5; ++retry) {
        if (!read_reg(REG_FIFO_CFG2, &cfg))
            return false;
        if ((cfg & FIFO_FLUSH) == 0)
            return read_reg(REG_FIFO_COUNT, &count) && count == 0;
        platform_delay_ms(1);
    }
    return false;
}

uint8_t maxm_profile_mask(void)
{
    /* 실물 상한이 지정되지 않은 빌드에서는 코드 0의 설정도 시작하지 않는다. */
    return MAXM86161_LED_CODE_LIMIT == 0 ? 0 :
           (uint8_t)MAXM86161_QUALIFIED_PROFILE_MASK;
}

bool maxm_config_valid(const uint8_t config[12])
{
    if (config == NULL || config[0] != 1 || config[1] > 2 ||
        (maxm_profile_mask() & (1u << config[1])) == 0 ||
        config[6] > 3 || config[7] != 1)
        return false;
    for (unsigned int i = 8; i < 12; ++i)
        if (config[i] != 0)
            return false;
    for (unsigned int i = 3; i < 6; ++i)
        if (config[i] > MAXM86161_LED_CODE_LIMIT)
            return false;
    if (config[1] != 2)
        return config[2] == 0;
    if (config[2] < 1 || config[2] > 3)
        return false;
    for (unsigned int led = 1; led <= 3; ++led)
        if (led != config[2] && config[led + 2] != 0)
            return false;
    return true;
}

bool maxm_probe(void)
{
    uint8_t id = 0;
    configured = false;
    platform_sensor_power(true);
    /* 냉기동 10ms는 초기 정책이며 보장된 데이터시트 최대값으로 해석하지 않는다. */
    platform_delay_ms(10);
    for (unsigned int retry = 0; retry < 5; ++retry) {
        if (read_reg(REG_PART_ID, &id) && id == PART_ID) {
            if (reset_shutdown())
                return true;
            break;
        }
        platform_delay_ms(2);
    }
    platform_sensor_power(false);
    return false;
}

bool maxm_apply(const uint8_t config[12])
{
    uint8_t status[2];
    uint8_t tint, sr, seq1, seq2;
    if (!maxm_config_valid(config))
        return false;
    tint = config[1] == 0 ? 3 : 0;
    sr = config[1] == 0 ? 0x10 : (config[1] == 1 ? 0x11 : 0x13);
    seq1 = config[1] == 2 ? config[2] : 0x21;
    seq2 = config[1] == 2 ? 0 : 0x03;
    if (!reset_shutdown() ||
        !platform_i2c_read(SENSOR_ADDR, REG_INT_STATUS, status, sizeof(status)) ||
        !write_verify(REG_INT_EN1, 0, 0xFF) ||
        !write_verify(REG_INT_EN2, 0, 0xFF) ||
        !write_verify(REG_SEQ1, 0, 0xFF) ||
        !write_verify(REG_SEQ2, 0, 0xFF) ||
        !write_verify(REG_SEQ3, 0, 0xFF) ||
        !write_verify(REG_LED_RANGE, 0, 0x3F) ||
        !write_verify(REG_LED1, config[3], 0xFF) ||
        !write_verify(REG_LED2, config[4], 0xFF) ||
        !write_verify(REG_LED3, config[5], 0xFF) ||
        !write_verify(REG_SYNC, 0x80, 0xDF) ||
        !write_verify(REG_CFG1, (uint8_t)((config[6] << 2) | tint), 0xCF) ||
        !write_verify(REG_CFG3, 0x40, 0xE7) ||
        !write_verify(REG_PD_BIAS, 1, 7) ||
        !write_verify(REG_PICKET, 0x40, 0xFF) ||
        !write_verify(REG_FIFO_CFG1, 0, 0x7F) ||
        !write_verify(REG_FIFO_CFG2, 0, 0x0E) ||
        !write_verify(REG_SEQ1, seq1, 0xFF) ||
        !write_verify(REG_SEQ2, seq2, 0xFF) ||
        !write_verify(REG_SEQ3, 0, 0xFF) ||
        /* 노출 수에 따라 센서가 SR을 제한하므로 순서 설정 뒤 SR을 검사한다. */
        !write_verify(REG_CFG2, (uint8_t)(sr << 3), 0xFF) ||
        !flush_fifo()) {
        configured = false;
        return false;
    }
    memcpy(applied, config, sizeof(applied));
    configured = true;
    return true;
}

bool maxm_start(void)
{
    uint8_t config[12];
    if (!configured)
        return false;
    memcpy(config, applied, sizeof(config));
    /* 소프트 리셋으로 센서 샘플 카운터도 새 세션/epoch에서 시작시킨다. */
    if (!maxm_apply(config)) {
        configured = false;
        platform_sensor_power(false);
        return false;
    }
    if (!write_verify(REG_SYS, SYS_RUNNING, 0x0F)) {
        /* 쓰기가 성공하고 읽기만 실패한 경우에도 LED가 계속 켜지지 않게 한다. */
        configured = false;
        platform_sensor_power(false);
        return false;
    }
    return true;
}

bool maxm_stop(uint32_t *discarded)
{
    uint8_t level;
    if (discarded == NULL)
        return false;
    *discarded = UINT32_MAX;
    if (!write_verify(REG_SYS, SYS_SHUTDOWN, 0x0F) ||
        !read_reg(REG_FIFO_COUNT, &level) || level > 128 || !flush_fifo()) {
        configured = false;
        platform_sensor_power(false);
        return false;
    }
    *discarded = level;
    return true;
}

bool maxm_read_fifo(uint8_t raw[96], uint8_t *count,
                    uint8_t *ovf, uint8_t *level)
{
    uint8_t available, lost, n;
    if (raw == NULL || count == NULL || ovf == NULL || level == NULL)
        return false;
    *count = 0;
    *ovf = 0;
    *level = 0;
    if (!read_reg(REG_FIFO_COUNT, &available) || available > 128)
        return false;
    *level = available;
    if (available == 0)
        return true;
    n = available > 32 ? 32 : available;
    /* OVF 읽기와 FIFO 버스트 사이에 다른 I2C 작업을 넣지 않는다. */
    if (!read_reg(REG_OVF, &lost) ||
        !platform_i2c_read(SENSOR_ADDR, REG_FIFO_DATA, raw, (size_t)n * 3u))
        return false;
    *count = n;
    *ovf = lost & 0x7F;
    return true;
}

bool maxm_recover(const uint8_t config[12])
{
    configured = false;
    if (!maxm_config_valid(config))
        return false;
    platform_sensor_power(false);
    platform_delay_ms(10);
    if (!platform_i2c_recover())
        return false;
    if (!maxm_probe() || !maxm_apply(config)) {
        platform_sensor_power(false);
        return false;
    }
    return true;
}
