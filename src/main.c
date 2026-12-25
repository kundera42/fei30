#include "stm32l4xx_hal.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "spi_bitbang_master.h"
#include "rtc_manager.h"
#include "bmp180.h"
#if POWER_BOARD
#include "display_power.h"
#endif

#define M_PI 3.14159265358979323846

#define LED_GPIO_PORT GPIOA
#define LED_PIN       GPIO_PIN_5
#define OUT_PORT    GPIOA
#define OUT_PIN     GPIO_PIN_8   // PA8
#define ESP_RX_BUF_LEN 256

// Watchdog: LSI (about 32 kHz) / 32, so the timeout is about 2 s
#define WATCHDOG_RELOAD 2000u

#if POWER_BOARD
// Signals to the external power board and the front button. Pull-downs on the power board keep the
// display off while these pins float (reset, no firmware).
#define DISP_EN_PORT     GPIOB
#define DISP_EN_PIN      GPIO_PIN_0   // Nucleo D3, high = display supplies on
#define DISP_OK_PORT     GPIOB
#define DISP_OK_PIN      GPIO_PIN_1   // Nucleo D6, high = +12 V and -12 V are on
#define DISP_FAULT_PORT  GPIOA
#define DISP_FAULT_PIN   GPIO_PIN_12  // Nucleo D2, high = red light
#define DISP_BUTTON_PORT GPIOB
#define DISP_BUTTON_PIN  GPIO_PIN_5   // Nucleo D11, button to 0 V

static display_power_t display_power;
#endif

UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;
I2C_HandleTypeDef hi2c3;
DMA_HandleTypeDef hdma_usart1_rx;
DMA_HandleTypeDef hdma_usart2_tx;

static char esp_rx_line[ESP_RX_BUF_LEN];
static volatile uint8_t uart_rx_busy = 0;
static char echo_buffer[ESP_RX_BUF_LEN + 1];  // +1 for newline
static volatile uint8_t echo_busy = 0;

// Periodic status (RTC time + BMP180 reading) transmission buffer
static char status_tx_buffer[160];
static volatile uint8_t status_tx_busy = 0;

static const char *reset_cause = "";

// Character matrices for aircraft display digits 0-9
static const uint8_t digit_patterns[10][6][3] = {
    // Digit 0
    {
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x0a, 0x9d},
        {0xa9, 0x9a, 0xaa}
    },
    // Digit 1
    {
        {0x20, 0xd9, 0x20},
        {0x9a, 0x95, 0x20},
        {0x20, 0x95, 0x20},
        {0x20, 0x95, 0x20},
        {0x20, 0x95, 0x20},
        {0x20, 0x9a, 0x20}
    },
    // Digit 2
    {
        {0xaa, 0x9b, 0xa9},
        {0x20, 0x0a, 0x9d},
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x20},
        {0x9c, 0x0a, 0x20},
        {0xa0, 0xa1, 0xa2}
    },
    // Digit 3
    {
        {0xaa, 0x9b, 0xa9},
        {0x20, 0x0a, 0x9d},
        {0xaa, 0x9b, 0xa9},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x0a, 0x9d},
        {0xa0, 0xa1, 0xa2}
    },
    // Digit 4
    {
        {0x20, 0x20, 0x20},
        {0x9c, 0x0a, 0x9d},
        {0xaa, 0x9b, 0xa9},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x20, 0x20}
    },
    // Digit 5
    {
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x0a},
        {0x9c, 0x96, 0x0a},
        {0x0a, 0x0a, 0x9d},
        {0x0a, 0x0a, 0x9d},
        {0xa9, 0x9a, 0xaa}
    },
    // Digit 6
    {
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x20},
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x0a, 0x9d},
        {0xa0, 0xa1, 0xa2}
    },
    // Digit 7
    {
        {0xaa, 0x9b, 0xa9},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x0a, 0x9d},
        {0x20, 0x20, 0x20}
    },
    // Digit 8
    {
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x9d},
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x0a, 0x9d},
        {0xa0, 0xa1, 0xa2}
    },
    // Digit 9
    {
        {0xaa, 0x9b, 0xa9},
        {0x9c, 0x0a, 0x9d},
        {0x9c, 0x96, 0x9d},
        {0x0a, 0x0a, 0x9d},
        {0x0a, 0x0a, 0x9d},
        {0xa9, 0x9a, 0xaa}
    }
};

// Colon separator
static const uint8_t colon_on[6][1] = {
    {0x20},
    {0xec},
    {0x20},
    {0x20},
    {0xee},
    {0x20}
};

static const uint8_t colon_off[6][1] = {
    {0x20},
    {0x20},
    {0x20},
    {0x20},
    {0x20},
    {0x20}
};

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_I2C3_Init(void);
static void start_uart_rx(void);
static void process_line(const char *line);
static int has_type_time(const char *line);
static int parse_int_field(const char *line, const char *key, int *out);
static void echo_line_usart2(const char *line);
static void send_status_usart2(void);
static void draw_line(int8_t x0, int8_t y0, int8_t x1, int8_t y1, uint8_t character);
static void draw_clock_hands(uint8_t hour, uint8_t minute);
static void watchdog_start(void);
static const char *read_reset_cause(void);
static bool display_update(void);
void Error_Handler(void);

int main(void)
{
    HAL_Init();
    reset_cause = read_reset_cause();
    SystemClock_Config();   // can wait seconds for the crystal, so before the watchdog
    watchdog_start();
    rtc_init();
    MX_GPIO_Init();
    MX_DMA_Init();
    MX_USART1_UART_Init();
    MX_USART2_UART_Init();
    MX_I2C3_Init();
    bmp180_init(&hi2c3, 3, 1000);  // ultra high resolution, 1 Hz; retries if absent
    start_uart_rx();

    static int i, j;
    static int8_t posx, posy;
    static uint32_t blink_counter = 0;
    static float circle_angle = 0.0f;
    static uint32_t last_rtc_send_tick = 0;

    while (1)
    {
        IWDG->KR = 0xAAAA;  // the only place that feeds the watchdog
        bmp180_poll();

        // Reception stops if a restart fails in the interrupt; pick it up again here
        if (huart1.RxState == HAL_UART_STATE_READY) {
            start_uart_rx();
        }

        // Send RTC time and sensor reading every 1000ms (1 second)
        uint32_t current_tick = HAL_GetTick();
        if (current_tick - last_rtc_send_tick >= 1000) {
            send_status_usart2();
            last_rtc_send_tick = current_tick;
        }

        if (!display_update()) {
            continue;   // display is off, nothing to draw
        }

        // Local time; unknown until the ESP-01 has sent the time once
        uint8_t hour = 0;
        uint8_t minute = 0;
        bool time_known = rtc_get_local(&hour, &minute) == 0;

        // Calculate individual digits
        uint8_t hour_tens = (hour / 10);
        uint8_t hour_ones = (hour % 10) + 1;
        uint8_t min_tens = minute / 10;
        uint8_t min_ones = minute % 10;

        // // Display HH:MM format
        // // First digit (hour tens) - starting at position -80
        // posx = -80;
        // for (j = 0; j < 3; j++) {
        //     posy = 40;
        //     for (i = 0; i < 6; i++) {
        //         bitbang_character(digit_patterns[hour_tens][i][j], posy, posx);
        //         posy -= 10;
        //     }
        //     posx += 10;
        // }

        // // Second digit (hour ones) - starting at position -40
        // posx = -40;
        // for (j = 0; j < 3; j++) {
        //     posy = 40;
        //     for (i = 0; i < 6; i++) {
        //         bitbang_character(digit_patterns[hour_ones][i][j], posy, posx);
        //         posy -= 10;
        //     }
        //     posx += 10;
        // }

        // // Colon separator - blinking at position 5
        // posx = 5;
        // const uint8_t (*colon_pattern)[1] = (blink_counter < 50) ? colon_on : colon_off;
        // posy = 40;
        // for (i = 0; i < 6; i++) {
        //     bitbang_character(colon_pattern[i][0], posy, posx);
        //     posy -= 10;
        // }

        // // Third digit (minute tens) - starting at position 27
        // posx = 27;
        // for (j = 0; j < 3; j++) {
        //     posy = 40;
        //     for (i = 0; i < 6; i++) {
        //         bitbang_character(digit_patterns[min_tens][i][j], posy, posx);
        //         posy -= 10;
        //     }
        //     posx += 10;
        // }

        // // Fourth digit (minute ones) - starting at position 67
        // posx = 67;
        // for (j = 0; j < 3; j++) {
        //     posy = 40;
        //     for (i = 0; i < 6; i++) {
        //         bitbang_character(digit_patterns[min_ones][i][j], posy, posx);
        //         posy -= 10;
        //     }
        //     posx += 10;
        // }

        // Draw hour markers (1-12) at clock positions
        const float hour_radius = 100.0f;
        for (int hour = 1; hour <= 12; hour++) {
            // Calculate angle for this hour (12 o'clock = top = 90°, clockwise)
            // angle = 90° - (hour * 30°) for standard clock positions
            float hour_angle = (M_PI / 2.0f) - ((hour % 12) * M_PI / 6.0f);

            int8_t hour_x = (int8_t)(hour_radius * cosf(hour_angle));
            int8_t hour_y = (int8_t)(hour_radius * sinf(hour_angle));

            // Display digit: 0x31='1', 0x32='2', etc. For 10-12, just use first digit
            uint8_t digit_char;
            if (hour < 10) {
                digit_char = 0x30 + hour;  // '1' through '9'
            } else if (hour == 10) {
                digit_char = 0x31;  // '1' for position 10
            } else if (hour == 11) {
                digit_char = 0x31;  // '1' for position 11
            } else {
                digit_char = 0x31;  // '1' for position 12
            }

            bitbang_character(digit_char, hour_y, hour_x);
        }

        if (time_known) {
            draw_clock_hands(hour, minute);
        }

        bitbang_character(0xE2, 0,0);
        // Circular motion - character moves in a circle around the display
        // const float orbit_radius = 60.0f;
        // int8_t circle_x = (int8_t)(orbit_radius * cosf(circle_angle));
        // int8_t circle_y = (int8_t)(orbit_radius * sinf(circle_angle));

        // bitbang_character(0xE2, circle_y, circle_x);

        // Update angle - increment by PI/1000 per frame for ~2 second rotation
        // circle_angle -= (M_PI / 10.0f);
        // if (circle_angle <= (2.0f * M_PI)) {
        //     circle_angle += (2.0f * M_PI);
        // }

        // Blink counter for colon
        blink_counter++;
        if (blink_counter >= 100) {
            blink_counter = 0;
        }

        // Small delay for performance tuning
        // HAL_Delay(1);
    }
}

static void MX_GPIO_Init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitTypeDef gpio = {0};
    gpio.Pin = OUT_PIN;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH; // nice clean edges
    HAL_GPIO_Init(OUT_PORT, &gpio);

    // PA10 (DATA) and PA11 (CLOCK) for bit-bang aircraft display protocol
    gpio.Pin = GPIO_PIN_10 | GPIO_PIN_11;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);

#if POWER_BOARD
    __HAL_RCC_GPIOB_CLK_ENABLE();

    // Low before they become outputs, so the display can't flash on
    HAL_GPIO_WritePin(DISP_EN_PORT, DISP_EN_PIN, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DISP_FAULT_PORT, DISP_FAULT_PIN, GPIO_PIN_RESET);
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    gpio.Pin = DISP_EN_PIN;
    HAL_GPIO_Init(DISP_EN_PORT, &gpio);
    gpio.Pin = DISP_FAULT_PIN;
    HAL_GPIO_Init(DISP_FAULT_PORT, &gpio);

    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_PULLDOWN;  // a broken wire reads as "not OK"
    gpio.Pin = DISP_OK_PIN;
    HAL_GPIO_Init(DISP_OK_PORT, &gpio);
    gpio.Pull = GPIO_PULLUP;
    gpio.Pin = DISP_BUTTON_PIN;
    HAL_GPIO_Init(DISP_BUTTON_PORT, &gpio);

    HAL_Delay(1);  // let the button pull-up settle
    dp_init(&display_power, HAL_GetTick(),
            HAL_GPIO_ReadPin(DISP_BUTTON_PORT, DISP_BUTTON_PIN) == GPIO_PIN_RESET);
#endif
}

/**
 * @brief Apply the display supply rules.
 * @return true if the display is powered and may be drawn on. Without the power board: always.
 */
static bool display_update(void)
{
#if POWER_BOARD
    dp_step(&display_power, HAL_GetTick(),
            HAL_GPIO_ReadPin(DISP_BUTTON_PORT, DISP_BUTTON_PIN) == GPIO_PIN_RESET,
            HAL_GPIO_ReadPin(DISP_OK_PORT, DISP_OK_PIN) == GPIO_PIN_SET);

    HAL_GPIO_WritePin(DISP_EN_PORT, DISP_EN_PIN, dp_enable(&display_power) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DISP_FAULT_PORT, DISP_FAULT_PIN,
                      display_power.state == DP_FAULT ? GPIO_PIN_SET : GPIO_PIN_RESET);

    if (display_power.state != DP_ON) {
        // Don't drive the inputs of an unpowered display
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_10 | GPIO_PIN_11, GPIO_PIN_RESET);
        return false;
    }
#endif
    return true;
}

static void watchdog_start(void)
{
    __HAL_DBGMCU_FREEZE_IWDG();  // don't reset while a debugger has the CPU halted
    IWDG->KR = 0xCCCC;           // start
    IWDG->KR = 0x5555;           // unlock PR and RLR
    IWDG->PR = IWDG_PR_PR_1 | IWDG_PR_PR_0;  // LSI / 32
    IWDG->RLR = WATCHDOG_RELOAD;
    while (IWDG->SR != 0) {
    }
    IWDG->KR = 0xAAAA;
}

// Reads and clears the reset flags. The reset pin flag is set for every cause, so it comes last.
static const char *read_reset_cause(void)
{
    uint32_t csr = RCC->CSR;
    __HAL_RCC_CLEAR_RESET_FLAGS();

    if (csr & RCC_CSR_IWDGRSTF) return "watchdog";
    if (csr & RCC_CSR_SFTRSTF)  return "software";
    if (csr & RCC_CSR_BORRSTF)  return "power";
    if (csr & RCC_CSR_PINRSTF)  return "reset pin";
    return "other";
}

static void MX_DMA_Init(void)
{
    // Enable DMA1 clock
    __HAL_RCC_DMA1_CLK_ENABLE();

    // Configure DMA for USART1 RX (DMA1 Channel 5)
    hdma_usart1_rx.Instance = DMA1_Channel5;
    hdma_usart1_rx.Init.Request = DMA_REQUEST_2;  // USART1_RX
    hdma_usart1_rx.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_usart1_rx.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_usart1_rx.Init.MemInc = DMA_MINC_ENABLE;
    hdma_usart1_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart1_rx.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_usart1_rx.Init.Mode = DMA_NORMAL;
    hdma_usart1_rx.Init.Priority = DMA_PRIORITY_LOW;

    if (HAL_DMA_Init(&hdma_usart1_rx) != HAL_OK) {
        Error_Handler();
    }

    // Disable half-transfer interrupt (only want complete transfer + idle)
    __HAL_DMA_DISABLE_IT(&hdma_usart1_rx, DMA_IT_HT);

    // DMA interrupt priority
    HAL_NVIC_SetPriority(DMA1_Channel5_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel5_IRQn);

    // Configure DMA for USART2 TX (DMA1 Channel 7)
    hdma_usart2_tx.Instance = DMA1_Channel7;
    hdma_usart2_tx.Init.Request = DMA_REQUEST_2;  // USART2_TX
    hdma_usart2_tx.Init.Direction = DMA_MEMORY_TO_PERIPH;
    hdma_usart2_tx.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_usart2_tx.Init.MemInc = DMA_MINC_ENABLE;
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_tx.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_usart2_tx.Init.Mode = DMA_NORMAL;
    hdma_usart2_tx.Init.Priority = DMA_PRIORITY_LOW;

    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {
        Error_Handler();
    }

    // DMA interrupt priority
    HAL_NVIC_SetPriority(DMA1_Channel7_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel7_IRQn);
}

static void MX_USART1_UART_Init(void)
{
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_USART1_CLK_ENABLE();

    GPIO_InitTypeDef gpio = {0};
    gpio.Pin = GPIO_PIN_6 | GPIO_PIN_7;
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOB, &gpio);

    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;

    // Link DMA handle to UART
    __HAL_LINKDMA(&huart1, hdmarx, hdma_usart1_rx);

    HAL_UART_Init(&huart1);

    // Enable USART1 interrupt for DMA callbacks
    HAL_NVIC_SetPriority(USART1_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

static void MX_USART2_UART_Init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_USART2_CLK_ENABLE();

    GPIO_InitTypeDef gpio = {0};
    gpio.Pin = GPIO_PIN_2; // PA2 -> VCP TX
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    huart2.Instance = USART2;
    huart2.Init.BaudRate = 115200;
    huart2.Init.WordLength = UART_WORDLENGTH_8B;
    huart2.Init.StopBits = UART_STOPBITS_1;
    huart2.Init.Parity = UART_PARITY_NONE;
    huart2.Init.Mode = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;

    // Link DMA handle to UART2 TX
    __HAL_LINKDMA(&huart2, hdmatx, hdma_usart2_tx);

    HAL_UART_Init(&huart2);

    // Enable USART2 interrupt for DMA callbacks
    HAL_NVIC_SetPriority(USART2_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

// BMP180 on I2C3: PA7 = SCL (Nucleo A6), PB4 = SDA (Nucleo D12).
// I2C1's pins are taken by USART1 (PB6/PB7) and the display bit-bang (PA10).
static void MX_I2C3_Init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C3_CLK_ENABLE();  // kernel clock defaults to PCLK1 (80 MHz)

    GPIO_InitTypeDef gpio = {0};
    gpio.Mode = GPIO_MODE_AF_OD;
    gpio.Pull = GPIO_PULLUP;  // weak backup; the breakout has its own pull-ups
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF4_I2C3;
    gpio.Pin = GPIO_PIN_7;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_4;
    HAL_GPIO_Init(GPIOB, &gpio);

    hi2c3.Instance = I2C3;
    hi2c3.Init.Timing = 0x10909CEC;  // 100 kHz standard mode @ 80 MHz (CubeMX)
    hi2c3.Init.OwnAddress1 = 0;
    hi2c3.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    hi2c3.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c3.Init.OwnAddress2 = 0;
    hi2c3.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
    hi2c3.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c3.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;

    if (HAL_I2C_Init(&hi2c3) != HAL_OK) {
        Error_Handler();
    }
    HAL_I2CEx_ConfigAnalogFilter(&hi2c3, I2C_ANALOGFILTER_ENABLE);
}

static void start_uart_rx(void)
{
    // Use DMA with idle line detection - receives until line goes idle (message complete)
    HAL_StatusTypeDef status = HAL_UARTEx_ReceiveToIdle_DMA(&huart1, (uint8_t *)esp_rx_line, ESP_RX_BUF_LEN);
    if (status == HAL_OK) {
        // HAL enables the half-transfer interrupt on every start. A time line is about as long as half
        // the buffer, so that interrupt would hand us a line that is cut off.
        __HAL_DMA_DISABLE_IT(&hdma_usart1_rx, DMA_IT_HT);
    }
    // On failure the main loop tries again
}

static int parse_int_field(const char *line, const char *key, int *out)
{
    const char *p = strstr(line, key);
    
    if (!p) 
        return 0;
    
    p = strchr(p, ':');
    
    if (!p) 
        return 0;
    
    p++;
    
    while (*p == ' ' || *p == '\t') 
        p++;
    
    char *end = NULL;
    long v = strtol(p, &end, 10);
    
    if (p == end) 
        return 0;
    
    *out = (int)v;
    
    return 1;
}

static int has_type_time(const char *line)
{
    return strstr(line, "\"type\":\"time\"") != NULL;
}

static void process_line(const char *line)
{
    if (!has_type_time(line)) {
        return;
    }

    int epoch, year, month, day, hour, minute, second;
    if (parse_int_field(line, "\"epoch\"", &epoch) &&
        parse_int_field(line, "\"year\"", &year) &&
        parse_int_field(line, "\"month\"", &month) &&
        parse_int_field(line, "\"day\"", &day) &&
        parse_int_field(line, "\"hour\"", &hour) &&
        parse_int_field(line, "\"minute\"", &minute) &&
        parse_int_field(line, "\"second\"", &second)) {

        // Sync RTC with NTP time
        if (rtc_sync_from_esp((uint16_t)year, (uint8_t)month, (uint8_t)day,
                              (uint8_t)hour, (uint8_t)minute, (uint8_t)second,
                              (uint32_t)epoch) == 0) {
            // Minutes from UTC to local time. ESP-01 firmware before 2.1 doesn't send it: show UTC.
            int offset = 0;
            parse_int_field(line, "\"offset\"", &offset);
            rtc_set_utc_offset(offset);
        }
    }
}

static void echo_line_usart2(const char *line)
{
    // Skip if previous echo still in progress
    if (echo_busy) {
        return;
    }

    size_t len = strlen(line);
    if (len > 0 && len < ESP_RX_BUF_LEN) {
        echo_busy = 1;

        // Copy to echo buffer and add newline
        memcpy(echo_buffer, line, len);
        echo_buffer[len] = '\n';

        // Non-blocking DMA transmit
        HAL_UART_Transmit_DMA(&huart2, (uint8_t *)echo_buffer, len + 1);
    }
}

static void send_status_usart2(void)
{
    // Skip if previous transmission still in progress
    if (status_tx_busy || echo_busy) {
        return;
    }

    int len = 0;
    if (reset_cause) {
        // Once after every start
        len = snprintf(status_tx_buffer, sizeof(status_tx_buffer), "RESET: %s\n", reset_cause);
        reset_cause = NULL;
    }

#if POWER_BOARD
    static const char *const state_names[] = {"off", "starting", "on", "fault"};
    len += snprintf(status_tx_buffer + len, sizeof(status_tx_buffer) - len,
                    "DISPLAY: %s\n", state_names[display_power.state]);
#endif

    rtc_time_t current_time;
    if (rtc_get_time(&current_time) == 0) {
        // Format RTC time: "RTC: 2025-12-26 14:30:45\n"
        len += snprintf(status_tx_buffer + len, sizeof(status_tx_buffer) - len,
                       "RTC: %04u-%02u-%02u %02u:%02u:%02u\n",
                       current_time.year, current_time.month, current_time.day,
                       current_time.hour, current_time.minute, current_time.second);
    }

    // Integer formatting: nano.specs printf has no %f support
    bmp180_reading_t r;
    if (bmp180_get(&r) == 0) {
        int t = r.temperature_dc;
        int alt_dm = (int)lroundf(r.altitude_m * 10.0f);
        len += snprintf(status_tx_buffer + len, sizeof(status_tx_buffer) - len,
                        "BMP180: T=%s%d.%d C P=%ld.%02ld hPa Alt=%s%d.%d m\n",
                        t < 0 ? "-" : "", abs(t) / 10, abs(t) % 10,
                        (long)(r.pressure_pa / 100), (long)(r.pressure_pa % 100),
                        alt_dm < 0 ? "-" : "", abs(alt_dm) / 10, abs(alt_dm) % 10);
    } else {
        len += snprintf(status_tx_buffer + len, sizeof(status_tx_buffer) - len,
                        "BMP180: no sensor\n");
    }

    if (len > 0 && len < (int)sizeof(status_tx_buffer)) {
        status_tx_busy = 1;
        HAL_UART_Transmit_DMA(&huart2, (uint8_t *)status_tx_buffer, len);
    }
}

// DMA RX Event callback - called when idle line detected or buffer full
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if (huart->Instance != USART1) {
        return;
    }

    // Prevent duplicate processing if callback fires multiple times
    if (uart_rx_busy) {
        return;
    }
    uart_rx_busy = 1;

    // Toggle PA8 to show callback is being called
    HAL_GPIO_TogglePin(OUT_PORT, OUT_PIN);

    // Null-terminate the received data
    if (Size > 0 && Size < ESP_RX_BUF_LEN) {
        esp_rx_line[Size] = '\0';

        // Process and echo the line
        process_line(esp_rx_line);
        echo_line_usart2(esp_rx_line);  // Non-blocking DMA echo
    }

    // Restart DMA reception for next message
    start_uart_rx();

    uart_rx_busy = 0;
}

// UART TX complete callback - called when DMA finishes transmitting
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        echo_busy = 0;      // Ready for next echo
        status_tx_busy = 0; // Ready for next status transmission
    }
}

// UART error callback to restart reception on error
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1) {
        start_uart_rx();
    } else if (huart->Instance == USART2) {
        echo_busy = 0;      // Clear busy flag on error
        status_tx_busy = 0; // Clear status busy flag on error
    }
}

// NOTE: check that indeed using only MSI for SYSCLK we can achieve 80MHz, it seems for this board the MSI maxes out at 48MHz. No PLL available then.
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    RCC_PeriphCLKInitTypeDef periph_clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
#ifdef PWR_REGULATOR_VOLTAGE_SCALE1_BOOST
    HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);
#else
    HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1);
#endif

    // Enable backup domain access for LSE configuration
    HAL_PWR_EnableBkUpAccess();

    // Configure LSE and MSI with LSE calibration
    osc.OscillatorType = RCC_OSCILLATORTYPE_MSI | RCC_OSCILLATORTYPE_LSE;
  
    // LSE configuration for RTC
    osc.LSEState = RCC_LSE_ON;

    // MSI configuration with LSE calibration enabled
    osc.MSIState = RCC_MSI_ON;
    osc.HSEState       = RCC_HSE_OFF;//CHECKME, we rely purely on MSI
    osc.HSIState       = RCC_HSI_OFF;//CHECKME, we rely purely on MSI
    osc.MSIClockRange = RCC_MSIRANGE_6;  // 4 MHz
    osc.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
    osc.MSIClockRange = RCC_MSIRANGE_6; //RCC_CR_MSIRANGE_7

    // PLL configuration: MSI 4 MHz × 40 ÷ 2 = 80 MHz SYSCLK
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_MSI;
    osc.PLL.PLLM = 1;
    osc.PLL.PLLN = 40;
    osc.PLL.PLLR = RCC_PLLR_DIV2;
    osc.PLL.PLLP = RCC_PLLP_DIV7;
    osc.PLL.PLLQ = RCC_PLLQ_DIV4;

    ///\note Prior to enable the PLL-mode of the MSI for automatic hardware
    ///      calibration LSE oscillator is to be enabled with HAL_RCC_OscConfig().
    if (HAL_RCC_OscConfig(&osc) != HAL_OK)
    {
        Error_Handler();
    }

    // Enable MSI auto-calibration using LSE
    HAL_RCCEx_EnableMSIPLLMode();
    // See: https://community.st.com/t5/stm32-mcus-products/stm32l4-msi-pll-mode-auto-trimming-with-lse-stable-only-when/td-p/324258
    //_HAL_RCC_SET_MSIPLLEN();  

    // Configure RTC clock source to use LSE
    periph_clk.PeriphClockSelection = RCC_PERIPHCLK_RTC;
    periph_clk.RTCClockSelection = RCC_RTCCLKSOURCE_LSE;
    if (HAL_RCCEx_PeriphCLKConfig(&periph_clk) != HAL_OK)
    {
        Error_Handler();
    }

    // Enable RTC APB clock
    __HAL_RCC_RTC_ENABLE();

    clk.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                    RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV1;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;

    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_4) != HAL_OK)
    {
        Error_Handler();
    }
}

/**
 * @brief Draws a line using Bresenham's algorithm with pixel character 0xD5
 * @param x0 Starting X coordinate
 * @param y0 Starting Y coordinate
 * @param x1 Ending X coordinate
 * @param y1 Ending Y coordinate
 * @param character Character to use for drawing (typically 0xD5 for pixels)
 */
static void draw_line(int8_t x0, int8_t y0, int8_t x1, int8_t y1, uint8_t character)
{
    int16_t dx = abs(x1 - x0);  // Use int16_t to prevent overflow
    int16_t dy = abs(y1 - y0);
    int8_t sx = (x0 < x1) ? 1 : -1;
    int8_t sy = (y0 < y1) ? 1 : -1;
    int16_t err = dx - dy;       // Error term needs int16_t
    int8_t x = x0;
    int8_t y = y0;
    uint8_t step_counter = 0;
    const uint8_t step_size = 5;  // Draw every 3rd pixel

    while (1) {
        // Draw pixel at current position (only every Nth step)
        if (step_counter % step_size == 0) {
            bitbang_character(character, y, x);
        }
        step_counter++;

        // Check if we've reached the end point
        if (x == x1 && y == y1) {
            break;
        }

        int16_t e2 = 2 * err;  // This can overflow int8_t, needs int16_t

        if (e2 > -dy) {
            err -= dy;
            x += sx;
        }

        if (e2 < dx) {
            err += dx;
            y += sy;
        }
    }
}

/**
 * @brief Draws hour and minute hands on the clock display
 * @param hour Current hour (0-23)
 * @param minute Current minute (0-59)
 */
static void draw_clock_hands(uint8_t hour, uint8_t minute)
{
    // Convert 24-hour to 12-hour format for clock hand positioning
    uint8_t hour_12 = hour % 12;

    // Calculate minute hand angle (12 o'clock = top = 90°, clockwise)
    // Each minute = 6 degrees, minute hand length = 80 pixels
    float minute_angle = (M_PI / 2.0f) - (minute * M_PI / 30.0f);
    int8_t minute_x = (int8_t)(80.0f * cosf(minute_angle));
    int8_t minute_y = (int8_t)(80.0f * sinf(minute_angle));

    // Calculate hour hand angle
    // Each hour = 30 degrees, plus offset for minutes (0.5 degrees per minute)
    // Hour hand length = 50 pixels
    float hour_angle = (M_PI / 2.0f) - ((hour_12 * M_PI / 6.0f) + (minute * M_PI / 360.0f));
    int8_t hour_x = (int8_t)(50.0f * cosf(hour_angle));
    int8_t hour_y = (int8_t)(50.0f * sinf(hour_angle));

    // Draw minute hand (from center to minute position) with pixel character 0xD5
    draw_line(0, 0, minute_x, minute_y, 0xD5);

    // Draw hour hand (from center to hour position) with pixel character 0xD5
    draw_line(0, 0, hour_x, hour_y, 0xD5);
}

// Also called by the CPU fault handlers. Restarting is safe: the display supplies start off.
void Error_Handler(void)
{
    __disable_irq();
#if POWER_BOARD
    DISP_EN_PORT->BSRR = (uint32_t)DISP_EN_PIN << 16;  // off now, without relying on the HAL
#endif
    NVIC_SystemReset();
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;
    Error_Handler();
}
#endif
