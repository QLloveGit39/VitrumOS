# M2 — Kernel Core

Mục tiêu: từ một kernel chỉ biết vẽ, biến nó thành một kernel *sống*: quản lý bộ nhớ,
nhận interrupt, đọc bàn phím/chuột, và chạy một vòng lặp khung hình 60 fps ổn định.

Kết quả: ảnh `m2.png` — cửa sổ kính, số liệu hệ thống cập nhật realtime, gõ phím hiện chữ,
chuột di chuyển mượt, FPS = 60.

---

## 1. Thứ tự khởi tạo

```
serial_init
parse Multiboot2  → framebuffer tag (type 8), memory map tag (type 6)
pmm_init(mbi)     → bitmap frame allocator
heap_init()       → 128 KiB segment đầu tiên
gdt_init()        → nạp GDT phẳng, reload ds/es/fs/gs/ss + far jump cs
idt_init()        → 48 gate (0..31 exception, 32..47 IRQ)
pic_remap()       → IRQ0..7 = 0x20.., IRQ8..15 = 0x28..
timer_init(1000)  → PIT mode 3, 1000 Hz
gfx_init(...)     → framebuffer + cache
kbd_init(); mouse_init()   ← phải SAU gfx_init (mouse lấy tâm theo gfx_w/h)
pic_unmask(0) / (1) / (12)
sti  → demo_m2_run()
```

Thứ tự `gfx_init` trước `mouse_init` là bắt buộc: chuột khởi tạo vị trí giữa màn hình.

## 2. GDT / IDT / PIC

- **GDT**: 3 entry (null, code 0x9A, data 0x92), granularity 4 KiB / limit 4 GiB → phẳng.
- **IDT**: 256 gate; 48 gate đầu trỏ tới stub asm.
- **Stub** (`isr_stubs.asm`): mỗi vector đẩy `int_no` (và `err` giả nếu CPU không đẩy),
  nhảy tới `isr_common` → `pusha` → `isr_dispatch(isr_regs_t*)` → `popa` → `iret`.
- **PIC**: remap về 0x20/0x28; unmask IRQ0 (timer), IRQ1 (keyboard), IRQ12 (mouse),
  cascade IRQ2 mở tự động khi unmask slave.

Exception in ra serial: số hiệu, error code, eip, cs, eflags, toàn bộ thanh ghi và 12 dword stack.

## 3. PMM — bitmap allocator

- Đọc Multiboot2 memory map (tag type 6), quét 2 lượt: tìm địa chỉ cao nhất, rồi free toàn bộ
  range `type == 1` (available).
- Bitmap tĩnh `MAX_PAGES/8` = 128 KiB → quản lý tới 4 GiB.
- Reserve: 1 MiB đầu (BIOS/VGA), kernel image (`_kernel_start.._kernel_end`), Multiboot2 info.
- API: `pmm_alloc_frame(s)`, `pmm_free_frame(s)` (cấp phát theo run liên tiếp), `pmm_free_bytes()`.

Log thực tế: `usable=127MB free=120MB maxpage=0x7FE0`.

## 4. Heap

- Free-list first-fit, mỗi segment 32 frame (128 KiB) lấy từ PMM, split khi dư.
- Chưa coalesce (đủ cho M2–M3, sẽ thay bằng allocator tốt hơn nếu cần).
- Kiểm chứng trong demo: cấp 1K/4K/16K, free 4K, địa chỉ in ra serial.

## 5. PIT — nhịp thời gian

- PIT channel 0, mode 3, divisor `1193182 / hz` → **1000 Hz** (`timer_ticks()` là ms).
- Vòng lặp khung hình dùng `hlt` tới mốc `pace_start + pace_frame*1000/60` → đúng 60 fps,
  không busy-wait.

## 6. PS/2 keyboard + mouse

- Controller 8042: `0x60` data, `0x64` status/cmd; luôn chờ bit OBF/IBF trước khi đọc/ghi.
- **Keyboard** (IRQ1): scancode set 1, xử lý make/break, shift, extended prefix 0xE0 bị bỏ qua,
  ring buffer 256 byte → `kbd_getc()`.
- **Mouse** (IRQ12): bật aux (`0xA8`), đặt config byte (IRQ12 + aux clock), `0xF6`/`0xF4`.
  Đóng gói 3 byte, resync khi bit 3 của byte đầu mất, xử lý dấu 8-bit qua bit 4/5 của flags,
  kẹp toạ độ trong màn hình.
- Quan sát: QMP `input-send-event` (rel x/y) → serial `mouse dx=127 dy=100` (PS/2 giới hạn ±127/packet).

## 7. Vòng lặp khung hình & tối ưu

Vẽ cả scene mỗi frame là quá chậm (blur shadow rất đắt). Chiến lược tạm cho M2:

1. **Bake** scene tĩnh (nền, card, shadow, ball, tiêu đề) một lần vào backbuffer 3 MiB.
2. Mỗi frame: `gfx_restore()` (copy `rep movsl`) rồi chỉ vẽ phần động (số liệu, chữ gõ, 4 bóng,
   số FPS, con trỏ).

Đo bằng `rdtsc` trong kernel:

| Thành phần | Trước | Sau |
|---|---|---|
| 4 bubble (circle + ring) | ~70 M cycles | ~11.9 M cycles |
| restore 3 MiB | — | ~8.6 M cycles |

Nguyên nhân bubble chậm: `gfx_sqrtf` (x87 `fsqrt`) chạy per-pixel, QEMU TCG mô phỏng softfloat
cực đắt. Đã thay bằng **integer sqrt** (thuật toán bit-by-bit) + coverage 8.8 fixed point
trong `gfx_circle` / `gfx_ring` → nhanh gấp ~6 lần, FPS từ 28 lên **60**.

## 8. Bug đã gặp & cách sửa

| Triệu chứng | Nguyên nhân | Sửa |
|---|---|---|
| Card vẽ xong nhưng text/ball/mọi thứ sau đó mất | arena cache mask 640 KiB không đủ cho 3 shadow → reset giữa scene | nâng arena lên 3 MiB |
| GP fault (`pop %ebx` trong `gfx_blend`), con trỏ FB thành rác | inline asm `rep movsl` dùng constraint `"+D"(FB)` → ghi ngược EDI đã tăng vào biến `FB` | dùng biến cục bộ `uint32_t *d = FB` |
| Ảnh screenshot thiếu nửa scene | screendump chụp giữa frame (chưa double buffer) | chấp nhận ở M2; M3 compositor sẽ double-buffer |
| FPS báo 108 sau khi bake | pacing bị "catch-up" sau 1.4–1.9 s bake | resync `pace_start`/`pace_frame` sau bake |

## 9. Việc còn lại (chuyển sang M3)

- ~~Double buffering + damage rect~~ → đã làm ở M2.1 (xem dưới).
- Blur thật (downsample + box blur nhiều pass) — gate M4: ≥55 fps trên VMware.

---

# M2.1 — Sửa tốc độ trên máy thật

Kết quả test thực tế trước khi sửa:

| Nơi test | FPS | Chuột | Phím | Màn hình |
|---|---|---|---|---|
| QEMU (TCG) | 60 | OK | OK | ổn |
| VMware | 29 ± 1 | OK | OK | chớp mạnh |
| Máy thật (Ventoy) | 8 | **không** (chuột USB-C) | OK | chớp mạnh |

## Chẩn đoán

QEMU nhanh hơn máy thật là dấu hiệu **nút cổ chai không phải CPU mà là VRAM**.
Trong QEMU, framebuffer chỉ là RAM của host → đọc/ghi rẻ. Trên máy thật, LFB là
MMIO qua PCIe: **mỗi lần đọc là uncached (~hàng trăm cycle)**.

Code cũ vẽ *trực tiếp* vào VRAM và dùng alpha blending → mỗi pixel là
**1 read + 1 write** vào MMIO, cộng thêm `gfx_restore()` ghi lại 3 MiB mỗi frame
(786 432 dword) và `gfx_save()` *đọc* 3 MiB từ VRAM lúc bake.
Đó cũng chính là nguyên nhân chớp màn hình: vẽ dở dang lên màn hình đang quét.

## Sửa

1. **Backbuffer trong RAM** (`gfx.c`): mọi primitive vẽ vào `backbuf[]` (RAM, cache được).
   `FB` giờ trỏ vào RAM, `VF` là VRAM thật.
2. **Damage rects** (`demo_m2.c`): mỗi frame chỉ restore + vẽ + present những vùng thay đổi
   (số liệu, chữ gõ, 4 bubble cũ/mới, số FPS, con trỏ cũ/mới) — tối đa 24 rect.
3. **`gfx_present()` / `gfx_present_rect()`**: copy `rep movsl` tuần tự RAM → VRAM
   (ghi-only, thân thiện với write-combining), chấp nhận pitch ≠ width.
4. **MTRR Write-Combining** (`mtrr.c`): tìm dải MTRR đang bao LFB
   (BIOS thường đặt UC) → đổi sang **WC**, hoặc lập dải WC mới nếu còn slot trống.
   Ghi tuần tự vào VRAM nhờ đó được gộp thành full cache line.
5. Guard: mode lớn hơn 1024×768 → panic rõ ràng thay vì tràn backbuffer.

## Kết quả đo (QEMU `-cpu core2duo`, có MTRR)

| Hạng mục | Trước | Sau |
|---|---|---|
| VRAM ghi mỗi frame | 786k px | **104k px** (7.5×) |
| restore (RAM→RAM) | 8.3 M cycles | **1.0–1.7 M cycles** |
| present | — (ghi trực tiếp) | 1.0–2.0 M cycles |
| draw | 12 M cycles (đọc VRAM) | **3.2–9.7 M cycles** (RAM) |
| FPS | 60 (QEMU) / 29 (VMware) / 8 (thật) | 60 (QEMU) |

Trên máy thật, lượng ghi VRAM giảm ~7.5× **và** mỗi lần ghi rẻ hơn nhiều nhờ WC.

## Chẩn đoán ngay trên máy thật

Card **System** hiển thị sẵn hai chỉ báo — không cần serial:

- `FB cache: write-combining (MTRR)` (xanh) hoặc
  `FB cache: UNCACHED - no MTRR WC (slow)` (đỏ) — nếu đỏ thì máy không bật được WC.
- `Present: Nk px/frame` — lượng pixel đẩy ra VRAM mỗi frame (kỳ vọng ~100–110k;
  nếu gần 786k nghĩa là đang rơi vào nhánh full-frame).

## Ghi chú chuột USB-C

VitrumOS chỉ có driver PS/2. Chuột USB cần:
- bật **USB Legacy Support / USB Keyboard and Mouse Simulator** trong BIOS (phần lớn
  laptop có), khi đó BIOS giả lập PS/2 → dùng được ngay; hoặc
- viết USB HID stack (UHCI/OHCI/EHCI + HID boot protocol) — ngoài phạm vi M2, có thể
  thêm ở mốc sau.

