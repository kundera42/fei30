// Small program at the start of flash. It installs an update that the main program has stored, then
// starts the main program. It is only written over USB and never changes itself.
#include "flash_map.h"
#include "flash_ops.h"
#include "install.h"
#include "stm32l4xx.h"

int main(void)
{
    install_if_needed();

    if (app_looks_valid(flash_ptr(APP_ADDR))) {
        const uint32_t *v = (const uint32_t *)APP_ADDR;
        SCB->VTOR = APP_ADDR;
        __DSB();
        __ISB();
        __set_MSP(v[0]);
        ((void (*)(void))v[1])();
    }

    // Nothing to start: blink the Nucleo's green light (PB3) and wait for USB
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOBEN;
    (void)RCC->AHB2ENR;
    GPIOB->MODER = (GPIOB->MODER & ~GPIO_MODER_MODE3) | GPIO_MODER_MODE3_0;
    for (;;) {
        GPIOB->ODR ^= GPIO_ODR_OD3;
        for (volatile uint32_t i = 0; i < 200000; i++) {
        }
        IWDG->KR = 0xAAAA;
    }
}

// The startup code calls this before main(); the reset values (4 MHz) are fine here
void SystemInit(void)
{
    SCB->CPACR |= 0xFu << 20;
}
