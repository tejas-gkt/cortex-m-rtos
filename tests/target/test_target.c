/* Runs on the processor itself: what a PC test cannot show. */
#include <string.h>

#include "../check.h"
#include "board.h"
#include "os.h"

#define TASK(t, fn, arg, prio, stack) os_task_create(&(t), #t, fn, arg, prio, stack, sizeof stack)

static os_task *volatile died;
void os_task_died_hook(os_task *t) { died = t; }
void os_panic(const char *why)
{
    printf("PANIC: %s\n", why);
    board_exit(1);
}

/* ---- registers survive preemption ---- */
static volatile uint32_t bad_regs, rounds[2];
/* Fill r4-r11 (and s0-s31) from a seed, spin, and compare. */
static uint32_t __attribute__((naked, noinline)) reg_check(uint32_t seed __attribute__((unused)),
                                                            uint32_t spins __attribute__((unused)))
{
    __asm volatile(
        "push {r4-r11, lr} \n"
        "add r4, r0, #4 \n add r5, r0, #5 \n add r6, r0, #6 \n add r7, r0, #7 \n"
        "add r8, r0, #8 \n add r9, r0, #9 \n add r10, r0, #10 \n add r11, r0, #11 \n"
#if defined(__ARM_FP)
        "vpush {s16-s31} \n"
        "vmov s0, r4 \n vmov s7, r5 \n vmov s15, r6 \n vmov s16, r7 \n"
        "vmov s20, r8 \n vmov s25, r9 \n vmov s30, r10 \n vmov s31, r11 \n"
#endif
        "1: subs r1, #1 \n bne 1b \n"
        "mov r3, #0 \n"
        "sub r2, r4, r0 \n eor r2, #4 \n orr r3, r2 \n"
        "sub r2, r5, r0 \n eor r2, #5 \n orr r3, r2 \n"
        "sub r2, r6, r0 \n eor r2, #6 \n orr r3, r2 \n"
        "sub r2, r7, r0 \n eor r2, #7 \n orr r3, r2 \n"
        "sub r2, r8, r0 \n eor r2, #8 \n orr r3, r2 \n"
        "sub r2, r9, r0 \n eor r2, #9 \n orr r3, r2 \n"
        "sub r2, r10, r0 \n eor r2, #10 \n orr r3, r2 \n"
        "sub r2, r11, r0 \n eor r2, #11 \n orr r3, r2 \n"
#if defined(__ARM_FP)
        "vmov r2, s0 \n eor r2, r4 \n orr r3, r2 \n vmov r2, s7 \n eor r2, r5 \n orr r3, r2 \n"
        "vmov r2, s15 \n eor r2, r6 \n orr r3, r2 \n vmov r2, s16 \n eor r2, r7 \n orr r3, r2 \n"
        "vmov r2, s20 \n eor r2, r8 \n orr r3, r2 \n vmov r2, s25 \n eor r2, r9 \n orr r3, r2 \n"
        "vmov r2, s30 \n eor r2, r10 \n orr r3, r2 \n vmov r2, s31 \n eor r2, r11 \n orr r3, r2 \n"
        "vpop {s16-s31} \n"
#endif
        "mov r0, r3 \n pop {r4-r11, pc}");
}
static void regs_task(void *arg)
{
    const uint32_t me = (uint32_t)arg;
    for (uint32_t i = 0; i < 300; i++) {
        bad_regs |= reg_check(me * 0x01010101u + i * 64u, 3000u + 97u * me);
        rounds[me]++;
    }
    os_task_exit();
}
static void test_registers(void)
{
    static os_task a, b;
    OS_STACK(sa, 1024);
    OS_STACK(sb, 1024);
    TASK(a, regs_task, (void *)0, 2, sa); /* equal priority: they swap at every tick */
    TASK(b, regs_task, (void *)1, 2, sb);
    while (a.state != OS_DEAD || b.state != OS_DEAD) os_delay(1);
    CHECK(bad_regs == 0);
    CHECK(rounds[0] == 300 && rounds[1] == 300);
    CHECK(a.cycles > 0 && b.cycles > 0);
}

/* ---- interrupt to task ---- */
static os_sem irq_sem;
static volatile uint32_t irq_at, latency;
static volatile int irqs_seen;
void Test_IRQHandler(void)
{
    irq_at = board_cycles();
    os_sem_give(&irq_sem);
}
static void irq_task(void *arg)
{
    (void)arg;
    for (;;) {
        os_sem_take(&irq_sem, OS_FOREVER);
        const uint32_t d = board_cycles() - irq_at;
        if (d > latency) latency = d;
        irqs_seen++;
    }
}
#define NVIC_ISER(n) (*(volatile uint32_t *)(0xE000E100u + 4u * ((n) / 32u)))
#define NVIC_ISPR(n) (*(volatile uint32_t *)(0xE000E200u + 4u * ((n) / 32u)))
#define NVIC_IPR(n) (*(volatile uint8_t *)(0xE000E400u + (n)))
static void test_interrupt(void)
{
    static os_task irq;
    OS_STACK(si, 512);
    os_sem_init(&irq_sem, 0, 1);
    TASK(irq, irq_task, NULL, 20, si);
    NVIC_IPR(BOARD_TEST_IRQ) = 0x80;
    NVIC_ISER(BOARD_TEST_IRQ) = 1u << (BOARD_TEST_IRQ % 32u);
    for (int i = 1; i <= 100; i++) {
        NVIC_ISPR(BOARD_TEST_IRQ) = 1u << (BOARD_TEST_IRQ % 32u);
        __asm volatile("dsb\n isb");
        if (irqs_seen != i) break; /* the urgent task must have run already */
    }
    CHECK(irqs_seen == 100);
    printf("  interrupt to task: %lu cycles at worst\n", (unsigned long)latency);
}

/* ---- switch time ---- */
static os_sem ping, pong;
static void pong_task(void *arg)
{
    (void)arg;
    for (;;) {
        os_sem_take(&ping, OS_FOREVER);
        os_sem_give(&pong);
    }
}
static void test_switch_time(void)
{
    static os_task p;
    OS_STACK(sp, 512);
    os_sem_init(&ping, 0, 1);
    os_sem_init(&pong, 0, 1);
    TASK(p, pong_task, NULL, 9, sp);
    const uint32_t t0 = board_cycles();
    for (int i = 0; i < 1000; i++) {
        os_sem_give(&ping);
        os_sem_take(&pong, OS_FOREVER);
    }
    printf("  give + take + switch: %lu cycles\n", (unsigned long)((board_cycles() - t0) / 2000u));
    CHECK(pong.count == 0);
}

/* ---- overflow: the task is stopped, its mutex is passed on, the rest goes on ---- */
static os_mutex shared;
static int __attribute__((noinline)) recurse(int n)
{
    volatile char pad[24];
    pad[0] = (char)n;
    return n == 0 ? 0 : recurse(n - 1) + pad[0];
}
static void greedy_task(void *arg)
{
#if defined(__ARM_FP)
    volatile float f = 1.0f; /* leave FPU state behind */
    f = f * 1.5f;
#endif
    os_mutex_lock(&shared, OS_FOREVER);
    recurse((int)arg);
    CHECK(!"survived an overflow");
}
static void test_overflow(void)
{
    static os_task greedy;
    OS_STACK(sg, 512);
    for (int i = 0; i < 20; i++) {
        os_mutex_init(&shared);
        died = NULL;
        sg[sizeof sg / 4 - 1] = 0;
        TASK(greedy, greedy_task, (void *)1000, 10, sg); /* runs at once, dies at once */
        CHECK(died == &greedy);
        CHECK(greedy.state == OS_DEAD);
        CHECK(os_mutex_lock(&shared, 5) == OS_OWNER_DIED);
        CHECK(os_mutex_unlock(&shared) == OS_OK);
        CHECK(os_mutex_lock(&shared, 5) == OS_OK);
        os_mutex_unlock(&shared);
        os_delay(1);
    }
}
/* Too little room for the switch itself: no memory fault, PendSV must notice. */
static void tight_task(void *arg)
{
    register uint32_t sp __asm("r4");
    __asm volatile("mov %0, sp" : "=r"(sp));
    /* Leave 48 bytes above the guard: the 32-byte frame fits, 36 more do not. */
    const uint32_t target = ((uint32_t)os_current->stack_limit + 48u) & ~7u;
    (void)arg;
    if (sp > target)
        __asm volatile("mov sp, %0 \n 1: b 1b" : : "r"(target));
}
static void test_no_room_to_switch(void)
{
    static os_task tight;
    OS_STACK(st, 512);
    died = NULL;
    TASK(tight, tight_task, NULL, 2, st);
    os_delay(3);
    CHECK(died == &tight);
}

/* ---- time ---- */
static volatile bool time_done;
static void awake(void *arg)
{
    (void)arg;
    while (!time_done) {}
}
static void test_time(void)
{
    /* While the processor sleeps, the emulator's clock follows the PC. Keep it awake. */
    static os_task busy;
    OS_STACK(st, 512);
    TASK(busy, awake, NULL, 1, st);
    const uint32_t t0 = os_now(), c0 = board_cycles();
    os_delay(50);
    const uint32_t c = board_cycles() - c0;
    CHECK(os_now() - t0 == 50);
    time_done = true;
    while (busy.state != OS_DEAD) os_delay(1);
    CHECK(c > 48u * (BOARD_HZ / BOARD_TICK_HZ) && c < 51u * (BOARD_HZ / BOARD_TICK_HZ));
}

#define RUN(f) do { const int before = g_fails; f(); \
    printf("%s %s\n", g_fails == before ? "ok  " : "FAIL", #f); } while (0)
static void main_task(void *arg)
{
    (void)arg;
    RUN(test_time);
    RUN(test_registers);
    RUN(test_interrupt);
    RUN(test_switch_time);
    RUN(test_overflow);
    RUN(test_no_room_to_switch);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    printf(g_fails ? "FAILED\n" : "PASSED\n");
    board_exit(g_fails != 0);
}
int main(void)
{
    static os_task t;
    OS_STACK(idle, 512);
    OS_STACK(sm, 4096);
    os_init(idle, sizeof idle);
    TASK(t, main_task, NULL, 8, sm);
    os_start();
}
