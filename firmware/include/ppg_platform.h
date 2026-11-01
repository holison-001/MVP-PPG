#ifndef PPG_PLATFORM_H
#define PPG_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 보드 전용 함수. 모든 I2C 호출에는 플랫폼 내부의 유한 시간 제한이 있다. */
void platform_init(void);
uint32_t platform_millis(void);
uint8_t platform_reset_reason(void);
void platform_idle(void);
void platform_watchdog_feed(void);
void platform_sensor_power(bool enabled);
void platform_delay_ms(uint32_t ms);
bool platform_i2c_read(uint8_t address, uint8_t reg, uint8_t *data, size_t len);
bool platform_i2c_write(uint8_t address, uint8_t reg, const uint8_t *data, size_t len);
bool platform_i2c_recover(void);
bool platform_uart_send(const uint8_t *data, size_t len);
bool platform_uart_tx_busy(void);
bool platform_uart_rx_pop(uint8_t *byte);
uint32_t platform_uart_rx_errors(void);

#endif
