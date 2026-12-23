/* What the kernel needs from a processor. */
#ifndef PORT_H
#define PORT_H
#include "os.h"

uint32_t port_lock(void);            /* mask kernel interrupts, return the old state */
void port_unlock(uint32_t state);    /* a pending switch happens here at the latest */
void port_pend_switch(void);         /* ask for a switch once interrupts are unmasked */
bool port_in_isr(void);
void *port_stack_init(uint32_t *top, void (*fn)(void *), void *arg, void (*exit)(void));
void port_guard(uint32_t *limit);    /* protect the OS_GUARD_BYTES below limit */
void port_start(void);               /* start os_current and the tick */
void port_idle(void);                /* sleep until an interrupt */
uint32_t port_cycles(void);          /* free-running, wraps */
uint32_t port_tick_cycles(uint32_t tick); /* the port_cycles() value when that tick was due */
#endif
