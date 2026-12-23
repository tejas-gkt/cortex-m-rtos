/* Five periodic tasks that share two mutexes. Measures what each job costs when
 * run alone, then the worst response time under full load, and prints both for
 * tools/rta.py, which calculates the bound. */
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "os.h"
#include "port.h"

#define N 5
#define ROUNDS 12
#define ROUND_MS 400u
typedef struct { const char *name; uint8_t prio; uint32_t period; uint32_t us[2], cs_us[2]; } spec;
/* Each job: work us[0], hold mutex 0 for cs_us[0], work us[1], hold mutex 1 for cs_us[1]. */
static const spec specs[N] = {
    {"control",  9, 5,   {500, 300},   {200, 0}},
    {"comms",    8, 10,  {700, 900},   {400, 0}},
    {"fusion",   7, 20,  {1800, 1000}, {0, 1000}},
    {"logging",  6, 50,  {2500, 2000}, {700, 900}},
    {"display",  5, 100, {6000, 4000}, {0, 1800}},
};
static os_mutex mx[2];
static os_task task[N];
static os_periodic per[N];
static uint32_t cost[N], hold[N][2], worst[N], jobs[N], misses[N];
static os_sem ping, pong;
static volatile bool stop;

void os_task_died_hook(os_task *t) { printf("overflow in %s\n", t->name); board_exit(1); }
void os_panic(const char *why) { printf("PANIC: %s\n", why); board_exit(1); }

static void work(uint32_t us)
{
    uint32_t loops = us * (BOARD_HZ / 1000000u) * 10u / 16u;
    if (loops) __asm volatile("1: subs %0, #1 \n bne 1b" : "+r"(loops));
}
static void hold_for(int m, uint32_t us)
{
    if (!us) return;
    os_mutex_lock(&mx[m], OS_FOREVER);
    work(us);
    os_mutex_unlock(&mx[m]);
}
static void job(const spec *s)
{
    for (int i = 0; i < 2; i++) {
        work(s->us[i]);
        hold_for(i, s->cs_us[i]);
    }
}
static uint32_t start_at[N];
static void periodic(void *arg)
{
    const int i = (int)arg;
    os_periodic_init(&per[i], specs[i].period, specs[i].period);
    per[i].release = start_at[i];
    os_delay(start_at[i] - os_now());
    while (!stop) {
        job(&specs[i]);
        os_periodic_wait(&per[i]);
    }
    os_task_exit();
}
static void echo(void *arg)
{
    (void)arg;
    for (;;) {
        os_sem_take(&ping, OS_FOREVER);
        os_sem_give(&pong);
    }
}
static uint32_t alone(void (*fn)(const spec *, int), const spec *s, int m)
{
    const uint32_t k = port_lock(), t0 = board_cycles();
    fn(s, m);
    const uint32_t c = board_cycles() - t0;
    port_unlock(k);
    return c;
}
static void whole(const spec *s, int m) { (void)m; job(s); }
static void section(const spec *s, int m) { hold_for(m, s->cs_us[m]); }
static void spin(const spec *s, int m) { (void)s; (void)m; work(200000); }

static void main_task(void *arg)
{
    static os_task te;
    OS_STACK(se, 512);
    static uint32_t st[N][256] __attribute__((aligned(OS_GUARD_BYTES)));
    (void)arg;
    for (int i = 0; i < 2; i++) os_mutex_init(&mx[i]);
    os_sem_init(&ping, 0, 1);
    os_sem_init(&pong, 0, 1);

    for (int i = 0; i < N; i++) {
        cost[i] = alone(whole, &specs[i], 0);
        for (int m = 0; m < 2; m++) hold[i][m] = specs[i].cs_us[m] ? alone(section, &specs[i], m) : 0;
    }
    /* A tick: how much longer 200 ms of work takes with the tick running. */
    const uint32_t quiet = alone(spin, NULL, 0), t0 = board_cycles();
    work(200000);
    const uint32_t tick = (board_cycles() - t0 - quiet) / 200u + 1u;
    /* A switch, with the kernel call that causes it. */
    os_task_create(&te, "echo", echo, NULL, 20, se, sizeof se);
    const uint32_t t1 = board_cycles();
    for (int i = 0; i < 500; i++) {
        os_sem_give(&ping);
        os_sem_take(&pong, OS_FOREVER);
    }
    const uint32_t sw = (board_cycles() - t1) / 1000u + 1u;

    /* Round 0 releases all tasks together, the others at varying distances. */
    uint32_t r = 12345;
    for (int round = 0; round < ROUNDS; round++) {
        stop = false;
        for (int i = 0; i < N; i++) {
            r = r * 1103515245u + 12345u;
            start_at[i] = os_now() + 2u + (round ? (r >> 16) % specs[i].period : 0);
            os_task_create(&task[i], specs[i].name, periodic, (void *)i, specs[i].prio, st[i], sizeof st[i]);
        }
        os_delay(ROUND_MS);
        stop = true;
        for (int i = 0; i < N; i++)
            while (task[i].state != OS_DEAD) os_delay(1);
        for (int i = 0; i < N; i++) {
            if (per[i].worst_response > worst[i]) worst[i] = per[i].worst_response;
            jobs[i] += per[i].jobs;
            misses[i] += per[i].misses;
        }
    }
    printf("{\"clock\": %lu, \"tick\": %lu, \"switch\": %lu}\n", (unsigned long)BOARD_HZ,
           (unsigned long)tick, (unsigned long)sw);
    for (int i = 0; i < N; i++)
        printf("{\"name\": \"%s\", \"priority\": %u, \"period_ms\": %lu, \"cost\": %lu, "
               "\"sections\": {\"m0\": %lu, \"m1\": %lu}, \"worst\": %lu, \"jobs\": %lu, \"misses\": %lu}\n",
               specs[i].name, specs[i].prio, (unsigned long)specs[i].period, (unsigned long)cost[i],
               (unsigned long)hold[i][0], (unsigned long)hold[i][1], (unsigned long)worst[i],
               (unsigned long)jobs[i], (unsigned long)misses[i]);
    board_exit(0);
}
int main(void)
{
    static os_task t;
    OS_STACK(idle, 512);
    OS_STACK(sm, 4096);
    os_init(idle, sizeof idle);
    os_task_create(&t, "main", main_task, NULL, 15, sm, sizeof sm);
    os_start();
}
