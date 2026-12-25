#include "stm32l4xx_hal.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "spi_bitbang_master.h"
#include "rtc_manager.h"
#include "bmp180.h"
#include "display_power.h"
#include "link.h"
#include "scenes.h"
#if LOADER
#include "update.h"
#endif

#define FW_VERSION "3.0"

#define LED_GPIO_PORT GPIOA
#define LED_PIN       GPIO_PIN_5
#define OUT_PORT    GPIOA
#define OUT_PIN     GPIO_PIN_8   // PA8
#define ESP_RX_BUF_LEN 1024   // DMA ring, 89 ms at 115200 baud; the longest frame takes about 30 ms
#define ESP_LINE_MAX   256
#define ESP_TX_BUF_LEN 640    // a picture of the tube: 150 characters of 3 bytes in base64
#define FRAME_MIN_MS   10     // same brightness for scenes with few characters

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
#endif

static display_power_t display_power;
static link_state_t box;          // scene and requests from the web app
static frame_t frame;

UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;
I2C_HandleTypeDef hi2c3;
DMA_HandleTypeDef hdma_usart1_rx;
DMA_HandleTypeDef hdma_usart1_tx;
DMA_HandleTypeDef hdma_usart2_tx;

static uint8_t esp_rx_ring[ESP_RX_BUF_LEN];
static uint16_t esp_rx_tail;
static char esp_line[ESP_LINE_MAX];
static uint16_t esp_line_len;
static bool esp_line_bad;
static char esp_tx_buf[ESP_TX_BUF_LEN];
#if LOADER
static char update_reply[24];     // waits here until the link is free
static uint32_t restart_at;
#endif
static char echo_buffer[ESP_LINE_MAX + 1];  // +1 for newline
static volatile uint8_t echo_busy = 0;

// Periodic status (RTC time + BMP180 reading) transmission buffer
static char status_tx_buffer[160];
static volatile uint8_t status_tx_busy = 0;

static const char *reset_cause = "";

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_I2C3_Init(void);
static void start_uart_rx(void);
static void esp_receive(void);
static bool esp_send(const char *payload);
static void handle_requests(void);
static void send_to_esp(void);
static void draw_scene(void);
static void process_line(char *line);
static int has_type_time(const char *line);
static int parse_int_field(const char *line, const char *key, int *out);
static void echo_line_usart2(const char *line);
static void send_status_usart2(void);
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
    link_init(&box);

    uint32_t last_status = 0;
    while (1)
    {
        IWDG->KR = 0xAAAA;  // the only place that feeds the watchdog
        uint32_t frame_start = HAL_GetTick();

        bmp180_poll();
        esp_receive();
        handle_requests();

        if (frame_start - last_status >= 1000) {
            send_status_usart2();
            last_status = frame_start;
        }
        send_to_esp();

        if (display_update()) {
            draw_scene();
            while (HAL_GetTick() - frame_start < FRAME_MIN_MS) {
            }
        }
    }
}

static void draw_scene(void)
{
    scene_in_t *in = &box.scene;
    rtc_time_t t;
    in->ms = HAL_GetTick();
    in->time_ok = rtc_get_local(&in->hour, &in->minute) == 0 && rtc_get_time(&t) == 0;
    if (in->time_ok) {
        in->second = t.second;
    }

    bmp180_reading_t r;
    in->env_ok = bmp180_get(&r) == 0;
    if (in->env_ok) {
        in->temp_dc = r.temperature_dc;
        in->press_pa = r.pressure_pa;
    }

    scene_render(in, &frame);
    for (uint16_t i = 0; i < frame.n; i++) {
        // A long frame may not delay the reaction to a supply failure
        if (i % 16 == 15 && !display_update()) {
            return;
        }
        bitbang_character(frame.g[i].code, frame.g[i].y, frame.g[i].x);
    }
}

/// @brief Carry out what the web app asked for
static void handle_requests(void)
{
    uint32_t now = HAL_GetTick();

    if (box.sleep_min) {
        display_power.max_on_ms = box.sleep_min * 60000u;
        box.sleep_min = 0;
    }
    if (box.power >= 0) {
        dp_request(&display_power, now, box.power == 1);
        box.power = -1;
    }

#if LOADER
    if (!update_reply[0]) {
        update_poll(now, update_reply);
    }
    if (update_state != UPDATE_IDLE && dp_enable(&display_power)) {
        dp_request(&display_power, now, false);  // the button can't switch it on during an update
    }
    if (update_state == UPDATE_READY && !restart_at) {
        restart_at = now + 500;                  // time to send the answer
    }
    if (restart_at && (int32_t)(now - restart_at) >= 0) {
        NVIC_SystemReset();
    }
#endif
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
#else
    // The display has its own supply: "off" only stops the drawing, and there is no time limit
    dp_init(&display_power, HAL_GetTick(), false);
    display_power.max_on_ms = 0;
    dp_request(&display_power, HAL_GetTick(), true);
#endif
}

/**
 * @brief Apply the display supply rules.
 * @return true if the display is powered and may be drawn on. Without the power board: always.
 */
static bool display_update(void)
{
    uint32_t now = HAL_GetTick();
#if POWER_BOARD
    bmp180_reading_t r;
    if (bmp180_get(&r) == 0) {
        dp_temperature(&display_power, now, r.temperature_dc);
    }
    dp_step(&display_power, now,
            HAL_GPIO_ReadPin(DISP_BUTTON_PORT, DISP_BUTTON_PIN) == GPIO_PIN_RESET,
            HAL_GPIO_ReadPin(DISP_OK_PORT, DISP_OK_PIN) == GPIO_PIN_SET);

    HAL_GPIO_WritePin(DISP_EN_PORT, DISP_EN_PIN, dp_enable(&display_power) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DISP_FAULT_PORT, DISP_FAULT_PIN,
                      display_power.state == DP_FAULT ? GPIO_PIN_SET : GPIO_PIN_RESET);
#else
    dp_step(&display_power, now, false, true);
#endif

    if (display_power.state != DP_ON) {
        // Don't drive the inputs of an unpowered display
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_10 | GPIO_PIN_11, GPIO_PIN_RESET);
        return false;
    }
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

    // USART1 RX (DMA1 Channel 5): fills a ring that the main loop empties, without interrupts
    hdma_usart1_rx.Instance = DMA1_Channel5;
    hdma_usart1_rx.Init.Request = DMA_REQUEST_2;  // USART1_RX
    hdma_usart1_rx.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_usart1_rx.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_usart1_rx.Init.MemInc = DMA_MINC_ENABLE;
    hdma_usart1_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart1_rx.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_usart1_rx.Init.Mode = DMA_CIRCULAR;
    hdma_usart1_rx.Init.Priority = DMA_PRIORITY_HIGH;

    if (HAL_DMA_Init(&hdma_usart1_rx) != HAL_OK) {
        Error_Handler();
    }

    // USART1 TX (DMA1 Channel 4)
    hdma_usart1_tx.Instance = DMA1_Channel4;
    hdma_usart1_tx.Init = hdma_usart1_rx.Init;
    hdma_usart1_tx.Init.Direction = DMA_MEMORY_TO_PERIPH;
    hdma_usart1_tx.Init.Mode = DMA_NORMAL;
    hdma_usart1_tx.Init.Priority = DMA_PRIORITY_LOW;

    if (HAL_DMA_Init(&hdma_usart1_tx) != HAL_OK) {
        Error_Handler();
    }

    HAL_NVIC_SetPriority(DMA1_Channel4_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel4_IRQn);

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
    // A late read must not stop reception: a damaged line is dropped by its checksum
    huart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_RXOVERRUNDISABLE_INIT;
    huart1.AdvancedInit.OverrunDisable = UART_ADVFEATURE_OVERRUN_DISABLE;

    __HAL_LINKDMA(&huart1, hdmarx, hdma_usart1_rx);
    __HAL_LINKDMA(&huart1, hdmatx, hdma_usart1_tx);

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
    if (HAL_UART_Receive_DMA(&huart1, esp_rx_ring, ESP_RX_BUF_LEN) != HAL_OK) {
        Error_Handler();
    }
    // The HAL stops reception on a noise or framing error, which the ESP-01's start-up messages at
    // another baud rate always cause. With these interrupts off, reception just goes on.
    CLEAR_BIT(huart1.Instance->CR3, USART_CR3_EIE);
    CLEAR_BIT(huart1.Instance->CR1, USART_CR1_PEIE);
    __HAL_DMA_DISABLE_IT(&hdma_usart1_rx, DMA_IT_HT | DMA_IT_TC | DMA_IT_TE);
    esp_rx_tail = 0;
}

/// @brief Take the received characters out of the ring and handle complete lines
static void esp_receive(void)
{
    uint16_t head = (uint16_t)((ESP_RX_BUF_LEN - __HAL_DMA_GET_COUNTER(&hdma_usart1_rx)) % ESP_RX_BUF_LEN);
    while (esp_rx_tail != head) {
        char c = (char)esp_rx_ring[esp_rx_tail];
        esp_rx_tail = (esp_rx_tail + 1) % ESP_RX_BUF_LEN;
        if (c == '\n') {
            esp_line[esp_line_len] = '\0';
            if (esp_line_len && !esp_line_bad) {
                process_line(esp_line);
            }
            esp_line_len = 0;
            esp_line_bad = false;
        } else if (c == '\0' || esp_line_len >= ESP_LINE_MAX - 1) {
            esp_line_bad = true;   // skip the rest of this line
        } else {
            esp_line[esp_line_len++] = c;
        }
    }
}

/// @brief Send one message to the ESP-01. Returns false if the previous one is still on its way.
static bool esp_send(const char *payload)
{
    if (huart1.gState != HAL_UART_STATE_READY) {
        return false;
    }
    size_t n = link_wrap(esp_tx_buf, sizeof(esp_tx_buf), payload);
    return n && HAL_UART_Transmit_DMA(&huart1, (uint8_t *)esp_tx_buf, (uint16_t)n) == HAL_OK;
}

/// @brief Status every second, and a picture of the tube twice a second while somebody watches
static void send_to_esp(void)
{
    static uint32_t last_status, last_picture;
    static char out[ESP_TX_BUF_LEN];
    uint32_t now = HAL_GetTick();

#if LOADER
    if (update_reply[0]) {
        if (esp_send(update_reply)) {
            update_reply[0] = '\0';
        }
        return;
    }
    if (update_state != UPDATE_IDLE) {
        return;
    }
#endif

    if (now - last_status >= 1000) {
        const display_power_t *dp = &display_power;
        uint32_t left = 0;
        if (dp->state == DP_ON && dp->max_on_ms) {
            left = (dp->max_on_ms - (now - dp->state_since)) / 60000u + 1;
        }
        char env[24] = ",";
        bmp180_reading_t r;
        if (bmp180_get(&r) == 0) {
            snprintf(env, sizeof(env), "%d,%ld", r.temperature_dc, (long)r.pressure_pa);
        }
        snprintf(out, sizeof(out), "S%d,%d,%d,%d,%lu,%s,%lu,%d,%d,%s,%s", dp->state, dp->fault,
                 box.scene.scene, box.scene.range, (unsigned long)left, env, (unsigned long)(now / 1000u),
                 LOADER, POWER_BOARD, FW_VERSION, reset_cause);
        if (esp_send(out)) {
            last_status = now;
        }
    } else if ((int32_t)(box.watch_until - now) > 0 && now - last_picture >= 500 &&
               display_power.state == DP_ON) {
        out[0] = 'F';
        base64_encode(out + 1, (const uint8_t *)frame.g, frame.n * sizeof(glyph_t));
        if (esp_send(out)) {
            last_picture = now;
        }
    }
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

static void process_line(char *line)
{
    HAL_GPIO_TogglePin(OUT_PORT, OUT_PIN);  // PA8 shows that lines arrive

    if (line[0] == '$') {
        const char *payload = link_check(line);
        if (!payload) {
            return;  // damaged
        }
        if (payload[0] == 'U') {
#if LOADER
            // Switch off first; the command is sent again when no answer comes
            if (dp_enable(&display_power)) {
                box.power = 0;
            } else {
                update_command(payload, HAL_GetTick(), update_reply);
            }
#else
            esp_send("UXno loader");
#endif
        } else {
            link_command(&box, payload, HAL_GetTick());
        }
        return;
    }

    echo_line_usart2(line);  // the ESP-01's JSON messages are for people as well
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
    if (len > 0 && len < ESP_LINE_MAX) {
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
    static bool reset_reported;
    if (!reset_reported) {
        // Once after every start
        len = snprintf(status_tx_buffer, sizeof(status_tx_buffer), "RESET: %s\n", reset_cause);
        reset_reported = true;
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
    if (huart->Instance == USART2) {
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
