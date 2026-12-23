/* ARMv7-M port: PendSV context switch, BASEPRI critical sections, MPU stack
 * guard, lazy FPU state. Runs on Cortex-M3, and on M4 with or without the FPU. */
#include "port.h"
#include "board.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define SYST_CSR REG(0xE000E010u)
#define SYST_RVR REG(0xE000E014u)
#define SYST_CVR REG(0xE000E018u)
#define ICSR REG(0xE000ED04u)
#define SHPR2 REG(0xE000ED1Cu)
#define SHPR3 REG(0xE000ED20u)
#define SHCSR REG(0xE000ED24u)
#define CFSR REG(0xE000ED28u)
#define MMFAR REG(0xE000ED34u)
#define CPACR REG(0xE000ED88u)
#define MPU_CTRL REG(0xE000ED94u)
#define MPU_RNR REG(0xE000ED98u)
#define MPU_RBAR REG(0xE000ED9Cu)
#define MPU_RASR REG(0xE000EDA0u)
#define FPCCR REG(0xE000EF34u)

/* Interrupts more urgent than this (a smaller number) are never masked by the
 * kernel and may not call it. */
#ifndef OS_KERNEL_IRQ_PRIORITY
#define OS_KERNEL_IRQ_PRIORITY 0x40
#endif
#define STR_(x) #x
#define STR(x) STR_(x)
#define FRAME_BYTES 100 /* 9 core and 16 FPU registers, the most PendSV pushes */

static uint32_t tick0;

uint32_t port_lock(void)
{
    uint32_t old;
    __asm volatile("mrs %0, basepri\n msr basepri_max, %1\n isb"
                   : "=&r"(old) : "r"(OS_KERNEL_IRQ_PRIORITY) : "memory");
    return old;
}
void port_unlock(uint32_t old)
{
    __asm volatile("msr basepri, %0\n isb" : : "r"(old) : "memory");
}
void port_pend_switch(void)
{
    ICSR = 1u << 28;
    __asm volatile("dsb" : : : "memory");
}
bool port_in_isr(void)
{
    uint32_t n;
    __asm volatile("mrs %0, ipsr" : "=r"(n));
    return n != 0u;
}
uint32_t port_cycles(void) { return board_cycles(); }
uint32_t port_tick_cycles(uint32_t tick) { return tick0 + tick * (BOARD_HZ / BOARD_TICK_HZ); }
#ifdef PORT_IDLE_SPINS /* for measurements in the emulator, see the Makefile */
void port_idle(void) { __asm volatile("nop"); }
#else
void port_idle(void) { __asm volatile("wfi"); }
#endif

void *port_stack_init(uint32_t *top, void (*fn)(void *), void *arg, void (*exit)(void))
{
    uint32_t *s = top - 17;
    for (int i = 0; i < 17; i++) s[i] = 0;
    s[8] = 0xFFFFFFFDu; /* r4-r11, then: return to thread mode on PSP, no FPU frame */
    s[9] = (uint32_t)arg; /* r0 of the hardware frame */
    s[14] = (uint32_t)exit;
    s[15] = (uint32_t)fn & ~1u;
    s[16] = 1u << 24; /* Thumb state */
    return s;
}

/* MPU region 7 covers the OS_GUARD_BYTES below the running task's stack: no access. */
void port_guard(uint32_t *limit)
{
    MPU_RBAR = ((uint32_t)limit - OS_GUARD_BYTES) | (1u << 4) | 7u;
    __asm volatile("dsb\n isb");
}

__attribute__((naked)) void SVC_Handler(void)
{
    __asm volatile(
        "ldr r3, =os_current \n ldr r2, [r3] \n ldr r0, [r2] \n"
        "ldmia r0!, {r4-r11, lr} \n msr psp, r0 \n"
        "mov r0, #0 \n msr basepri, r0 \n isb \n bx lr \n .ltorg");
}

void port_start(void)
{
#if defined(__ARM_FP)
    CPACR |= 0xFu << 20;
    __asm volatile("dsb\n isb");
#endif
    SHPR2 = (uint32_t)OS_KERNEL_IRQ_PRIORITY << 24; /* SVC */
    SHPR3 = 0xFFFF0000u;                            /* SysTick and PendSV: least urgent */
    SHCSR |= 1u << 16;                              /* separate MemManage fault */
    MPU_RNR = 7;
    /* never execute, no access, OS_GUARD_BYTES long, on */
    MPU_RASR = (1u << 28) | ((OS_GUARD_BYTES == 128u ? 6u : 4u) << 1) | 1u;
    MPU_CTRL = 5;                           /* on, everything else as without MPU */
    __asm volatile("dsb\n isb");
    SYST_RVR = BOARD_HZ / BOARD_TICK_HZ - 1u;
    SYST_CVR = 0;
    tick0 = port_cycles();
    SYST_CSR = 7;
    /* Interrupt handlers get the whole boot stack. */
    __asm volatile("ldr r0, =_estack\n msr msp, r0\n cpsie i\n svc 0\n" : : : "r0");
    __builtin_unreachable();
}

/* Interrupts masked for more than a tick lose ticks: kernel time then runs late as
 * a whole. Shift the reference with it, so that response times stay correct. */
void SysTick_Handler(void)
{
    const uint32_t period = BOARD_HZ / BOARD_TICK_HZ;
    const uint32_t late = port_cycles() - port_tick_cycles(os_now() + 1u);
    if (late >= period && late < 0x80000000u) tick0 += late - late % period;
    os_tick();
}

/* A task that is about to be saved but has no room for its registers is stopped. */
__attribute__((used)) static void out_of_stack(void)
{
    os_task *t = os_current;
    os_kill_current();
    os_task_died_hook(t);
}

__attribute__((naked)) void PendSV_Handler(void)
{
    __asm volatile(
        "mov r0, #" STR(OS_KERNEL_IRQ_PRIORITY) " \n msr basepri, r0 \n isb \n"
        "mrs r0, psp \n ldr r3, =os_current \n ldr r2, [r3] \n"
        "cbz r2, 1f \n" /* the last task is dead: nothing to save */
        "ldr r1, [r2, #4] \n sub r12, r0, #" STR(FRAME_BYTES) " \n cmp r12, r1 \n blo 2f \n"
#if defined(__ARM_FP)
        "tst lr, #0x10 \n it eq \n vstmdbeq r0!, {s16-s31} \n"
#endif
        "stmdb r0!, {r4-r11, lr} \n str r0, [r2] \n"
        "1: bl os_switch \n"
        "ldr r3, =os_current \n ldr r2, [r3] \n ldr r0, [r2] \n"
        "ldmia r0!, {r4-r11, lr} \n"
#if defined(__ARM_FP)
        "tst lr, #0x10 \n it eq \n vldmiaeq r0!, {s16-s31} \n"
#endif
        "msr psp, r0 \n mov r0, #0 \n msr basepri, r0 \n isb \n bx lr \n"
        "2: bl out_of_stack \n b 1b \n .ltorg");
}

/* ---- stack overflow caught by the MPU ---- */
static uint32_t grave[8]; /* a frame to return through after the task is gone */
static void grave_loop(void) { for (;;) {} }

__attribute__((used)) static uint32_t *mem_fault(uint32_t *psp, uint32_t lr, uint32_t masked)
{
    const uint32_t why = CFSR & 0xFFu, limit = os_current ? (uint32_t)os_current->stack_limit : 0;
    /* DACCVIOL with a valid address in the guard, or MSTKERR/MLSPERR: a push failed */
    const bool guard = ((why & 0x82u) == 0x82u && MMFAR - (limit - OS_GUARD_BYTES) < OS_GUARD_BYTES) || (why & 0x30u);
    if (!(lr & 4u) || !os_current || !guard) os_panic("memory fault");
    /* Inside a kernel call the lists may be half-changed, so nothing can be saved. */
    if (masked) os_panic("stack overflow inside the kernel");
    CFSR = 0xFFu;
#if defined(__ARM_FP)
    FPCCR &= ~1u; /* drop the dead task's postponed FPU state */
#endif
    (void)psp;
    os_task *t = os_current;
    const uint32_t k = port_lock();
    os_kill_current();
    os_task_died_hook(t);
    port_unlock(k);
    grave[6] = (uint32_t)grave_loop & ~1u;
    grave[7] = 1u << 24;
    return grave;
}
__attribute__((naked)) void MemManage_Handler(void)
{
    __asm volatile(
        "mrs r0, psp \n mov r1, lr \n mrs r2, basepri \n bl mem_fault \n"
        "msr psp, r0 \n isb \n mvn lr, #2 \n bx lr"); /* lr = 0xFFFFFFFD */
}
