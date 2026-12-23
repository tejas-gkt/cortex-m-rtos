/* Small preemptive real-time kernel for Cortex-M3/M4.
 *
 * Priorities run from 0 (idle) to OS_PRIORITIES-1; a higher number is more
 * urgent. All memory is supplied by the caller, nothing is allocated.
 *
 * Calls with a timeout may block and are only for tasks. With timeout 0 every
 * call except the mutex ones may also be made from an interrupt handler whose
 * priority is at or below the kernel's (see OS_KERNEL_IRQ_PRIORITY). */
#ifndef OS_H
#define OS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef OS_PRIORITIES
#define OS_PRIORITIES 32 /* at most 32: one word holds the ready map */
#endif
#ifndef OS_INHERITANCE
#define OS_INHERITANCE 1 /* 0 only to demonstrate what goes wrong without it */
#endif
/* The lowest part of each stack is closed to all access while its task runs. It
 * must be at least as large as what the processor pushes when it reports the
 * overflow, or that push would land in someone else's memory: 32 bytes, or 104
 * with floating-point registers. */
#if defined(__ARM_FP)
#define OS_GUARD_BYTES 128u
#else
#define OS_GUARD_BYTES 32u
#endif
#define OS_STACK(name, bytes) \
    static uint32_t name[(bytes) / 4u] __attribute__((aligned(OS_GUARD_BYTES)))
#define OS_FOREVER UINT32_MAX
#define OS_MAX_TIMEOUT 0x7FFFFFFFu

typedef enum {
    OS_OK = 0,
    OS_TIMEOUT,    /* nothing arrived in time, or would block with timeout 0 */
    OS_DEADLOCK,   /* locking would close a circle of tasks waiting on each other */
    OS_OWNER_DIED, /* you HAVE the mutex, but its last owner was stopped inside it */
    OS_ERROR       /* wrong use, for instance unlocking someone else's mutex */
} os_err;

typedef struct os_node { struct os_node *next, *prev; } os_node;
typedef struct os_mutex os_mutex;

typedef enum { OS_READY, OS_BLOCKED, OS_DEAD } os_state;

typedef struct os_task {
    void *sp;              /* saved stack pointer. The port's assembly expects it first */
    uint32_t *stack_limit; /* and this second: lowest address the task may use */
    const char *name;
    os_node link;          /* in a ready queue or a wait queue */
    os_node tlink;         /* in the timeout list */
    os_node *waitq;        /* the wait queue the task is in, or NULL */
    os_mutex *blocked_on;  /* the mutex it waits for, or NULL */
    os_mutex *held;        /* mutexes it owns */
    void *xfer;            /* message buffer while blocked on a queue */
    uint32_t wake;         /* tick at which the wait times out */
    uint32_t signals, signal_mask;
    uint32_t cycles;       /* processor time used, in port_cycles() units, wraps */
    os_err result;
    uint8_t base, prio;    /* assigned and effective priority */
    uint8_t state;
    bool timed;            /* tlink is in use */
    uint8_t id;            /* for traces: order of creation, idle is 0 */
} os_task;

struct os_mutex {
    os_node waiters;
    os_task *owner;
    os_mutex *next_held;
    bool abandoned;
};

typedef struct { os_node waiters; uint32_t count, max; } os_sem;

typedef struct {
    os_node senders, receivers;
    uint8_t *buf;
    uint16_t size, capacity, head, used; /* size of a message, then counts of messages */
} os_queue;

/* Release bookkeeping of one periodic task. */
typedef struct {
    uint32_t period, deadline;   /* in ticks */
    uint32_t release;            /* tick of the current release */
    uint32_t jobs, misses;
    uint32_t worst_response;     /* in port_cycles() units, release to completion */
} os_periodic;

/* ---- kernel ---- */
void os_init(uint32_t *idle_stack, size_t idle_bytes);
/* Define the stack with OS_STACK(), in multiples of 32 bytes. Its lowest
 * OS_GUARD_BYTES become the guard and are not usable. */
void os_task_create(os_task *t, const char *name, void (*fn)(void *), void *arg, uint8_t prio,
                    uint32_t *stack, size_t bytes);
void os_start(void); /* does not return */
uint32_t os_now(void);
void os_yield(void);
void os_delay(uint32_t ticks);
void os_task_exit(void);
extern os_task *volatile os_current;

/* ---- periodic tasks ---- */
void os_periodic_init(os_periodic *p, uint32_t period, uint32_t deadline);
/* Ends the current job, records its response time and sleeps until the next
 * release. Returns false if the job missed its deadline. */
bool os_periodic_wait(os_periodic *p);

/* ---- mutex, with transitive priority inheritance. Not recursive. ---- */
void os_mutex_init(os_mutex *m);
os_err os_mutex_lock(os_mutex *m, uint32_t timeout);
os_err os_mutex_unlock(os_mutex *m);

/* ---- counting semaphore ---- */
void os_sem_init(os_sem *s, uint32_t count, uint32_t max);
os_err os_sem_take(os_sem *s, uint32_t timeout);
os_err os_sem_give(os_sem *s); /* OS_ERROR when already at max */

/* ---- message queue: messages are copied, first in first out ---- */
void os_queue_init(os_queue *q, void *buf, uint16_t size, uint16_t capacity);
os_err os_queue_send(os_queue *q, const void *msg, uint32_t timeout);
os_err os_queue_recv(os_queue *q, void *msg, uint32_t timeout);

/* ---- signals: 32 flags per task. Waiting for any flag in mask clears those seen ---- */
void os_signal(os_task *t, uint32_t bits);
uint32_t os_signal_wait(uint32_t mask, uint32_t timeout); /* 0 on timeout */

/* ---- called by the port ---- */
void os_tick(void);          /* from the tick interrupt */
void os_switch(void);        /* picks os_current; interrupts masked */
void os_kill_current(void);  /* interrupts masked; follow with a context switch */

/* ---- supplied by the application ---- */
void os_task_died_hook(os_task *t); /* its stack overflowed and it was stopped */
void os_panic(const char *why);     /* the kernel cannot continue; must not return */

/* ---- tracing: define OS_TRACE to a function called with interrupts masked ---- */
enum { OS_EV_SWITCH = 1, OS_EV_PRIO, OS_EV_LOCK, OS_EV_UNLOCK, OS_EV_BLOCK };
#ifdef OS_TRACE
void OS_TRACE(uint8_t event, uint8_t task, uint8_t value);
#endif
#endif
