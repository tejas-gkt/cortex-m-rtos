/* Runs the real kernel on a PC. Interrupts strike at random before kernel calls,
 * and after every one of them the kernel's own data is checked against the rules
 * it must obey. Usage: test_kernel <seed> */
#include "../../kernel/kernel.c" /* to see its private data */

#include <stdlib.h>

#include "../check.h"
#include "host.h"

#define N 8
static os_task task[N + 1];
OS_STACK(dummy, 512);
void os_task_died_hook(os_task *t) { (void)t; }
void os_panic(const char *why)
{
    printf("PANIC: %s\n", why);
    exit(1);
}

static uint32_t rng;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng % n;
}
static void spawn(int i, uint8_t prio, void (*fn)(void *))
{
    os_task_create(&task[i], "t", fn, (void *)(intptr_t)i, prio, dummy, sizeof dummy);
}

/* ---- scenarios with one right answer ---- */
static os_mutex ma, mb;
static int step;

static void chain_low(void *a)
{
    (void)a;
    os_mutex_lock(&ma, OS_FOREVER);
    os_delay(5); /* the others line up: 3 waits for mb, 2 holds it and waits for ma */
    CHECK(task[1].prio == 9);
    CHECK(task[2].prio == 9);
    CHECK(task[1].base == 1);
    os_mutex_unlock(&ma);
    CHECK(task[1].prio == 1);
    CHECK(step == 3); /* both ran before this line */
    host_stop();
}
static void chain_mid(void *a)
{
    (void)a;
    os_delay(1);
    os_mutex_lock(&mb, OS_FOREVER);
    CHECK(os_mutex_lock(&ma, OS_FOREVER) == OS_OK);
    step++;
    os_mutex_unlock(&ma);
    CHECK(task[2].prio == 9); /* still holds mb */
    os_mutex_unlock(&mb);
    CHECK(task[2].prio == 5);
    CHECK(step++ == 2);
}
static void chain_high(void *a)
{
    (void)a;
    os_delay(2);
    CHECK(os_mutex_lock(&mb, OS_FOREVER) == OS_OK);
    CHECK(step++ == 1);
    os_mutex_unlock(&mb);
}

static void giveup_low(void *a)
{
    (void)a;
    os_mutex_lock(&ma, OS_FOREVER);
    for (int i = 0; i < 10; i++) {
        host_interrupt(os_tick);
        CHECK(task[1].prio == 7);
    }
    host_interrupt(os_tick); /* tick 11: the waiter gives up */
    CHECK(task[1].prio == 1);
    CHECK(step == 1);
    os_mutex_unlock(&ma);
    host_stop();
}
static void giveup_high(void *a)
{
    (void)a;
    os_delay(1);
    CHECK(os_mutex_lock(&ma, 10) == OS_TIMEOUT);
    CHECK(os_now() == 11);
    step = 1;
}

static void circle_a(void *a)
{
    (void)a;
    os_mutex_lock(&ma, OS_FOREVER);
    CHECK(os_mutex_lock(&ma, OS_FOREVER) == OS_DEADLOCK); /* not recursive */
    CHECK(os_mutex_unlock(&mb) == OS_ERROR);
    os_delay(2);
    CHECK(os_mutex_lock(&mb, OS_FOREVER) == OS_DEADLOCK);
    os_mutex_unlock(&ma);
    CHECK(os_mutex_lock(&mb, OS_FOREVER) == OS_OK);
    host_stop();
}
static void circle_b(void *a)
{
    (void)a;
    os_delay(1);
    os_mutex_lock(&mb, OS_FOREVER);
    CHECK(os_mutex_lock(&ma, OS_FOREVER) == OS_OK);
    os_mutex_unlock(&ma);
    os_mutex_unlock(&mb);
}

static void dying(void *a)
{
    (void)a;
    os_mutex_lock(&ma, OS_FOREVER);
    os_delay(2); /* returns from the function while holding the mutex */
}
static void heir(void *a)
{
    (void)a;
    os_delay(1);
    CHECK(os_mutex_lock(&ma, OS_FOREVER) == OS_OWNER_DIED);
    CHECK(task[1].state == OS_DEAD);
    os_mutex_unlock(&ma);
    CHECK(os_mutex_lock(&ma, 0) == OS_OK); /* told only once */
    host_stop();
}

/* Equals are served in order of arrival, by the processor and by a semaphore. */
static os_sem turn;
static char order[8];
static void note(int i) { order[step++] = (char)('0' + i); }
static void equal(void *a)
{
    os_sem_take(&turn, OS_FOREVER);
    note((int)(intptr_t)a);
}
static void order_main(void *a)
{
    (void)a;
    os_delay(1);
    for (int i = 0; i < 3; i++) os_sem_give(&turn);
    CHECK(strcmp(order, "123") == 0);
    host_stop();
}
/* A task that loses a borrowed priority goes on before its equals. */
static void lender(void *a)
{
    (void)a;
    os_delay(1);
    os_mutex_lock(&ma, OS_FOREVER);
    os_mutex_unlock(&ma);
}
static void borrower(void *a)
{
    (void)a;
    os_mutex_lock(&ma, OS_FOREVER);
    host_interrupt(os_tick); /* the lender wakes, waits for ma and lends priority 9 */
    CHECK(task[1].prio == 9);
    os_mutex_unlock(&ma);
    CHECK(step == 0); /* the equal has not run yet */
    step = 1;
    os_task_exit();
}
static void bystander(void *a)
{
    (void)a;
    CHECK(step == 1);
    host_stop();
}
static os_queue fifo;
static uint32_t fifo_buf[3];
static void fifo_sender(void *a)
{
    (void)a;
    for (uint32_t i = 1; i <= 50; i++) CHECK(os_queue_send(&fifo, &i, OS_FOREVER) == OS_OK);
}
static void fifo_receiver(void *a)
{
    (void)a;
    for (uint32_t i = 1, got = 0; i <= 50; i++) {
        CHECK(os_queue_recv(&fifo, &got, OS_FOREVER) == OS_OK && got == i);
        if (i % 7 == 0) os_delay(1);
    }
    host_stop();
}
static void start(void)
{
    os_init(dummy, sizeof dummy);
    os_mutex_init(&ma);
    os_mutex_init(&mb);
    step = 0;
}
static void scenarios(void)
{
    start();
    spawn(1, 1, chain_low); spawn(2, 5, chain_mid); spawn(3, 9, chain_high);
    os_start();
    start();
    spawn(1, 1, giveup_low); spawn(2, 7, giveup_high);
    os_start();
    start();
    spawn(1, 3, circle_a); spawn(2, 5, circle_b);
    os_start();
    start();
    spawn(1, 3, dying); spawn(2, 5, heir);
    os_start();
    start();
    os_sem_init(&turn, 0, 3);
    spawn(1, 5, equal); spawn(2, 5, equal); spawn(3, 5, equal); spawn(4, 3, order_main);
    os_start();
    start();
    spawn(3, 9, lender); spawn(1, 3, borrower); spawn(2, 3, bystander);
    os_start();
    for (int flip = 0; flip < 2; flip++) { /* the queue runs empty, then runs full */
        start();
        os_queue_init(&fifo, fifo_buf, 4, 3);
        spawn(1, flip ? 3 : 5, fifo_sender); spawn(2, flip ? 5 : 3, fifo_receiver);
        os_start();
    }
}

/* ---- random load ---- */
#define MUTEXES 4
#define CAP 3
static os_mutex mx[MUTEXES];
static int inside[MUTEXES];
static os_sem sem;
static os_queue que;
static uint32_t que_buf[CAP * 2];
static uint32_t sent[N + 1], total_sent, total_seen, gives, takes;
static uint32_t calls, switches, boosts, timeouts_seen, deadlocks, budget;

static int count_list(const os_node *q, const os_node *owner_q)
{
    int n = 0;
    uint8_t last = 255;
    for (const os_node *p = q->next; p != q; p = p->next, n++) {
        const os_task *t = FROM_LINK(p);
        CHECK(p->next->prev == p);
        CHECK(t->prio <= last);
        last = t->prio;
        if (owner_q) CHECK(t->state == OS_BLOCKED && t->waitq == owner_q);
        else CHECK(t->state == OS_READY && !t->waitq && !t->blocked_on);
    }
    return n;
}
static void invariants(void)
{
    int found = 0, blocked_plain = 0, timed = 0, n_timed = 0;
    for (int p = 0; p < OS_PRIORITIES; p++) {
        const int n = count_list(&ready[p], NULL);
        CHECK((n > 0) == ((ready_map >> p) & 1u));
        for (const os_node *q = ready[p].next; q != &ready[p]; q = q->next)
            CHECK(FROM_LINK(q)->prio == p);
        found += n;
    }
    CHECK(ready_top() == os_current); /* the most urgent ready task is running */
    for (int i = 0; i < MUTEXES; i++) {
        found += count_list(&mx[i].waiters, &mx[i].waiters);
        if (!mx[i].owner) CHECK(list_empty(&mx[i].waiters));
        for (const os_node *q = mx[i].waiters.next; q != &mx[i].waiters; q = q->next)
            CHECK(FROM_LINK(q)->blocked_on == &mx[i]);
        int holders = 0;
        for (int t = 1; t <= N; t++)
            for (const os_mutex *m = task[t].held; m; m = m->next_held)
                if (m == &mx[i]) {
                    holders++;
                    CHECK(m->owner == &task[t]);
                }
        CHECK(holders == (mx[i].owner != NULL));
    }
    found += count_list(&sem.waiters, &sem.waiters);
    if (sem.count) CHECK(list_empty(&sem.waiters));
    found += count_list(&que.senders, &que.senders) + count_list(&que.receivers, &que.receivers);
    if (que.used) CHECK(list_empty(&que.receivers));
    if (que.used < CAP) CHECK(list_empty(&que.senders));
    for (int t = 1; t <= N; t++) {
        uint8_t p = task[t].base;
        for (const os_mutex *m = task[t].held; m; m = m->next_held)
            for (const os_node *q = m->waiters.next; q != &m->waiters; q = q->next)
                if (FROM_LINK(q)->prio > p) p = FROM_LINK(q)->prio;
        CHECK(task[t].prio == p);
        boosts += p > task[t].base;
        blocked_plain += task[t].state == OS_BLOCKED && !task[t].waitq;
        timed += task[t].timed;
        if (task[t].timed) CHECK((int32_t)(task[t].wake - now) > 0);
    }
    for (const os_node *q = timeouts.next; q != &timeouts; q = q->next, n_timed++)
        if (q->next != &timeouts)
            CHECK((int32_t)(FROM_TLINK(q->next)->wake - FROM_TLINK(q)->wake) >= 0);
    CHECK(timed == n_timed);
    CHECK(found + blocked_plain == N + 1); /* every task is in exactly one place */
}
static void isr(void)
{
    const uint32_t r = rnd(12);
    uint32_t msg[2] = {0, 0};
    if (r < 7) os_tick();
    else if (r < 8) total_sent += os_queue_send(&que, msg, 0) == OS_OK;
    else if (r < 9) total_seen += os_queue_recv(&que, msg, 0) == OS_OK;
    else if (r < 10) gives += os_sem_give(&sem) == OS_OK;
    else os_signal(&task[1 + rnd(N)], 1u << rnd(4));
}
static void strike(void)
{
    static const os_task *last;
    calls++;
    switches += last != os_current;
    last = os_current;
    invariants();
    if (g_fails) exit(1);
    if (rnd(3) == 0) {
        host_interrupt(isr);
        invariants();
    }
}
static uint32_t patience(void) { return rnd(5) == 0 ? OS_FOREVER : rnd(12); }
static void check_timeout(uint32_t t0, uint32_t limit, bool timed_out)
{
    if (!timed_out) return;
    timeouts_seen++;
    CHECK(limit != OS_FOREVER && os_now() - t0 >= limit);
}
static void load(void *arg)
{
    const int me = (int)(intptr_t)arg;
    for (;;) {
        if (calls > budget) host_stop();
        const uint32_t t0 = os_now(), limit = patience(), what = rnd(12);
        if (what < 6) { /* one to three mutexes, in any order: deadlocks do occur */
            int got[3], n = 0;
            const int want = 1 + (int)rnd(3);
            for (int i = 0; i < want; i++) {
                const int k = (int)rnd(MUTEXES);
                const uint32_t t1 = os_now();
                const os_err r = os_mutex_lock(&mx[k], limit);
                check_timeout(t1, limit, r == OS_TIMEOUT);
                deadlocks += r == OS_DEADLOCK;
                if (r != OS_OK) break;
                CHECK(inside[k]++ == 0); /* alone in here */
                got[n++] = k;
                if (rnd(3) == 0) os_delay(rnd(4));
            }
            while (n > 0) { /* release in random order */
                const int i = (int)rnd((uint32_t)n);
                CHECK(--inside[got[i]] == 0);
                CHECK(os_mutex_unlock(&mx[got[i]]) == OS_OK);
                got[i] = got[--n];
            }
        } else if (what < 7) {
            const os_err r = os_sem_take(&sem, limit);
            takes += r == OS_OK;
            check_timeout(t0, limit, r == OS_TIMEOUT);
        } else if (what < 8) {
            gives += os_sem_give(&sem) == OS_OK;
        } else if (what < 9) {
            const uint32_t msg[2] = {(uint32_t)me, sent[me] + 1};
            const os_err r = os_queue_send(&que, msg, limit);
            if (r == OS_OK) { sent[me]++; total_sent++; }
            check_timeout(t0, limit, r == OS_TIMEOUT);
        } else if (what < 10) {
            uint32_t msg[2] = {0, 0};
            const os_err r = os_queue_recv(&que, msg, limit);
            check_timeout(t0, limit, r == OS_TIMEOUT);
            if (r == OS_OK) {
                CHECK(msg[0] == 0 || (msg[0] <= N && msg[1] >= 1 && msg[1] <= sent[msg[0]] + 1));
                total_seen++;
            }
        } else if (what < 11) {
            const uint32_t mask = 1u << rnd(4);
            const uint32_t got = os_signal_wait(mask, limit);
            CHECK((got & ~mask) == 0);
            check_timeout(t0, limit, got == 0);
        } else {
            os_delay(rnd(6));
        }
    }
}
static void fuzz(uint32_t rounds)
{
    for (uint32_t r = 0; r < rounds; r++) {
        os_init(dummy, sizeof dummy);
        now = r % 2 ? 0xFFFFFF00u : 0; /* half the runs cross the wrap of the tick counter */
        for (int i = 0; i < MUTEXES; i++) os_mutex_init(&mx[i]);
        memset(inside, 0, sizeof inside);
        os_sem_init(&sem, 1, 3);
        os_queue_init(&que, que_buf, 8, CAP);
        memset(sent, 0, sizeof sent);
        gives = takes = total_sent = total_seen = 0;
        for (int i = 1; i <= N; i++) spawn(i, (uint8_t)(1 + rnd(6)), load);
        budget = calls + 20000;
        host_preempt = strike;
        host_idle = isr;
        os_start();
        host_preempt = NULL;
        host_idle = os_tick;
        /* Account for every unit and every message. What is still in the queue
         * counts, and so do handovers whose receiver has not run again yet. */
        CHECK(total_sent + N >= total_seen + que.used);
        CHECK(total_seen + que.used + N >= total_sent);
        CHECK(1 + gives + N >= takes + sem.count);
        CHECK(takes + sem.count + N >= 1 + gives);
    }
}
int main(int argc, char **argv)
{
    rng = (argc > 1 ? (uint32_t)atoi(argv[1]) : 1u) * 2654435761u;
    scenarios();
    fuzz(40);
    printf("%u kernel calls, %u switches, %u timeouts, %u deadlocks refused, %u boosted samples\n",
           calls, switches, timeouts_seen, deadlocks, boosts);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
