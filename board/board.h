#ifndef BOARD_H
#define BOARD_H
#include <stdint.h>
#include "board_config.h" /* BOARD_HZ, BOARD_TICK_HZ, BOARD_TEST_IRQ */
void board_init(void);
void board_putc(char c);
uint32_t board_cycles(void);          /* free-running at BOARD_HZ */
_Noreturn void board_exit(int code);  /* ends the emulator, or stops */
#endif
