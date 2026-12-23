#include <string.h>

#include "port.h"

#ifdef OS_TRACE
#define TRACE(e, t, v) OS_TRACE((e), (t)->id, (uint8_t)(v))
#else
#define TRACE(e, t, v) ((void)0)
#endif
#define FROM_LINK(n) ((os_task *)(void *)((char *)(n) - offsetof(os_task, link)))
#define FROM_TLINK(n) ((os_task *)(void *)((char *)(n) - offsetof(os_task, tlink)))

os_task *volatile os_current;
static os_node ready[OS_PRIORITIES];
static uint32_t ready_map;
static os_node timeouts; /* sorted, soonest first */
static uint32_t now, switched_at;
static os_task idle_task;
static uint8_t next_id;

/* ---- lists: circular, the head is a node of its own ---- */
static void list_init(os_node *h) { h->next = h->prev = h; }
static bool list_empty(const os_node *h) { return h->next == h; }
static void insert_before(os_node *pos, os_node *n)
{
    n->next = pos;
    n->prev = pos->prev;
    pos->prev->next = n;
    pos->prev = n;
}
static void list_remove(os_node *n)
{
    n->prev->next = n->next;
    n->next->prev = n->prev;
}

/* ---- ready queues. The running task stays at the head of its queue ---- */
static void ready_add(os_task *t, bool front)
{
    os_node *q = &ready[t->prio];
    insert_before(front ? q->next : q, &t->link);
    ready_map |= 1u << t->prio;
}
static void ready_del(os_task *t)
{
    list_remove(&t->link);
    if (list_empty(&ready[t->prio])) ready_map &= ~(1u << t->prio);
}
static os_task *ready_top(void)
{
    return FROM_LINK(ready[31 - __builtin_clz(ready_map)].next);
}
static void resched(void)
{
    if (ready_top() != os_current) port_pend_switch();
}

/* ---- waiting ---- */
static void waitq_add(os_node *q, os_task *t)
{
    os_node *n = q->next;
    while (n != q && FROM_LINK(n)->prio >= t->prio) n = n->next;
    insert_before(n, &t->link);
}
static os_task *waitq_top(const os_node *q) { return list_empty(q) ? NULL : FROM_LINK(q->next); }

/* Take the running task off the processor. q may be NULL for a plain delay. */
static void block(os_node *q, uint32_t timeout)
{
    os_task *t = os_current;
    if (port_in_isr()) os_panic("blocking call in an interrupt");
    if (t == &idle_task) os_panic("idle task may not block");
    ready_del(t);
    t->state = OS_BLOCKED;
    t->result = OS_TIMEOUT;
    t->waitq = q;
    if (q) waitq_add(q, t);
    if (timeout != OS_FOREVER) {
        t->wake = now + (timeout > OS_MAX_TIMEOUT ? OS_MAX_TIMEOUT : timeout);
        os_node *n = timeouts.next;
        while (n != &timeouts && (int32_t)(FROM_TLINK(n)->wake - t->wake) <= 0) n = n->next;
        insert_before(n, &t->tlink);
        t->timed = true;
    }
    TRACE(OS_EV_BLOCK, t, 0);
    port_pend_switch();
}
static void unblock(os_task *t, os_err result)
{
    if (t->waitq) list_remove(&t->link);
    if (t->timed) list_remove(&t->tlink);
    t->waitq = NULL;
    t->timed = false;
    t->blocked_on = NULL;
    t->result = result;
    t->state = OS_READY;
    ready_add(t, false);
}

/* ---- priority inheritance ---- */
static void set_prio(os_task *t, uint8_t p)
{
    const bool lowered = p < t->prio;
    if (t->state == OS_READY) {
        ready_del(t);
        t->prio = p;
        /* A task that falls back must not lose its turn to its equals. */
        ready_add(t, lowered);
    } else {
        t->prio = p;
        if (t->waitq) {
            list_remove(&t->link);
            waitq_add(t->waitq, t);
        }
    }
    TRACE(OS_EV_PRIO, t, p);
}
/* A task runs at the highest of its own priority and those of all tasks waiting
 * for a mutex it holds. Follow the chain while something changes. It ends because
 * os_mutex_lock() refuses to close a circle. */
static void update_prio(os_task *t)
{
    while (OS_INHERITANCE && t) {
        uint8_t p = t->base;
        for (const os_mutex *m = t->held; m; m = m->next_held) {
            const os_task *w = waitq_top(&m->waiters);
            if (w && w->prio > p) p = w->prio;
        }
        if (p == t->prio) return;
        set_prio(t, p);
        t = t->blocked_on ? t->blocked_on->owner : NULL;
    }
}

/* ---- tasks ---- */
static void idle_loop(void *arg)
{
    (void)arg;
    for (;;) port_idle();
}
void os_init(uint32_t *idle_stack, size_t idle_bytes)
{
    for (int i = 0; i < OS_PRIORITIES; i++) list_init(&ready[i]);
    list_init(&timeouts);
    ready_map = now = switched_at = 0;
    next_id = 0;
    os_current = NULL;
    os_task_create(&idle_task, "idle", idle_loop, NULL, 0, idle_stack, idle_bytes);
}
void os_task_create(os_task *t, const char *name, void (*fn)(void *), void *arg, uint8_t prio,
                    uint32_t *stack, size_t bytes)
{
    if (prio >= OS_PRIORITIES || (prio == 0 && t != &idle_task)) os_panic("bad priority");
    if ((uintptr_t)stack % OS_GUARD_BYTES || bytes % 32u || bytes < OS_GUARD_BYTES + 128u) os_panic("bad stack");
    memset(t, 0, sizeof *t);
    t->name = name;
    t->base = t->prio = prio;
    t->stack_limit = stack + OS_GUARD_BYTES / sizeof *stack;
    t->sp = port_stack_init(stack + bytes / sizeof *stack, fn, arg, os_task_exit);
    const uint32_t k = port_lock();
    t->id = next_id++;
    ready_add(t, false);
    if (os_current) resched();
    port_unlock(k);
}
void os_start(void)
{
    os_current = ready_top();
    port_guard(os_current->stack_limit);
    TRACE(OS_EV_SWITCH, os_current, os_current->prio);
    port_start();
}
void os_switch(void)
{
    const uint32_t c = port_cycles();
    if (os_current) os_current->cycles += c - switched_at;
    switched_at = c;
    os_task *t = ready_top();
    if (t != os_current) TRACE(OS_EV_SWITCH, t, t->prio);
    os_current = t;
    port_guard(t->stack_limit);
}
uint32_t os_now(void) { return *(volatile uint32_t *)&now; }

void os_yield(void)
{
    const uint32_t k = port_lock();
    ready_del(os_current);
    ready_add(os_current, false);
    resched();
    port_unlock(k);
}
void os_delay(uint32_t ticks)
{
    if (ticks == 0) { os_yield(); return; }
    const uint32_t k = port_lock();
    block(NULL, ticks);
    port_unlock(k);
}

void os_tick(void)
{
    const uint32_t k = port_lock();
    now++;
    while (!list_empty(&timeouts)) {
        os_task *t = FROM_TLINK(timeouts.next);
        if ((int32_t)(t->wake - now) > 0) break;
        os_mutex *m = t->blocked_on;
        unblock(t, OS_TIMEOUT);
        if (m) update_prio(m->owner); /* it no longer holds up this waiter */
    }
    /* Tasks of equal priority take turns, one tick each. */
    os_task *t = os_current;
    if (t && t->state == OS_READY && ready[t->prio].next == &t->link) {
        ready_del(t);
        ready_add(t, false);
    }
    resched();
    port_unlock(k);
}

/* ---- periodic tasks ---- */
void os_periodic_init(os_periodic *p, uint32_t period, uint32_t deadline)
{
    memset(p, 0, sizeof *p);
    p->period = period;
    p->deadline = deadline;
    p->release = os_now();
}
bool os_periodic_wait(os_periodic *p)
{
    const uint32_t k = port_lock();
    const uint32_t response = port_cycles() - port_tick_cycles(p->release);
    const uint32_t limit = port_tick_cycles(p->release + p->deadline) - port_tick_cycles(p->release);
    const bool met = response <= limit;
    if (response > p->worst_response) p->worst_response = response;
    p->jobs++;
    p->misses += !met;
    p->release += p->period;
    const int32_t left = (int32_t)(p->release - now);
    if (left > 0) block(NULL, (uint32_t)left); /* otherwise late: start the next job at once */
    port_unlock(k);
    return met;
}

/* ---- mutex ---- */
void os_mutex_init(os_mutex *m)
{
    memset(m, 0, sizeof *m);
    list_init(&m->waiters);
}
static os_err own(os_mutex *m, os_task *t)
{
    const os_err r = m->abandoned ? OS_OWNER_DIED : OS_OK;
    m->abandoned = false;
    m->owner = t;
    m->next_held = t->held;
    t->held = m;
    TRACE(OS_EV_LOCK, t, 0);
    return r;
}
/* Pass the mutex straight to the most urgent waiter, or leave it free. */
static void hand_over(os_mutex *m)
{
    os_task *w = waitq_top(&m->waiters);
    m->owner = NULL;
    if (!w) return;
    unblock(w, OS_OK);
    w->result = own(m, w);
    /* w was first in the queue, so nobody left in it can raise its priority. */
}
os_err os_mutex_lock(os_mutex *m, uint32_t timeout)
{
    if (port_in_isr()) os_panic("mutex used in an interrupt");
    os_task *self = os_current;
    const uint32_t k = port_lock();
    os_err r = OS_OK;
    if (!m->owner) {
        r = own(m, self);
        port_unlock(k);
        return r;
    }
    for (const os_task *t = m->owner; t; t = t->blocked_on ? t->blocked_on->owner : NULL)
        if (t == self) r = OS_DEADLOCK;
    if (r == OS_OK && timeout == 0) r = OS_TIMEOUT;
    if (r != OS_OK) {
        port_unlock(k);
        return r;
    }
    block(&m->waiters, timeout);
    self->blocked_on = m;
    update_prio(m->owner);
    port_unlock(k); /* switches away; returns when the wait is over */
    return self->result;
}
os_err os_mutex_unlock(os_mutex *m)
{
    os_task *self = os_current;
    const uint32_t k = port_lock();
    if (port_in_isr() || m->owner != self) {
        port_unlock(k);
        return OS_ERROR;
    }
    os_mutex **p = &self->held;
    while (*p != m) p = &(*p)->next_held;
    *p = m->next_held;
    TRACE(OS_EV_UNLOCK, self, 0);
    hand_over(m);
    update_prio(self);
    resched();
    port_unlock(k);
    return OS_OK;
}

/* ---- end of a task ---- */
void os_kill_current(void)
{
    os_task *t = os_current;
    ready_del(t);
    t->state = OS_DEAD;
    while (t->held) {
        os_mutex *m = t->held;
        t->held = m->next_held;
        m->abandoned = true; /* the next owner is told that the data may be half-written */
        hand_over(m);
    }
    os_current = NULL;
    port_pend_switch();
}
void os_task_exit(void)
{
    const uint32_t k = port_lock();
    os_kill_current();
    port_unlock(k);
    os_panic("dead task resumed");
}

/* ---- semaphore ---- */
void os_sem_init(os_sem *s, uint32_t count, uint32_t max)
{
    list_init(&s->waiters);
    s->count = count;
    s->max = max;
}
os_err os_sem_take(os_sem *s, uint32_t timeout)
{
    os_task *self = os_current;
    const uint32_t k = port_lock();
    if (s->count > 0 || timeout == 0) {
        const os_err r = s->count > 0 ? OS_OK : OS_TIMEOUT;
        if (r == OS_OK) s->count--;
        port_unlock(k);
        return r;
    }
    block(&s->waiters, timeout);
    port_unlock(k);
    return self->result;
}
os_err os_sem_give(os_sem *s)
{
    os_err r = OS_OK;
    const uint32_t k = port_lock();
    os_task *w = waitq_top(&s->waiters);
    if (w) {
        unblock(w, OS_OK); /* the unit goes to w, the count stays 0 */
        resched();
    } else if (s->count < s->max) {
        s->count++;
    } else {
        r = OS_ERROR;
    }
    port_unlock(k);
    return r;
}

/* ---- message queue ---- */
void os_queue_init(os_queue *q, void *buf, uint16_t size, uint16_t capacity)
{
    memset(q, 0, sizeof *q);
    list_init(&q->senders);
    list_init(&q->receivers);
    q->buf = buf;
    q->size = size;
    q->capacity = capacity;
}
static void q_push(os_queue *q, const void *msg)
{
    const uint32_t at = ((uint32_t)q->head + q->used) % q->capacity;
    memcpy(q->buf + at * q->size, msg, q->size);
    q->used++;
}
os_err os_queue_send(os_queue *q, const void *msg, uint32_t timeout)
{
    os_task *self = os_current;
    os_err r = OS_OK;
    const uint32_t k = port_lock();
    os_task *w = waitq_top(&q->receivers);
    if (w) {
        memcpy(w->xfer, msg, q->size);
        unblock(w, OS_OK);
        resched();
    } else if (q->used < q->capacity) {
        q_push(q, msg);
    } else if (timeout == 0) {
        r = OS_TIMEOUT;
    } else {
        self->xfer = (void *)(uintptr_t)msg; /* only read through this pointer */
        block(&q->senders, timeout);
        port_unlock(k);
        return self->result;
    }
    port_unlock(k);
    return r;
}
os_err os_queue_recv(os_queue *q, void *msg, uint32_t timeout)
{
    os_task *self = os_current;
    os_err r = OS_OK;
    const uint32_t k = port_lock();
    if (q->used > 0) {
        memcpy(msg, q->buf + (size_t)q->head * q->size, q->size);
        q->head = (uint16_t)((q->head + 1u) % q->capacity);
        q->used--;
        os_task *w = waitq_top(&q->senders);
        if (w) {
            q_push(q, w->xfer);
            unblock(w, OS_OK);
            resched();
        }
    } else if (timeout == 0) {
        r = OS_TIMEOUT;
    } else {
        self->xfer = msg;
        block(&q->receivers, timeout);
        port_unlock(k);
        return self->result;
    }
    port_unlock(k);
    return r;
}

/* ---- signals ---- */
void os_signal(os_task *t, uint32_t bits)
{
    const uint32_t k = port_lock();
    t->signals |= bits;
    if (t->state == OS_BLOCKED && (t->signals & t->signal_mask)) {
        unblock(t, OS_OK);
        resched();
    }
    port_unlock(k);
}
uint32_t os_signal_wait(uint32_t mask, uint32_t timeout)
{
    os_task *self = os_current;
    uint32_t k = port_lock();
    if (!(self->signals & mask) && timeout != 0) {
        self->signal_mask = mask;
        block(NULL, timeout);
        port_unlock(k);
        k = port_lock();
        self->signal_mask = 0;
    }
    const uint32_t got = self->signals & mask;
    self->signals &= ~got;
    port_unlock(k);
    return got;
}
