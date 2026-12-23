# Real-time kernel for Cortex-M with timing analysis

A small preemptive operating system kernel for Cortex-M3 and M4, written from
scratch. It bounds how long an urgent task can be held up by less urgent ones,
and comes with a calculator that turns that into worst-case response times and
checks them against measurements.

| Feature | Details |
|---|---|
| Scheduling | 32 priorities, constant-time choice of the next task, equal priorities take turns |
| Mutexes | priority inheritance through whole chains of waiting tasks, undone when a waiter times out; a lock that would deadlock is refused |
| Other services | semaphores, message queues, signals, periodic tasks with deadline monitoring |
| Stack overflow | caught by the memory protection unit; the task is stopped, its mutexes pass on marked `OS_OWNER_DIED`, the rest keeps running |
| Interrupts | never switched off as a whole: handlers above the kernel's priority are not delayed by it |
| Size | 3.1 KB of code, 68 bytes per task plus its stack, no dynamic memory |

![Priority inversion with and without inheritance](docs/inversion.png)

*Recorded from the emulated processor. `high` needs a mutex held by `low`. Without
inheritance, `middle` delays both although it has nothing to do with the mutex.*

## Status

| Part | State |
|---|---|
| Kernel | tested on a PC with 3.2 million kernel calls under random interrupts, all internal rules checked at each call |
| Processor port | tested on an emulated Cortex-M3 and Cortex-M4F (QEMU) |
| STM32F411 port | compiles; starts in QEMU's similar STM32F405 machine. **Not yet run on a board** |

QEMU counts instructions, not clock cycles. The times below are consistent with
each other, but a real chip will give different ones. Measure there before you
rely on a deadline.

## Calculated and measured response times

Five periodic tasks sharing two mutexes, 83 % processor load, twelve runs with
different starting offsets on the emulated Cortex-M3 (`make timing`):

| Task | Period | Cost | Blocked by others, at most | Calculated bound | Worst measured |
|---|---|---|---|---|---|
| control | 5 ms | 1.00 | 0.70 | 1.75 | 1.30 |
| comms | 10 ms | 2.00 | 0.70 | 3.78 | 3.17 |
| fusion | 20 ms | 3.80 | 2.51 | 13.52 | 8.07 |
| logging | 50 ms | 6.11 | 1.80 | 27.93 | 18.81 |
| display | 100 ms | 11.80 | 0 | 68.20 | 49.82 |

With inheritance switched off (`make timing-without`), `control` takes up to
2.83 ms and breaks its bound.

## Try it without hardware

On Ubuntu or Debian:

```sh
sudo apt install build-essential qemu-system-arm gcc-arm-none-eabi libnewlib-arm-none-eabi
make -j4 test      # on the PC, a few seconds
make target        # on the emulated processors
make timing        # the table above
pip install -r tools/requirements.txt && make inversion    # the picture above
```

## Use it

```c
OS_STACK(idle_stack, 512);
OS_STACK(control_stack, 1024);
static os_task control;
static os_mutex bus;

static void control_task(void *arg)
{
    os_periodic p;
    os_periodic_init(&p, 5, 5);             /* every 5 ticks, due within 5 */
    for (;;) {
        os_mutex_lock(&bus, OS_FOREVER);
        read_sensor();
        os_mutex_unlock(&bus);
        if (!os_periodic_wait(&p)) report_missed_deadline();
    }
}
int main(void)
{
    os_init(idle_stack, sizeof idle_stack);
    os_mutex_init(&bus);
    os_task_create(&control, "control", control_task, NULL, 9, control_stack, sizeof control_stack);
    os_start();
}
```

The full interface is in [kernel/os.h](kernel/os.h). To check your own task set,
write its costs into a file as described at the top of `tools/rta.py`.

## On an STM32F411 Black Pill

Connect a USB-serial adapter: its RX to PA9, and GND.

```sh
make stm32
st-flash write build/stm32/test.bin 0x08000000      # expect PASSED at 115200 baud
st-flash write build/stm32/timing.bin 0x08000000    # save the output to board.txt
python3 tools/rta.py board.txt --check
```

The clock setup expects the 25 MHz crystal of the common boards.

## Limits

- An overflow inside a kernel call cannot be repaired and ends in `os_panic()`.
- A function that skips over the guard with a large local array is not caught.
- Tasks are trusted. The memory protection covers stacks, not one task from another.
- Mutexes are not recursive, and one core only.
- The calculator assumes that a task holds one mutex at a time. The kernel allows more.

## Layout

```
kernel/        the kernel, portable C
port/          cortex_m (assembly, fault handling), host (runs it in a PC process)
board/         mps2 (QEMU), stm32f411, start-up code
tests/         host (random load), target (on the processor), calculator tests
tools/         rta.py (response times), trace.py (chart)
docs/          design notes
```

MIT licensed.
