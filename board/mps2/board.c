/* QEMU mps2-an385 (Cortex-M3) and mps2-an386 (Cortex-M4F). */
#include "board.h"
#define REG(a) (*(volatile uint32_t *)(a))
void board_init(void)
{
    REG(0x40004010u) = 16; /* UART0: divisor, then transmit on */
    REG(0x40004008u) = 1;
    REG(0x40000008u) = 0xFFFFFFFFu; /* timer 0 counts down from here */
    REG(0x40000004u) = 0xFFFFFFFFu;
    REG(0x40000000u) = 1;
}
void board_putc(char c)
{
    while (REG(0x40004004u) & 1u) {}
    REG(0x40004000u) = (uint8_t)c;
}
uint32_t board_cycles(void) { return ~REG(0x40000004u); }
void board_exit(int code)
{
    register int op __asm("r0") = 0x18; /* semihosting SYS_EXIT */
    register int arg __asm("r1") = code == 0 ? 0x20026 : 0x20023;
    __asm volatile("bkpt 0xAB" : : "r"(op), "r"(arg));
    for (;;) {}
}
