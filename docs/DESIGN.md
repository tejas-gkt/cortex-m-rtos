# Design notes

## Waiting and handing over

A task is in exactly one place: a ready queue, a wait queue, or only the timeout
list. Wait queues are sorted by effective priority, first come first served among
equals.

Resources are handed over directly. `os_mutex_unlock()` makes the first waiter the
owner before it has run, `os_sem_give()` leaves the count at 0, and a sent message
is copied straight into the receiver's buffer. No third task can slip in between,
so a woken task never has to try again and its waiting time stays bounded.

## Priority inheritance

The effective priority of a task is the highest of its own and those of all tasks
waiting for a mutex it holds. `update_prio()` recalculates this and, if the task is
itself waiting for a mutex, goes on to that owner. It runs whenever the set of
waiters changes:

- a task starts waiting: the chain may rise
- a waiter times out: the chain may fall. This is easily forgotten, and leaves the
  owner running at a borrowed priority
- a mutex is unlocked: the old owner falls back, and goes *before* its equals, since
  it did not give up its turn. The new owner needs nothing, because it was first in
  the queue and nobody left in it is more urgent

The loop ends because the waiting relation has no circles. `os_mutex_lock()` walks
the same chain first and returns `OS_DEADLOCK` instead of closing one.

These walks run with kernel interrupts masked. Their length is limited by the number
of tasks, which is part of the worst case.

## Interrupt masking

Critical sections raise `BASEPRI` instead of disabling interrupts. Handlers with a
priority value below `0x40` are never masked, but may not call the kernel. SysTick
and PendSV have the lowest priority, so a switch happens only after all handlers
are done.

If interrupts are masked for longer than a tick, ticks are lost and kernel time
runs late. The tick handler notices this and moves its reference, so measured
response times are not falsified.

## Stack overflow

The lowest bytes of each stack are closed by an MPU region that moves with every
switch. When a push hits it, the processor first saves registers on the same stack
in order to report the fault. That save must also land inside the guard:

- without floating point it is 32 bytes, and so is the guard
- with it, 104 bytes. A 32-byte guard was stepped over in testing, and the save
  overwrote the kernel's own variables. The guard is therefore 128 bytes

The fault handler takes the task off all lists, passes on its mutexes and returns
through a spare stack frame into the next switch. PendSV has its own check, because
it saves up to 100 bytes itself and must not fault while doing so.

If the overflow happens while the kernel is changing its lists, they may be half
changed. This is recognised by `BASEPRI` and ends in `os_panic()`.

## The timing calculator

For a task with cost C and blocking B it looks for the smallest R with

    R = C + B + sum over more urgent tasks j of ceil(R / Tj) * Cj

where each job also pays for its switches, and R for the ticks it spans. B counts
only critical sections of less urgent tasks on mutexes that this task or a more
urgent one uses. Under inheritance each such task blocks once at most, and so does
each mutex, so B is the smaller of the two sums.

`tests/test_rta.py` compares this with a brute-force simulation of small random task
sets. Without mutexes the result must match exactly; with them it may never be
exceeded, and some cases must come within one step of it.

The bound for `logging` lies well above the measurement. Its response time is close
to 20 ms, where one more release of `fusion` and two each of `comms` and `control`
begin to count. A bound has to include them.

## How the kernel is tested

`tests/host` runs the unchanged kernel in a PC process. Tasks are coroutines, and
random interrupts strike right before kernel calls. At each call the test recomputes
from scratch what must hold: the most urgent ready task runs, every priority equals
its definition, every queue is sorted, every task is in one place, no one waits for
something that is available.

To see whether the tests notice errors, nine faults were put into the kernel by
hand. Six were caught at once and two after adding a scenario for them. The last
was the removal of a line that turned out to be superfluous; it stayed out. Faults in the assembly port are only
found by the tests in `tests/target`.

An interrupt in the middle of a kernel function is not simulated on the PC, because
the kernel masks them there. The target tests cover the real masking.
