# make test      kernel tests on the PC, and the timing calculator (about 10 s)
# make target    tests on an emulated Cortex-M3 and Cortex-M4F
# make inversion priority inversion with and without inheritance, drawn as a chart
# make timing    compares calculated and measured response times
# make timing-without   the same without inheritance, where the bound is broken
# make stm32     firmware for the STM32F411 "Black Pill"
CC    ?= gcc
CROSS ?= arm-none-eabi-
PY    ?= python3
B     ?= build
WARN  := -Wall -Wextra -Wshadow
# -icount makes one instruction take a fixed time. Only while the processor sleeps does the
# clock follow the PC, and a busy PC would then show up as longer response times. So the
# measuring programs do not sleep in the emulator, and every run of them is identical.
QEMU  := qemu-system-arm -display none -monitor none -serial stdio -icount shift=5 \
	-semihosting-config enable=on,target=native
KERNEL := kernel/kernel.c kernel/os.h port/port.h

all: test target timing stm32

# ---- PC ---------------------------------------------------------------------
$(B)/test_kernel: tests/host/test_kernel.c port/host/port.c port/host/host.h tests/check.h $(KERNEL)
	@mkdir -p $(B)
	$(CC) -std=gnu11 -g -O1 -fsanitize=undefined -fno-sanitize-recover=all $(WARN) \
	    -Ikernel -Iport -Iport/host $< port/host/port.c -o $@
SEEDS := 1 2 3 4
test: $(SEEDS:%=run-fuzz-%) run-rta
run-fuzz-%: $(B)/test_kernel
	./$< $*
run-rta:
	$(PY) tests/test_rta.py

# ---- targets ----------------------------------------------------------------
m3_FLAGS    := -mcpu=cortex-m3 -Iboard/mps2
m4_FLAGS    := -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16 -Iboard/mps2
stm32_FLAGS := -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16 -Iboard/stm32f411
m3_MEASURE := -DPORT_IDLE_SPINS
m4_MEASURE := -DPORT_IDLE_SPINS
m3_BOARD := mps2
m4_BOARD := mps2
stm32_BOARD := stm32f411
TFLAGS := -std=gnu11 -mthumb -O2 -g -ffunction-sections -fdata-sections $(WARN) \
	-Ikernel -Iport -Iboard -nostartfiles --specs=nano.specs --specs=nosys.specs \
	-Wl,--gc-sections -Wl,--no-warn-rwx-segments -Lboard
TSRC := kernel/kernel.c port/cortex_m/port.c board/startup.c
THDR := kernel/os.h port/port.h board/board.h board/sections.ld tests/check.h

# $(call elf,machine,name,source,extra flags)
define elf
$(B)/$(1)/$(2).elf: $(3) $(TSRC) $(THDR) $(wildcard board/$($(1)_BOARD)/*)
	@mkdir -p $(B)/$(1)
	$(CROSS)gcc $($(1)_FLAGS) $(TFLAGS) $(4) $(3) $(TSRC) board/$($(1)_BOARD)/board.c \
	    -T board/$($(1)_BOARD)/link.ld -o $$@
endef
define machine
$(call elf,$(1),test,tests/target/test_target.c,)
$(call elf,$(1),inversion-pi,tests/target/inversion.c,$($(1)_MEASURE) -DOS_TRACE=trace_event)
$(call elf,$(1),inversion-nopi,tests/target/inversion.c,$($(1)_MEASURE) -DOS_TRACE=trace_event -DOS_INHERITANCE=0)
$(call elf,$(1),timing,tests/target/timing.c,$($(1)_MEASURE) )
$(call elf,$(1),timing-nopi,tests/target/timing.c,$($(1)_MEASURE) -DOS_INHERITANCE=0)
endef
$(eval $(call machine,m3))
$(eval $(call machine,m4))
$(eval $(call machine,stm32))

target: target-m3 target-m4
target-m3: $(B)/m3/test.elf
	timeout 60 $(QEMU) -M mps2-an385 -kernel $<
target-m4: $(B)/m4/test.elf
	timeout 60 $(QEMU) -M mps2-an386 -kernel $<

$(B)/%.txt: $(B)/m3/%.elf
	timeout 60 $(QEMU) -M mps2-an385 -kernel $< > $@
inversion: $(B)/inversion-pi.txt $(B)/inversion-nopi.txt
	$(PY) tools/trace.py $^ --out docs/inversion.png
timing: $(B)/timing.txt
	$(PY) tools/rta.py $< --tick-us 1000 --check
# The counter-example: here the urgent task must exceed its calculated bound.
timing-without: $(B)/timing-nopi.txt
	! $(PY) tools/rta.py $< --tick-us 1000 --check

stm32: $(B)/stm32/test.elf $(B)/stm32/timing.elf
	for f in test timing; do $(CROSS)objcopy -O binary $(B)/stm32/$$f.elf $(B)/stm32/$$f.bin; done
	$(CROSS)size $^

clean:
	rm -rf $(B)
.PHONY: all test run-rta target target-m3 target-m4 inversion timing timing-without stm32 clean
.SECONDARY:
