# M3 — Compositor + Window Manager

Mục tiêu: từ một màn hình vẽ demo, dựng **desktop thật**: nền tĩnh bake một lần, nhiều cửa sổ
kính xếp lớp, kéo thả, focus, dock, và chỉ vẽ lại những vùng thay đổi.

Kết quả: `m3.png` (desktop + gõ chữ trong Notes) và `m3-drag.png` (cửa sổ kính kéo lên trên
cửa sổ khác — phần nền bên dưới bị blur thật).

---

## 1. Trình tự khởi động

```
comp_init()            sprite con trỏ
splash_begin()         frame splash đầu tiên (2%)
comp_bake_wall(cb)     bake wallpaper, cb cập nhật thanh tiến trình
wm_init()              arena surface 8 MiB từ PMM
wm_add(...) x4         System / Notes / Liquid Glass / About
wm_dock_add(...) x4
wm_focus(win_notes)    con trỏ nhấp nháy mời gõ phím
wm_render_all(cb)      dựng bg + surf cho từng cửa sổ (82%..96%)
splash_progress(100)   lưu frame splash cuối
wm_composite_all()     composite toàn desktop vào backbuffer
splash_fade_out()      blend chéo splash → desktop, present
```

Boot splash và desktop dùng chung framebuffer/backbuffer; splash lưu lại frame cuối bằng
`gfx_save()`, sau đó `gfx_frame_blend()` trộn dần vào desktop đã composite sẵn.

## 2. Boot splash

![Boot splash](../splash.png)

- Nền gradient dọc 3 stop + một quả aurora tròn (blend theo `d²`, alpha ~ `t²`).
- Logo: `gfx_glass_ball()` — cùng hàm vẽ quả cầu thuỷ tinh dùng cho icon dock và cửa sổ Liquid.
- Vòng tiến trình: `gfx_ring()` nền + `gfx_arc()` chạy theo %.
- Wordmark "VitrumOS" (font pixel scale 5), tagline, dòng trạng thái, thanh bar bo tròn + %.
- Brand mark: `assets/brand.png` → `tools/png2c.py` → `kernel/brand.h` (300×68 ARGB,
  nền đen được key bằng flood-fill từ viền nên giữ được chữ đen bên trong logo).
- Bước tiến trình do wallpaper bake và việc dựng surface báo về; mỗi bước vẽ lại splash
  rồi `gfx_present()`.

## 3. Wallpaper bake

`comp_bake_wall()` vẽ một lần vào `wall[1024*768]`:

1. gradient dọc `#BCEFFD → #55B7DC → #08283D`;
2. 3 aurora glow (trắng ngà, teal, cyan) — alpha giảm theo bình phương khoảng cách;
3. 5 quả cầu kính trang trí ở rìa (nơi cửa sổ không che);
4. vignette tối 4 góc.

`comp_restore(rect)` chỉ copy đúng vùng từ `wall[]` vào backbuffer bằng `rep movsl`, nên
"xoá" một vùng damage rẻ hơn nhiều so với vẽ lại nền.

## 4. Damage rects

- `comp_damage(x,y,w,h)` ghi vào list tối đa 32 rect; vượt hoặc `comp_damage_all()` → full repaint.
- Mỗi frame: `comp_damage_reset()` → input + dựng surface → composite từng rect:

```
gfx_clip_set(rect)
comp_restore(rect)      wall → backbuffer
draw_layers()           shadow + blit cửa sổ, topbar, dock, cursor (đều bị clip)
gfx_clip_reset()
comp_present(rect)      backbuffer → VRAM
```

- Nhờ clip, cửa sổ nằm ngoài rect bị bỏ qua ở vòng lặp blit (kiểm tra giao rect trước).
- Con trỏ chuột là software sprite: mỗi lần di chuyển chỉ damage 2 hình chữ nhật
  (vị trí cũ + mới), nên frame idle gần như chỉ chạm vào vùng 26×32 px.

## 5. Window manager

`struct wm_window` giữ vị trí, z-order (thứ tự trong mảng `wins[]`), title, callback `content`,
và **hai surface**:

| surface | nội dung | dựng lại khi |
|---------|----------|--------------|
| `bg` | nền thật phía sau (wallpaper + các cửa sổ dưới) đã blur + chrome (title band, nút X, viền, stroke) | di chuyển, đổi z-order, focus/hover đổi |
| `surf` | `bg` + nội dung cửa sổ | nội dung invalidate hoặc cửa sổ có animation |

`content(w)` vẽ trong toạ độ cửa sổ (gốc là góc trên-trái, kể cả title bar), được gọi với
`gfx_target(surf)` và clip nội dung dưới title bar.

### Nền kính "thật"

`render_bg()`:

1. copy wallpaper theo đúng offset cửa sổ vào `bg`;
2. vẽ các cửa sổ **bên dưới** (shadow + blit bo góc) vào `bg` — nên kính nhìn thấy cả
   nội dung cửa sổ khác, không chỉ wallpaper;
3. snapshot `bg` sang scratch, rồi `gfx_glass_panel()` blur chính snapshot đó;
4. vẽ chrome: title band sáng, đường phân cách, title, nút X, stroke bo góc.

`gfx_glass_panel()`:

- downsample 4× (trung bình 4 tap mỗi ô);
- 2 lượt box blur ngang + dọc (dùng running sum, chi phí **O(w·h)** không phụ thuộc bán kính);
- tint màu `#06263B` (alpha 176/256) + sheen trắng mờ ở đỉnh, làm ở độ phân giải thấp;
- upsample bilinear vào đúng mask bo góc (mask được cache theo kích thước/bán kính).

Vì blur lấy từ nền thật, kéo cửa sổ kính lên trên cửa sổ khác sẽ thấy nội dung bên dưới
bị nhoè đi — xem `m3-drag.png`.

## 6. Input & z-order

- Click trong cửa sổ: raise lên trên, focus, cập nhật chrome của cửa sổ mất/được focus.
- Click vào title bar: bắt đầu drag; mỗi frame damage vùng cũ + mới, đánh dấu `bg_dirty`
  cho cửa sổ bị kéo **và** mọi cửa sổ nằm trên nó (nền của chúng đã đổi).
- Nút X: ẩn cửa sổ; dock icon vẫn còn để mở lại.
- Dock: hover phóng nhẹ icon, click để mở/ẩn/raise. Icon vẽ bằng primitive (không dùng ảnh).
- Topbar: đồng hồ đọc RTC qua CMOS, chỉ damage 100×30 px mỗi giây.
- Gõ phím: chỉ nhận khi Notes đang focus (tránh gõ lạc vào cửa sổ khác); caret nhấp nháy
  500 ms một lần.

## 7. Hiệu năng

Đo bằng `rdtsc` quanh `wm_frame()`, log serial 5 giây/lần:

```
perf: 12 fps frame=52676069 cyc px=180103
```

- `px` = số pixel thực sự present mỗi frame. Idle có cửa sổ Liquid animation ≈ 128k px
  (đúng bằng cửa sổ + bóng), không phải 786k px của màn hình.
- 12–15 fps ở trên là **QEMU TCG** (JIT phần mềm, chậm hơn CPU thật cả chục lần cho code
  nhiều phép tính màu). Mọi mốc trước đây cũng chỉ đạt 60 fps trong QEMU khi mỗi frame
  vẽ lượng pixel nhỏ; M3 vẽ thêm blur + blit alpha nên TCG tụt.
- Gate ≥55 fps vẫn phải đo trên VMware/máy thật (M4). Với CPU thật, 128k px/frame gồm
  3 lượt (restore memcpy + blit alpha + present) là rất nhẹ so với ngân sách 16.6 ms.
- Tối ưu đã áp dụng: blur running-sum (bản đầu O(w·r) chỉ đạt ~5 fps trong TCG, sau khi
  đổi sang running sum + rút gọn radius xuống `blur/4` ở hệ 4× thì lên 12–15 fps).

## 8. Lỗi đã gặp và cách sửa

- **Vệt con trỏ**: con trỏ được vẽ ở vị trí của frame trước nhưng damage lại tính theo vị trí
  mới, nên mỗi frame bỏ lại một con trỏ cũ. Sửa: cập nhật `cur_mx/cur_my` ngay đầu frame
  (trước khi composite), damage vị trí cũ lưu trong biến tạm.
- **Nội dung đè lên title bar**: callback `content()` nhận surface gồm cả title bar, nên mọi
  toạ độ y phải cộng `WM_TITLE_H` (macro `CY(y)` trong `demo_m3.c`).
- **Chữ trong cửa sổ bị "trong suốt"**: blit mask bo góc từng nhân alpha của pixel với coverage;
  surface cửa sổ là RGB đục nên chỉ được dùng coverage làm alpha.
- **Logo tràn mép**: brand gốc 340 px rộng hơn vùng nội dung 348 px sau khi trừ lề; sinh lại
  300×68 và dùng chung cho cả splash.

## 9. Hạn chế / bước tiếp (M4)

- Chưa resize cửa sổ, chưa animation mở/đóng (chỉ có fade splash và chuyển động nội dung).
- Blur là box blur 2 lượt trên bản downsample 4× — đủ mượt nhưng chưa phải refraction/edge
  highlight như "liquid glass" thật.
- Chưa có text input dùng chung: chỉ Notes nhận phím.
- Surface arena cố định 8 MiB, tối đa 8 cửa sổ 500×420; chưa thu hồi khi đóng cửa sổ.
- M4 sẽ đo lại trên VMware, nếu thiếu fps thì hướng tới: damage theo vùng nội dung thay vì
  cả cửa sổ, cache shadow thành sprite ARGB, và giảm số lượt blend mỗi pixel.
