# ============================================================
# VitrumOS - build system (runs inside WSL Ubuntu)
#   make        -> build/kernel.elf
#   make iso    -> vitrumos.iso (GRUB rescue ISO)
#   make clean
# ============================================================

BUILD := build
ISO   := vitrumos.iso

CC      := gcc
CFLAGS  := -m32 -std=c11 -ffreestanding -fno-pie -fno-pic \
           -fno-stack-protector -fno-builtin -Wall -Wextra -O2 -c
LD      := ld
LDFLAGS := -m elf_i386 -T kernel/link.ld -nostdlib
NASM    := nasm
NASMFLAGS := -f elf32

KERNEL_SRCS := $(filter-out kernel/demo_m1.c kernel/demo_m2.c,$(wildcard kernel/*.c))
KERNEL_OBJS := $(patsubst kernel/%.c,$(BUILD)/%.o,$(KERNEL_SRCS))
OBJS := $(BUILD)/entry.o $(BUILD)/isr_stubs.o $(KERNEL_OBJS)

HEADERS := $(wildcard kernel/*.h)

.PHONY: all iso clean

all: $(BUILD)/kernel.elf

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/entry.o: boot/entry.asm | $(BUILD)
	$(NASM) $(NASMFLAGS) $< -o $@

$(BUILD)/isr_stubs.o: kernel/isr_stubs.asm | $(BUILD)
	$(NASM) $(NASMFLAGS) $< -o $@

$(BUILD)/%.o: kernel/%.c $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $< -o $@

$(BUILD)/kernel.elf: $(OBJS) kernel/link.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

iso: $(BUILD)/kernel.elf
	cp $(BUILD)/kernel.elf iso/boot/kernel.elf
	grub-mkrescue -o $(ISO) iso 2>/dev/null

clean:
	rm -rf $(BUILD) iso/boot/kernel.elf $(ISO)
