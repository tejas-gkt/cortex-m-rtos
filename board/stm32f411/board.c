/* STM32F411 "Black Pill": 25 MHz crystal, 96 MHz core, USART1 on PA9 at 115200. */
#include "board.h"
#define REG(a) (*(volatile uint32_t *)(a))
#define RCC 0x40023800u
#define FLASH_ACR REG(0x40023C00u)
#define GPIOA 0x40020000u
#define USART1 0x40011000u
#define TIM2 0x40000000u

static int wait_for(uint32_t reg, uint32_t mask, uint32_t want)
{
    for (uint32_t i = 0; i < 1000000u; i++)
        if ((REG(reg) & mask) == want) return 1;
    return 0;
}
void board_init(void)
{
    uint32_t apb2 = 16000000u;
    REG(RCC + 0x40u) |= 1u << 28; /* PWR, for voltage scale 1 */
    REG(0x40007000u) |= 3u << 14;
    REG(RCC) |= 1u << 16; /* crystal on */
    if (wait_for(RCC, 1u << 17, 1u << 17)) {
        /* 25 MHz / 25 * 192 / 2 = 96 MHz, and / 4 = 48 MHz for USB */
        REG(RCC + 0x04u) = 25u | (192u << 6) | (0u << 16) | (1u << 22) | (4u << 24);
        REG(RCC) |= 1u << 24;
        if (wait_for(RCC, 1u << 25, 1u << 25)) {
            FLASH_ACR = 3u | (7u << 8);              /* 3 wait states, caches on */
            REG(RCC + 0x08u) = (4u << 10) | 2u;      /* APB1 at half speed, use the PLL */
            if (wait_for(RCC + 0x08u, 3u << 2, 2u << 2)) apb2 = 96000000u;
        }
    }
    REG(RCC + 0x30u) |= 1u;                /* GPIOA */
    REG(RCC + 0x44u) |= (1u << 4);         /* USART1 */
    REG(RCC + 0x40u) |= 1u;                /* TIM2 */
    (void)REG(RCC + 0x44u);
    REG(GPIOA) = (REG(GPIOA) & ~(3u << 18)) | (2u << 18); /* PA9: alternate function 7 */
    REG(GPIOA + 0x24u) = (REG(GPIOA + 0x24u) & ~(15u << 4)) | (7u << 4);
    REG(USART1 + 0x08u) = (apb2 + 57600u) / 115200u;
    REG(USART1 + 0x0Cu) = (1u << 13) | (1u << 3);
    REG(TIM2 + 0x2Cu) = 0xFFFFFFFFu; /* 32-bit timer at the core clock */
    REG(TIM2 + 0x14u) = 1;
    REG(TIM2) = 1;
}
void board_putc(char c)
{
    while (!(REG(USART1) & (1u << 7))) {}
    REG(USART1 + 0x04u) = (uint8_t)c;
}
uint32_t board_cycles(void) { return REG(TIM2 + 0x24u); }
void board_exit(int code)
{
    (void)code;
    __asm volatile("cpsid i");
    for (;;) {}
}
