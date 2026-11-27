# VitrumOS

Một hệ điều hành hobby x86 32-bit với giao diện "liquid glass" — nhẹ, mượt, viết bằng C + NASM.
**by The CongaHub Team**

![VitrumOS M3](m3.png)

## Trạng thái

| Mốc | Nội dung | Trạng thái |
|-----|----------|------------|
| M0 | GRUB + Multiboot2, VBE 1024x768x32, serial debug | ✅ |
| M1 | Rasterizer phần mềm: SDF rounded-rect, shadow, stroke, AA circle/ring, line, text, sprite | ✅ |
| M2 | Kernel core: GDT/IDT/PIC/PIT, PMM, heap, PS/2 keyboard + mouse, frame loop 60fps | ✅ |
| M2.1 | Tăng tốc máy thật: RAM backbuffer, damage rects, MTRR write-combining | ✅ |
| M3 | Compositor + window manager: boot splash, wallpaper bake, damage rects, cửa sổ kính blur, dock, topbar | ✅ |
| M4 | Liquid glass nâng cao (refraction, edge highlight) — gate ≥55fps trên VMware | ⏳ |
| M5 | Terminal + file manager | ⏳ |

## Desktop (M3)

- Boot splash: logo cầu kính, vòng tiến trình + thanh %, fade chéo sang desktop.
- Logo **The CongaHub Team** chỉ nằm trong cửa sổ About (kiểu `winver`), không đặt trên splash.

![Boot splash](splash.png)

- 4 cửa sổ kính (System / Notes / Liquid Glass / About): kéo bằng title bar, click để focus,
  X để đóng, dock dưới màn hình để mở lại.
- Nền kính blur **thật**: wallpaper + các cửa sổ nằm dưới được làm nhoè bằng box blur 2 lượt
  trên bản downsample 4×, rồi tint + sheen.
- Chỉ vùng thay đổi được composite lại (damage rects) và present xuống VRAM.

![Kéo cửa sổ kính lên trên cửa sổ khác](m3-drag.png)

Chi tiết kỹ thuật: [docs/M3-compositor-wm.md](docs/M3-compositor-wm.md).

## Yêu cầu

- Boot: BIOS (không EFI), GRUB + Multiboot2
- Đồ hoạ: VBE 1024×768×32 linear framebuffer, render 100% phần mềm
- Input: PS/2 keyboard + mouse
- Không có: networking, USB, SMP, 64-bit, EFI/GOP

## Build

Cần WSL2 Ubuntu (hoặc Linux) với: `gcc-multilib nasm grub-pc-bin xorriso mtools make`

```bash
make        # build/kernel.elf
make iso    # vitrumos.iso (GRUB rescue ISO)
make clean
```

Chạy thử trên QEMU (headless, log ra serial):

```bash
qemu-system-i386 -cdrom vitrumos.iso -vga std -serial file:serial.log \
                 -monitor tcp:127.0.0.1:4444,server,nowait
```

Hoặc boot `vitrumos.iso` trong VMware / VirtualBox (chọn BIOS, không EFI).

Máy thật: ghi ISO ra USB (ví dụ bằng Ventoy) và boot ở chế độ **BIOS/CSM**.
Chuột cần PS/2 hoặc bật *USB Legacy Support* trong BIOS (kernel chưa có USB HID stack).

Nếu hình ảnh chậm trên máy thật, xem log serial (`mtrr:` ...) — kernel cần MTRR để bật
write-combining cho framebuffer. Serial của máy thật có thể đọc bằng cổng COM / USB-TTL.

## Cấu trúc

```
boot/entry.asm        multiboot2 header, stack, nhảy vào kernel_main
kernel/kernel_main.c  entry, parse Multiboot2 (fb + mmap), init theo thứ tự
kernel/link.ld        load @ 1 MiB
kernel/gfx.[ch]       rasterizer: SDF, shadow, AA shapes, text, sprite, save/restore,
                      clip, offscreen target, glass panel (blur), blit bo góc
kernel/comp.[ch]      compositor: bake wallpaper, damage rects, present, software cursor
kernel/wm.[ch]        window manager: z-order, drag/focus/close, dock, topbar, 2 surface/cửa sổ
kernel/splash.[ch]    boot splash + fade sang desktop
kernel/brand.h        logo The CongaHub Team (300×68 ARGB từ assets/brand-nobg.png)
kernel/demo_m3.c      demo mốc M3 (desktop, nội dung 4 cửa sổ, profiler)
kernel/demo_m1.c      demo mốc M1 (primitives)
kernel/demo_m2.c      demo mốc M2 (frame loop 60fps, mouse, keyboard)
kernel/gdt.c          GDT phẳng
kernel/idt.c          IDT 48 vector + dispatch exception/IRQ
kernel/isr_stubs.asm  stub asm cho 32 exception + 16 IRQ
kernel/pic.c          8259 PIC remap → 0x20/0x28
kernel/timer.c        PIT 1000 Hz
kernel/pmm.[ch]       physical memory manager (bitmap 4 KiB frame)
kernel/heap.[ch]      kernel heap (free-list, grow theo segment)
kernel/ps2.[ch]       PS/2 keyboard (scancode set 1) + mouse (3-byte packet)
kernel/serial.[ch]    UART 16550 @ 0x3F8 debug console
tools/                script phụ trợ (ppm→png, png→C, disasm helper)
```

Tham khảo chi tiết từng mốc trong [docs/](docs/).
