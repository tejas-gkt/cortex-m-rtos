/* Reset, vector table, newlib output. Shared by all boards. */
#include <stdint.h>
#include <stdio.h>

#include "board.h"
#include "os.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
int main(void);
void Reset_Handler(void)
{
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
#if defined(__ARM_FP)
    *(volatile uint32_t *)0xE000ED88u |= 0xFu << 20;
    __asm volatile("dsb\n isb");
#endif
    __asm volatile("cpsid i");
    board_init();
    main();
    board_exit(0);
}
void Default_Handler(void) { os_panic("unexpected interrupt or fault"); }
#define WEAK __attribute__((weak, alias("Default_Handler")))
void HardFault_Handler(void) WEAK;
void MemManage_Handler(void) WEAK;
void SVC_Handler(void) WEAK;
void PendSV_Handler(void) WEAK;
void SysTick_Handler(void) WEAK;
void Test_IRQHandler(void) WEAK;

#define NUM_IRQ 96
typedef void (*vector)(void);
__attribute__((section(".vectors"), used)) static const vector vectors[16 + NUM_IRQ] = {
    (vector)&_estack, Reset_Handler, Default_Handler, HardFault_Handler,
    MemManage_Handler, Default_Handler, Default_Handler, 0, 0, 0, 0,
    SVC_Handler, Default_Handler, 0, PendSV_Handler, SysTick_Handler,
    [16 ... 15 + BOARD_TEST_IRQ] = Default_Handler,
    [16 + BOARD_TEST_IRQ] = Test_IRQHandler,
    [17 + BOARD_TEST_IRQ ... 15 + NUM_IRQ] = Default_Handler,
};

int _write(int fd, const char *p, int n)
{
    (void)fd;
    for (int i = 0; i < n; i++) board_putc(p[i]);
    return n;
}
/* newlib's stdio refers to these; there are no files here. */
int _close(int fd) { (void)fd; return -1; }
int _fstat(int fd, void *st) { (void)fd; (void)st; return -1; }
int _isatty(int fd) { (void)fd; return 1; }
int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; return 0; }
int _read(int fd, char *p, int n) { (void)fd; (void)p; (void)n; return 0; }
