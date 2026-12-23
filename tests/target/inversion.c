/* Priority inversion on purpose. "low" holds a mutex that "high" needs while
 * "middle", which needs nothing, keeps the processor busy. Prints every scheduling
 * event so that tools/trace.py can draw it. */
#include "board.h"
#include "os.h"
#include <stdio.h>

static struct { uint32_t t; uint8_t ev, task, value; } ev[256];
static unsigned n_ev;
void trace_event(uint8_t event, uint8_t task, uint8_t value)
{
    if (n_ev < sizeof ev / sizeof *ev) {
        ev[n_ev].t = board_cycles();
        ev[n_ev].ev = event;
        ev[n_ev].task = task;
        ev[n_ev++].value = value;
    }
}
void os_task_died_hook(os_task *t) { (void)t; }
void os_panic(const char *why) { printf("PANIC: %s\n", why); board_exit(1); }

/* Use up processor time, not wall-clock time. */
static void work(uint32_t ms)
{
    uint32_t loops = ms * (BOARD_HZ / 1000u) * 10u / 16u; /* 2 instructions of 0.8 cycles */
    __asm volatile("1: subs %0, #1 \n bne 1b" : "+r"(loops));
}
static os_mutex m;
static os_sem done;
static uint32_t waited;
static void low(void *a)
{
    (void)a;
    os_mutex_lock(&m, OS_FOREVER);
    work(10);
    os_mutex_unlock(&m);
    work(3);
    os_sem_give(&done);
    os_task_exit();
}
static void middle(void *a)
{
    (void)a;
    os_delay(4);
    work(20);
    os_sem_give(&done);
    os_task_exit();
}
static void high(void *a)
{
    (void)a;
    os_delay(3);
    const uint32_t t0 = board_cycles();
    os_mutex_lock(&m, OS_FOREVER);
    waited = board_cycles() - t0;
    work(3);
    os_mutex_unlock(&m);
    os_sem_give(&done);
    os_task_exit();
}
static void main_task(void *a)
{
    static os_task tl, tm, th;
    OS_STACK(sl, 512);
    OS_STACK(sm, 512);
    OS_STACK(sh, 512);
    (void)a;
    os_mutex_init(&m);
    os_sem_init(&done, 0, 3);
    os_task_create(&th, "high", high, NULL, 7, sh, sizeof sh);
    os_task_create(&tm, "middle", middle, NULL, 5, sm, sizeof sm);
    os_task_create(&tl, "low", low, NULL, 3, sl, sizeof sl);
    for (int i = 0; i < 3; i++) os_sem_take(&done, OS_FOREVER);
    const unsigned n = n_ev;
    printf("clock %lu\nwait_us %lu\n", (unsigned long)BOARD_HZ, (unsigned long)(waited / (BOARD_HZ / 1000000u)));
    printf("task %u high\ntask %u middle\ntask %u low\n", th.id, tm.id, tl.id);
    for (unsigned i = 0; i < n; i++)
        printf("event %lu %u %u %u\n", (unsigned long)ev[i].t, ev[i].ev, ev[i].task, ev[i].value);
    board_exit(0);
}
int main(void)
{
    static os_task t;
    OS_STACK(idle, 512);
    OS_STACK(sm, 4096);
    os_init(idle, sizeof idle);
    os_task_create(&t, "main", main_task, NULL, 9, sm, sizeof sm);
    os_start();
}
