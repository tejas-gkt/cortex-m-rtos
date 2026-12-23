/* Runs the kernel inside a PC process: tasks are ucontext coroutines, and an
 * "interrupt" is a call to host_interrupt(). For tests. */
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>

#include "host.h"

#define MAX_TASKS 40
#define HOST_STACK (128 * 1024)
typedef struct { ucontext_t ctx; void (*fn)(void *); void *arg; void (*exit)(void); char *stack; } fiber;
static fiber fibers[MAX_TASKS];
static int used;
static ucontext_t outside;
static uint32_t nesting, cycles;
static bool pending, in_isr;
static fiber *running;
void (*host_preempt)(void);
void (*host_idle)(void) = os_tick;

static void switch_now(void)
{
    while (pending) {
        pending = false;
        nesting = 1;
        os_switch();
        nesting = 0;
        fiber *from = running, *to = os_current->sp;
        if (to == from) return;
        running = to;
        if (swapcontext(&from->ctx, &to->ctx) != 0) abort();
    }
}
uint32_t port_lock(void)
{
    if (nesting == 0 && !in_isr && host_preempt) {
        host_preempt(); /* the worst moment for an interrupt: just before a kernel call */
    }
    cycles++;
    return nesting++;
}
void port_unlock(uint32_t old)
{
    nesting = old;
    if (old == 0 && !in_isr) switch_now();
}
void port_pend_switch(void) { pending = true; }
bool port_in_isr(void) { return in_isr; }
void port_guard(uint32_t *limit) { (void)limit; }
uint32_t port_cycles(void) { return cycles; }
uint32_t port_tick_cycles(uint32_t tick) { return tick; }
void port_idle(void) { host_interrupt(host_idle); }

void host_interrupt(void (*handler)(void))
{
    if (in_isr || nesting) abort();
    in_isr = true;
    handler();
    in_isr = false;
    switch_now();
}
static void entry(int i)
{
    fibers[i].fn(fibers[i].arg);
    fibers[i].exit();
}
void *port_stack_init(uint32_t *top, void (*fn)(void *), void *arg, void (*exit_)(void))
{
    (void)top;
    if (used == MAX_TASKS) abort();
    fiber *f = &fibers[used];
    f->fn = fn;
    f->arg = arg;
    f->exit = exit_;
    if (!f->stack) f->stack = malloc(HOST_STACK);
    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = HOST_STACK;
    f->ctx.uc_link = NULL;
    makecontext(&f->ctx, (void (*)(void))entry, 1, used++);
    return f;
}
void port_start(void)
{
    running = os_current->sp;
    pending = false;
    nesting = 0;
    swapcontext(&outside, &running->ctx);
}
void host_stop(void)
{
    in_isr = false;
    used = 0;
    setcontext(&outside);
}
