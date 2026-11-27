; ============================================================
; VitrumOS - M0: Multiboot2 entry
; by The CongaHub Team
; Assemble: nasm -f elf32 boot/entry.asm -o build/entry.o
; ============================================================

MB2_MAGIC    equ 0xE85250D6          ; multiboot2 header magic
MB2_ARCH     equ 0                   ; 0 = i386
MB2_FB_TAG   equ 5                   ; framebuffer header tag
MB2_FB_W     equ 1024
MB2_FB_H     equ 768
MB2_FB_BPP   equ 32
MULTIBOOT2_BOOTLOADER_MAGIC equ 0x364D5264  ; eax on entry

section .multiboot2
align 8
mb2_header:
    dd MB2_MAGIC
    dd MB2_ARCH
    dd mb2_header_end - mb2_header
    dd -(MB2_MAGIC + MB2_ARCH + (mb2_header_end - mb2_header))

    ; framebuffer tag: request 1024x768x32 (required)
    align 8
    dw MB2_FB_TAG                    ; type
    dw 1                             ; flags: required
    dd 20                            ; size
    dd MB2_FB_W
    dd MB2_FB_H
    dd MB2_FB_BPP

    ; end tag
    align 8
    dw 0
    dw 0
    dd 8
mb2_header_end:

section .bss
align 16
stack_bottom:
    resb 16384                       ; 16 KiB kernel stack
stack_top:

section .text
global _start
extern kernel_main

_start:
    cli                              ; no interrupts during boot
    mov esp, stack_top

    push ebx                         ; arg2: multiboot2 info pointer
    push eax                         ; arg1: magic (cdecl: right-to-left)
    call kernel_main

.hang:
    cli
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
