#ifndef HOST_H
#define HOST_H
#include "port.h"
extern void (*host_preempt)(void);              /* called before each kernel call */
extern void (*host_idle)(void);                 /* the interrupt that ends idling */
void host_interrupt(void (*handler)(void));     /* run handler as an interrupt */
void host_stop(void);                           /* from a task: os_start() returns */
#endif
