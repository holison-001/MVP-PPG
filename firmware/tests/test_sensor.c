#include "maxm86161.h"
#include "ppg_platform.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifndef MAXM86161_QUALIFIED_PROFILE_MASK
#define MAXM86161_QUALIFIED_PROFILE_MASK 0
#endif
#ifndef MAXM86161_LED_CODE_LIMIT
#define MAXM86161_LED_CODE_LIMIT 0
#endif

static uint8_t regs[256];
static uint8_t fifo[384];
static uint8_t last_read;
static size_t fifo_offset;
static unsigned int transfers;
static unsigned int fail_transfer;
static unsigned int corrupt_reg;
static bool powered;
static bool recover_ok;
static bool fail_running_read;
static unsigned int recover_count;

static void mock_reset(void)
{
    memset(regs, 0, sizeof(regs));
    memset(fifo, 0, sizeof(fifo));
    regs[0xFF] = 0x36;
    transfers = 0;
    fail_transfer = 0;
    corrupt_reg = 0x100;
    fifo_offset = 0;
    last_read = 0;
    powered = false;
    recover_ok = true;
    fail_running_read = false;
    recover_count = 0;
}

void platform_sensor_power(bool enabled) { powered = enabled; }
void platform_delay_ms(uint32_t ms) { (void)ms; }
bool platform_i2c_recover(void) { ++recover_count; return recover_ok; }

bool platform_i2c_write(uint8_t address, uint8_t reg,
                        const uint8_t *data, size_t len)
{
    assert(address == 0x62);
    ++transfers;
    if (!powered || transfers == fail_transfer)
        return false;
    assert(len == 1);
    regs[reg] = *data;
    if (reg == 0x0D && (*data & 1) != 0) {
        memset(regs, 0, 0xFF);
        fifo_offset = 0;
    }
    if (reg == 0x0A && (*data & 0x10) != 0) {
        regs[0x0A] &= (uint8_t)~0x10;
        regs[0x07] = 0;
        regs[0x06] = 0;
        fifo_offset = 0;
    }
    return true;
}

bool platform_i2c_read(uint8_t address, uint8_t reg,
                       uint8_t *data, size_t len)
{
    assert(address == 0x62);
    ++transfers;
    if (!powered || transfers == fail_transfer)
        return false;
    if (reg == 0x0D && regs[reg] == 0x08 && fail_running_read)
        return false;
    if (reg == 0x08) {
        assert(last_read == 0x06); /* OVF 확인이 FIFO 버스트 바로 앞이어야 한다. */
        assert(len <= 96 && len % 3 == 0);
        assert(regs[0x07] >= len / 3);
        memcpy(data, fifo + fifo_offset, len);
        fifo_offset += len;
        regs[0x07] -= (uint8_t)(len / 3);
        regs[0x06] = 0; /* 완전한 FIFO 항목을 읽을 때만 지워진다. */
    } else {
        memcpy(data, regs + reg, len);
        if (reg == corrupt_reg)
            data[0] ^= 1;
    }
    last_read = reg;
    return true;
}

static void test_probe(void)
{
    mock_reset();
    assert(maxm_probe());
    assert(powered && regs[0x0D] == 0x0A);
    regs[0xFF] = 0x35;
    assert(!maxm_probe());
    assert(!powered);
    mock_reset();
    fail_transfer = 2; /* 리셋 쓰기 오류 */
    assert(!maxm_probe());
    assert(!powered);
}

static void test_fifo(void)
{
    uint8_t raw[96], n, ovf, level;
    mock_reset();
    powered = true;
    for (size_t i = 0; i < sizeof(fifo); ++i)
        fifo[i] = (uint8_t)i;
    regs[0x07] = 128;
    regs[0x06] = 127;
    assert(maxm_read_fifo(raw, &n, &ovf, &level));
    assert(n == 32 && ovf == 127 && level == 128);
    assert(memcmp(raw, fifo, sizeof(raw)) == 0);
    assert(regs[0x06] == 0);
    assert(maxm_read_fifo(raw, &n, &ovf, &level));
    assert(n == 32 && ovf == 0 && level == 96);
    assert(memcmp(raw, fifo + 96, sizeof(raw)) == 0);
    regs[0x07] = 0;
    assert(maxm_read_fifo(raw, &n, &ovf, &level));
    assert(n == 0 && ovf == 0 && level == 0);
    regs[0x07] = 129;
    assert(!maxm_read_fifo(raw, &n, &ovf, &level));
    assert(n == 0);
    regs[0x07] = 3;
    fail_transfer = transfers + 3; /* FIFO DMA에 해당하는 읽기 실패 */
    assert(!maxm_read_fifo(raw, &n, &ovf, &level));
    assert(n == 0 && regs[0x07] == 3);
}

static void test_stop(void)
{
    uint32_t discarded;
    mock_reset();
    powered = true;
    regs[0x07] = 128;
    assert(maxm_stop(&discarded));
    assert(discarded == 128 && regs[0x07] == 0 && regs[0x0D] == 0x0A);
    fail_transfer = transfers + 1;
    assert(!maxm_stop(&discarded));
    assert(discarded == UINT32_MAX && !powered);
}

static void test_config(void)
{
    uint8_t cfg[12] = {1, 0, 0, 1, 1, 1, 2, 1, 0, 0, 0, 0};
    mock_reset();
    assert(!maxm_config_valid(NULL));
#if MAXM86161_QUALIFIED_PROFILE_MASK == 7 && MAXM86161_LED_CODE_LIMIT == 10
    assert(maxm_profile_mask() == 7);
    assert(maxm_probe());
    assert(maxm_config_valid(cfg));
    assert(maxm_apply(cfg));
    assert(regs[0x0D] == 0x0A && regs[0x10] == 0x80);
    assert(regs[0x11] == 0x0B && regs[0x12] == 0x80);
    assert(regs[0x20] == 0x21 && regs[0x21] == 3 && regs[0x22] == 0);
    assert(regs[0x2A] == 0 && regs[0x13] == 0x40 && regs[0x15] == 1);
    assert(maxm_start());
    assert(regs[0x0D] == 0x08);
    fail_running_read = true;
    assert(!maxm_start()); /* START 쓰기 후 확인 실패도 LDO를 끈다. */
    assert(!powered);
    fail_running_read = false;
    assert(maxm_probe());
    cfg[1] = 1;
    assert(maxm_apply(cfg));
    assert(regs[0x11] == 8 && regs[0x12] == 0x88);
    cfg[1] = 2;
    cfg[2] = 2;
    cfg[3] = cfg[5] = 0;
    assert(maxm_apply(cfg));
    assert(regs[0x12] == 0x98 && regs[0x20] == 2 && regs[0x21] == 0);
    cfg[3] = 1;
    assert(!maxm_config_valid(cfg));
    cfg[3] = 0;
    cfg[4] = 11;
    assert(!maxm_config_valid(cfg));
    cfg[4] = 10;
    cfg[6] = 4;
    assert(!maxm_config_valid(cfg));
    cfg[6] = 3;
    cfg[7] = 3;
    assert(!maxm_config_valid(cfg));
    cfg[7] = 1;
    cfg[11] = 1;
    assert(!maxm_config_valid(cfg));
    cfg[11] = 0;
    corrupt_reg = 0x10;
    assert(!maxm_apply(cfg)); /* 설정 readback 실패를 유효로 표시하지 않는다. */
    assert(!maxm_start());
    corrupt_reg = 0x100;
    assert(maxm_recover(cfg));
    assert(recover_count == 1 && regs[0x0D] == 0x0A);
    recover_ok = false;
    assert(!maxm_recover(cfg));
    assert(!powered);
#else
    assert(maxm_profile_mask() == 0);
    assert(!maxm_config_valid(cfg));
    assert(!maxm_apply(cfg));
    assert(!maxm_start());
    assert(!maxm_recover(cfg));
    assert(transfers == 0);
#endif
}

int main(void)
{
    test_probe();
    test_fifo();
    test_stop();
    test_config();
    puts("센서 드라이버 모의 시험 통과");
    return 0;
}
