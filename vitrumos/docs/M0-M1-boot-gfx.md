# M0 / M1 — Boot và Rasterizer

## M0 — Boot tới framebuffer

- `boot/entry.asm`: header Multiboot2 (magic `0xE85250D6`, arch 0 = i386, framebuffer tag yêu cầu
  1024×768×32), stack 16 KiB, nhảy tới `kernel_main(eax, ebx)`.
- `kernel_main`: kiểm tra `eax == 0x36D76289` (magic *lúc entry*, khác magic trong header),
  parse tag type 8 (framebuffer) → `addr / pitch / width / height / bpp / color_type`.
  Yêu cầu 32 bpp, `color_type == 1` (RGB), nếu không thì panic ra VGA text mode.
- `kernel/link.ld`: load tại 1 MiB, thứ tự `.multiboot2 .text .rodata .data .bss`.
- Debug: UART 16550 @ 0x3F8 (`serial_puts/hex/dec`) — QEMU `-serial file:serial.log`.
- Kết quả: nền gradient Ice Glass, 8 thanh màu, Glass Sphere thủ tục, banner.

Giá trị thực tế của tag framebuffer: `addr=0xFD000000 pitch=0x1000 1024x768x32 color_type=1`.

## M1 — Rasterizer phần mềm

Toàn bộ nằm trong `kernel/gfx.c`, không dùng thư viện, không libm.

| Primitive | Ghi chú |
|---|---|
| `gfx_round_rect` | SDF rounded-rect, mask cache 16 slot, arena 3 MiB, alpha + màu |
| `gfx_shadow` | mask có padding + 2 pass box blur, cache theo `(w,h,r,spread)` |
| `gfx_round_rect_stroke` | hiệu của mask ngoài − mask trong |
| `gfx_circle` / `gfx_ring` | AA bằng **integer sqrt** + coverage 8.8 (bản M2; bản M1 dùng x87) |
| `gfx_line` | bilinear AA (`line_plot4`) |
| `gfx_arc` | quét bằng chuỗi brush circle dày |
| `gfx_glass_ball` | radial gradient + rim + highlight 10–11h + refraction 4–5h |
| text 8×8 | `font8x8.h` (public domain), scale nguyên, multiline, centered |
| `gfx_sprite_blit` | blit RGBA (alpha ở byte cao) |
| sin/cos Q16 | bảng 256 phần tử dựng lúc runtime bằng Taylor |
| `gfx_save` / `gfx_restore` | copy frame ↔ backbuffer (`rep movsl` khi pitch == width) |

Lưu ý kỹ thuật:

- Không link libgcc → tránh mọi phép chia 64-bit (`__udivdi3`). Mọi phép chia trong gfx dùng 32-bit.
- `gfx_sqrtf` dùng x87 inline asm (`fsqrt`) — hoạt động, nhưng per-pixel quá chậm trên QEMU,
  nên từ M2 đã chuyển hot path sang integer sqrt.
- Demo M1: 4 card kính + footer "M1 OK"; serial in `M1 demo cycles` để so sánh hiệu năng.
