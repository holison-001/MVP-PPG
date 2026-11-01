#include "ppg_platform.h"
#include "stm32c0xx.h"

#define I2C_TIMEOUT_MS 8u
#define I2C_ERROR_FLAGS (I2C_ISR_NACKF | I2C_ISR_BERR | I2C_ISR_ARLO | I2C_ISR_OVR)
#define RX_SIZE 64u

static volatile uint32_t ticks;
static volatile uint32_t rx_errors;
static volatile uint8_t rx_head, rx_tail;
static uint8_t rx_buffer[RX_SIZE];
static uint8_t reset_reason;
static bool tx_active;

static void gpio_mode(GPIO_TypeDef *gpio, unsigned pin, uint32_t mode)
{
    gpio->MODER = (gpio->MODER & ~(3u << (pin * 2u))) | (mode << (pin * 2u));
}

static void gpio_af(GPIO_TypeDef *gpio, unsigned pin, uint32_t af)
{
    unsigned shift = (pin & 7u) * 4u;
    gpio->AFR[pin / 8u] = (gpio->AFR[pin / 8u] & ~(15u << shift)) | (af << shift);
    gpio_mode(gpio, pin, 2u);
}

static void i2c_init(void)
{
    I2C1->CR1 = 0u;
    /* 48 MHz, analog filter 사용, digital filter 0. Fast-mode 상한 이하의
       보수적 초기값. 외부 4.7 kohm과 실제 상승시간으로 SCL을 실측해야 한다.
       PRESC=1 SCLDEL=9 SDADEL=5 SCLH=27 SCLL=31.
       CPU 클럭 상한/드리프트도 감안해 명목 약373 kHz로 여유를 둔다. */
    I2C1->TIMINGR = 0x10951B1Fu;
    I2C1->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF | I2C_ICR_BERRCF |
                I2C_ICR_ARLOCF | I2C_ICR_OVRCF;
    I2C1->CR1 = I2C_CR1_PE;
}

void platform_init(void)
{
    uint32_t reset_flags = RCC->CSR2;
    if ((reset_flags & RCC_CSR2_IWDGRSTF) != 0u) reset_reason = 2u;
    else if ((reset_flags & RCC_CSR2_SFTRSTF) != 0u) reset_reason = 3u;
    else if ((reset_flags & RCC_CSR2_PWRRSTF) != 0u) reset_reason = 1u;
    else reset_reason = 4u;
    RCC->CSR2 |= RCC_CSR2_RMVF;

    /* HSI는 48 MHz이며 reset 시 HSIDIV=4로 CPU가 12 MHz이다. */
    FLASH->ACR = FLASH_ACR_LATENCY_0 | FLASH_ACR_PRFTEN;
    RCC->CR |= RCC_CR_HSION;
    for (uint32_t n = 0u; (RCC->CR & RCC_CR_HSIRDY) == 0u; ++n) {
        if (n == 1000000u) NVIC_SystemReset();
    }
    RCC->CR &= ~RCC_CR_HSIDIV;
    RCC->CFGR &= ~(RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE);
    SystemCoreClock = 48000000u;
    (void)SysTick_Config(SystemCoreClock / 1000u);

    RCC->IOPENR |= RCC_IOPENR_GPIOAEN | RCC_IOPENR_GPIOBEN;
    RCC->AHBENR |= RCC_AHBENR_DMA1EN;
    RCC->APBENR1 |= RCC_APBENR1_I2C1EN;
    RCC->APBENR2 |= RCC_APBENR2_SYSCFGEN | RCC_APBENR2_USART1EN;
    (void)RCC->APBENR2;

    GPIOA->BSRR = 1u << (7u + 16u);
    GPIOA->OTYPER &= ~(1u << 7u);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~(3u << 14u)) | (2u << 14u);
    gpio_mode(GPIOA, 7u, 1u);

    /* UFQFPN20 pad14/15: PA11/12를 PA9/10 기능으로 리맵. */
    SYSCFG->CFGR1 |= SYSCFG_CFGR1_PA11_RMP | SYSCFG_CFGR1_PA12_RMP;
    gpio_af(GPIOA, 9u, 1u);
    gpio_af(GPIOA, 10u, 1u);
    GPIOA->OSPEEDR |= (3u << 18u) | (3u << 20u);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~((3u << 18u) | (3u << 20u))) |
                   (1u << 18u) | (1u << 20u);

    GPIOB->BSRR = (1u << 6u) | (1u << 7u);
    GPIOB->OTYPER |= (1u << 6u) | (1u << 7u);
    GPIOB->PUPDR &= ~((3u << 12u) | (3u << 14u));
    GPIOB->OSPEEDR |= (3u << 12u) | (3u << 14u);
    gpio_af(GPIOB, 6u, 6u);
    gpio_af(GPIOB, 7u, 6u);
    RCC->CCIPR &= ~(RCC_CCIPR_USART1SEL | RCC_CCIPR_I2C1SEL);
    USART1->CR1 = 0u;
    USART1->CR2 = 0u;
    USART1->CR3 = USART_CR3_DMAT | USART_CR3_EIE;
    USART1->PRESC = 0u;
    USART1->BRR = 192u;
    USART1->ICR = USART_ICR_TCCF | USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF;
    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE;
    NVIC_SetPriority(USART1_IRQn, 1u);
    NVIC_EnableIRQ(USART1_IRQn);
    DMAMUX1_Channel0->CCR = 51u; /* ST DMA_REQUEST_USART1_TX */
    DMAMUX1_Channel1->CCR = 10u; /* ST DMA_REQUEST_I2C1_RX */
    i2c_init();

    /* 약 2초: 32 kHz LSI / 32, RLR=1999. IDLE도 main의 생존 확인 후 갱신. */
    IWDG->KR = 0xCCCCu;
    IWDG->KR = 0x5555u;
    IWDG->PR = 3u;
    IWDG->RLR = 1999u;
    uint32_t start = ticks;
    while (IWDG->SR != 0u) {
        if ((uint32_t)(ticks - start) >= 50u) NVIC_SystemReset();
    }
    IWDG->KR = 0xAAAAu;
}

void SysTick_Handler(void) { ++ticks; }
uint32_t platform_millis(void) { return ticks; }
uint8_t platform_reset_reason(void) { return reset_reason; }
void platform_idle(void) { __WFI(); }
void platform_watchdog_feed(void) { IWDG->KR = 0xAAAAu; }
void platform_sensor_power(bool enabled)
{
    GPIOA->BSRR = enabled ? (1u << 7u) : (1u << 23u);
}
void platform_delay_ms(uint32_t ms)
{
    uint32_t start = ticks;
    while ((uint32_t)(ticks - start) < ms) __WFI();
}

void USART1_IRQHandler(void)
{
    uint32_t status = USART1->ISR;
    if ((status & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE)) != 0u) {
        ++rx_errors;
        USART1->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
    }
    if ((status & USART_ISR_RXNE_RXFNE) != 0u) {
        uint8_t byte = (uint8_t)USART1->RDR;
        uint8_t next = (uint8_t)((rx_head + 1u) & (RX_SIZE - 1u));
        if (next == rx_tail) ++rx_errors;
        else {
            rx_buffer[rx_head] = byte;
            __DMB();
            rx_head = next;
        }
    }
}

bool platform_uart_rx_pop(uint8_t *byte)
{
    if (byte == NULL || rx_head == rx_tail) return false;
    *byte = rx_buffer[rx_tail];
    __DMB();
    rx_tail = (uint8_t)((rx_tail + 1u) & (RX_SIZE - 1u));
    return true;
}
uint32_t platform_uart_rx_errors(void) { return rx_errors; }

bool platform_uart_tx_busy(void)
{
    if (!tx_active) return false;
    if ((DMA1->ISR & DMA_ISR_TEIF1) != 0u) return true;
    if ((DMA1->ISR & DMA_ISR_TCIF1) == 0u || (USART1->ISR & USART_ISR_TC) == 0u) return true;
    DMA1_Channel1->CCR = 0u;
    DMA1->IFCR = DMA_IFCR_CGIF1;
    tx_active = false;
    return false;
}

bool platform_uart_send(const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0u || len > 110u || platform_uart_tx_busy()) return false;
    DMA1_Channel1->CCR = 0u;
    DMA1->IFCR = DMA_IFCR_CGIF1;
    USART1->ICR = USART_ICR_TCCF;
    DMA1_Channel1->CPAR = (uint32_t)&USART1->TDR;
    DMA1_Channel1->CMAR = (uint32_t)data;
    DMA1_Channel1->CNDTR = (uint32_t)len;
    tx_active = true;
    __DMB();
    DMA1_Channel1->CCR = DMA_CCR_MINC | DMA_CCR_DIR | DMA_CCR_PL_0 | DMA_CCR_EN;
    return true;
}

static bool i2c_wait(uint32_t mask, uint32_t start)
{
    while ((I2C1->ISR & mask) == 0u) {
        if ((I2C1->ISR & I2C_ERROR_FLAGS) != 0u ||
            (uint32_t)(ticks - start) >= I2C_TIMEOUT_MS) return false;
    }
    return (I2C1->ISR & I2C_ERROR_FLAGS) == 0u;
}

static bool i2c_abort(void)
{
    I2C1->CR1 &= ~I2C_CR1_RXDMAEN;
    DMA1_Channel2->CCR = 0u;
    I2C1->CR2 |= I2C_CR2_STOP;
    /* 슬레이브가 선을 붙잡아도 PE 재설정으로 MCU 쪽 제어기를 해제한다. */
    i2c_init();
    return false;
}

static bool i2c_begin(uint8_t address, uint8_t reg, uint32_t start, size_t count, bool autoend)
{
    if ((I2C1->ISR & I2C_ISR_BUSY) != 0u) return false;
    I2C1->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF | I2C_ICR_BERRCF | I2C_ICR_ARLOCF | I2C_ICR_OVRCF;
    I2C1->CR2 = ((uint32_t)address << 1u) | ((uint32_t)count << I2C_CR2_NBYTES_Pos) |
                (autoend ? I2C_CR2_AUTOEND : 0u) | I2C_CR2_START;
    if (!i2c_wait(I2C_ISR_TXIS, start)) return false;
    I2C1->TXDR = reg;
    return true;
}

bool platform_i2c_read(uint8_t address, uint8_t reg, uint8_t *data, size_t len)
{
    if (address > 0x7Fu || data == NULL || len == 0u || len > 255u) return false;
    uint32_t start = ticks;
    if (!i2c_begin(address, reg, start, 1u, false) || !i2c_wait(I2C_ISR_TC, start)) return i2c_abort();
    DMA1_Channel2->CCR = 0u;
    DMA1->IFCR = DMA_IFCR_CGIF2;
    DMA1_Channel2->CPAR = (uint32_t)&I2C1->RXDR;
    DMA1_Channel2->CMAR = (uint32_t)data;
    DMA1_Channel2->CNDTR = (uint32_t)len;
    DMA1_Channel2->CCR = DMA_CCR_MINC | DMA_CCR_PL_1 | DMA_CCR_EN;
    I2C1->CR1 |= I2C_CR1_RXDMAEN;
    I2C1->CR2 = ((uint32_t)address << 1u) | ((uint32_t)len << I2C_CR2_NBYTES_Pos) |
                I2C_CR2_RD_WRN | I2C_CR2_AUTOEND | I2C_CR2_START;
    while ((DMA1->ISR & DMA_ISR_TCIF2) == 0u || (I2C1->ISR & I2C_ISR_STOPF) == 0u) {
        if ((DMA1->ISR & DMA_ISR_TEIF2) != 0u || (I2C1->ISR & I2C_ERROR_FLAGS) != 0u ||
            (uint32_t)(ticks - start) >= I2C_TIMEOUT_MS) return i2c_abort();
    }
    if ((I2C1->ISR & I2C_ERROR_FLAGS) != 0u) return i2c_abort();
    __DMB();
    I2C1->CR1 &= ~I2C_CR1_RXDMAEN;
    DMA1_Channel2->CCR = 0u;
    DMA1->IFCR = DMA_IFCR_CGIF2;
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
}

bool platform_i2c_write(uint8_t address, uint8_t reg, const uint8_t *data, size_t len)
{
    if (address > 0x7Fu || data == NULL || len == 0u || len > 254u) return false;
    uint32_t start = ticks;
    if (!i2c_begin(address, reg, start, len + 1u, true)) return i2c_abort();
    for (size_t n = 0u; n < len; ++n) {
        if (!i2c_wait(I2C_ISR_TXIS, start)) return i2c_abort();
        I2C1->TXDR = data[n];
    }
    if (!i2c_wait(I2C_ISR_STOPF, start)) return i2c_abort();
    I2C1->ICR = I2C_ICR_STOPCF;
    return true;
}

static void bus_delay(void)
{
    /* 48 MHz에서 5 us 이상. HIGH는 push-pull로 구동하지 않는다. */
    for (volatile unsigned n = 0u; n < 100u; ++n) __NOP();
}
static bool scl_release(void)
{
    GPIOB->BSRR = 1u << 6u;
    uint32_t start = ticks;
    while ((GPIOB->IDR & (1u << 6u)) == 0u) {
        if ((uint32_t)(ticks - start) >= 2u) return false;
    }
    bus_delay();
    return true;
}
bool platform_i2c_recover(void)
{
    I2C1->CR1 = 0u;
    DMA1_Channel2->CCR = 0u;
    GPIOB->BSRR = (1u << 6u) | (1u << 7u);
    gpio_mode(GPIOB, 6u, 1u);
    gpio_mode(GPIOB, 7u, 1u);
    bool ok = scl_release();
    for (unsigned n = 0u; ok && n < 9u && (GPIOB->IDR & (1u << 7u)) == 0u; ++n) {
        GPIOB->BSRR = 1u << 22u;
        bus_delay();
        ok = scl_release();
    }
    if (ok) {
        GPIOB->BSRR = 1u << 22u;
        GPIOB->BSRR = 1u << 23u;
        bus_delay();
        ok = scl_release();
        GPIOB->BSRR = 1u << 7u;
        bus_delay();
        ok = ok && (GPIOB->IDR & ((1u << 6u) | (1u << 7u))) == ((1u << 6u) | (1u << 7u));
    }
    GPIOB->BSRR = (1u << 6u) | (1u << 7u);
    gpio_af(GPIOB, 6u, 6u);
    gpio_af(GPIOB, 7u, 6u);
    i2c_init();
    return ok;
}
