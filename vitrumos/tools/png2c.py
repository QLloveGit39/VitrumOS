#!/usr/bin/env python3
"""
png2c.py - convert a PNG into a C header with a 0xAARRGGBB sprite table.

Usage:
    python3 tools/png2c.py assets/brand.png kernel/brand.h BRAND 420 [pad]

- decodes 8-bit PNG (grey/RGB/palette/RGBA, no interlace) with zlib + PNG filters
- crops to the visible (alpha > 8) bounding box, plus `pad` transparent pixels
- area-average downscale, done in premultiplied space so edges stay clean
"""
import struct
import sys
import zlib


def paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode(path):
    d = open(path, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', 'not a PNG'
    p = 8
    idat = b''
    plte = None
    trns = None
    while p < len(d):
        ln = struct.unpack('>I', d[p:p + 4])[0]
        typ = d[p + 4:p + 8]
        data = d[p + 8:p + 8 + ln]
        if typ == b'IHDR':
            w, h, bd, ct, cm, fl, il = struct.unpack('>IIBBBBB', data)
            assert bd == 8 and il == 0, 'need 8-bit non-interlaced PNG'
        elif typ == b'PLTE':
            plte = data
        elif typ == b'tRNS':
            trns = data
        elif typ == b'IDAT':
            idat += data
        elif typ == b'IEND':
            break
        p += 12 + ln

    nch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    raw = zlib.decompress(idat)
    stride = w * nch
    out = bytearray(stride * h)
    prev = bytearray(stride)
    pos = 0
    for y in range(h):
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if ft == 1:
            for i in range(nch, stride):
                line[i] = (line[i] + line[i - nch]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                a = line[i - nch] if i >= nch else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                a = line[i - nch] if i >= nch else 0
                c = prev[i - nch] if i >= nch else 0
                line[i] = (line[i] + paeth(a, prev[i], c)) & 0xFF
        out[y * stride:(y + 1) * stride] = line
        prev = line

    # -> RGBA rows as python lists (only what we need)
    rgba = []
    for y in range(h):
        row = []
        base = y * stride
        for x in range(w):
            i = base + x * nch
            if ct == 6:
                r, g, b, a = out[i], out[i + 1], out[i + 2], out[i + 3]
            elif ct == 2:
                r, g, b, a = out[i], out[i + 1], out[i + 2], 255
            elif ct == 0:
                r = g = b = out[i]
                a = 255
            elif ct == 4:
                r = g = b = out[i]
                a = out[i + 1]
            else:  # palette
                idx = out[i]
                r, g, b = plte[idx * 3], plte[idx * 3 + 1], plte[idx * 3 + 2]
                a = trns[idx] if trns is not None and idx < len(trns) else 255
            row.append((r, g, b, a))
        rgba.append(row)
    return w, h, rgba


def key_black_background(w, h, rgba, thr=26):
    """Opaque image with a black backdrop: turn the *border-connected* black
    region into transparency (flood fill), so black lettering inside the logo
    shape stays opaque. Returns a new rgba list."""
    near = bytearray(w * h)
    for y in range(h):
        row = rgba[y]
        base = y * w
        for x in range(w):
            r, g, b, a = row[x]
            if a == 0 or (r <= thr and g <= thr and b <= thr):
                near[base + x] = 1

    seen = bytearray(w * h)
    stack = []
    for x in range(w):
        if near[x]:
            stack.append(x)
        if near[(h - 1) * w + x]:
            stack.append((h - 1) * w + x)
    for y in range(h):
        if near[y * w]:
            stack.append(y * w)
        if near[y * w + w - 1]:
            stack.append(y * w + w - 1)

    while stack:
        i = stack.pop()
        if seen[i]:
            continue
        seen[i] = 1
        x = i % w
        for j in (i - 1, i + 1, i - w, i + w):
            if j < 0 or j >= w * h or seen[j] or not near[j]:
                continue
            if (j == i - 1 and x == 0) or (j == i + 1 and x == w - 1):
                continue
            stack.append(j)

    out = []
    for y in range(h):
        row = []
        base = y * w
        for x in range(w):
            r, g, b, a = rgba[y][x]
            row.append((r, g, b, 0 if seen[base + x] else a))
        out.append(row)
    return out


def bbox(w, h, rgba, thr=8):
    x0, y0, x1, y1 = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            if rgba[y][x][3] > thr:
                if x < x0:
                    x0 = x
                if x > x1:
                    x1 = x
                if y < y0:
                    y0 = y
                if y > y1:
                    y1 = y
    if x1 < 0:
        return 0, 0, w, h
    return x0, y0, x1 + 1, y1 + 1


def resize(rgba, x0, y0, cw, ch, tw, th):
    """area-average crop -> tw x th, premultiplied accumulation"""
    out = []
    sx = cw / tw
    sy = ch / th
    for ty in range(th):
        y_a = ty * sy
        y_b = y_a + sy
        iy0, iy1 = min(int(y_a), ch - 1), min(ch, int(y_b + 0.9999))
        iy1 = max(iy0 + 1, iy1)
        row = []
        for tx in range(tw):
            x_a = tx * sx
            x_b = x_a + sx
            ix0, ix1 = min(int(x_a), cw - 1), min(cw, int(x_b + 0.9999))
            ix1 = max(ix0 + 1, ix1)
            sr = sg = sb = sa = 0.0
            n = 0
            for yy in range(iy0, iy1):
                line = rgba[y0 + yy]
                for xx in range(ix0, ix1):
                    r, g, b, a = line[x0 + xx]
                    f = a / 255.0
                    sr += r * f
                    sg += g * f
                    sb += b * f
                    sa += a
                    n += 1
            if n == 0:
                row.append((0, 0, 0, 0))
                continue
            sa /= n
            if sa < 0.5:
                row.append((0, 0, 0, 0))
            else:
                f = sa / 255.0
                row.append((int(sr / n / f + 0.5), int(sg / n / f + 0.5),
                            int(sb / n / f + 0.5), int(sa + 0.5)))
        out.append(row)
    return out


def main():
    if len(sys.argv) < 5:
        print(__doc__)
        return 1
    src, dst, name = sys.argv[1], sys.argv[2], sys.argv[3]
    tw = int(sys.argv[4])
    pad = int(sys.argv[5]) if len(sys.argv) > 5 else 4

    w, h, rgba = decode(src)
    print('png %dx%d' % (w, h))
    opaque = all(rgba[y][x][3] == 255 for y in range(0, h, 16) for x in range(0, w, 16))
    if opaque:
        print('opaque image: keying black background (border flood fill)')
        rgba = key_black_background(w, h, rgba)
    x0, y0, x1, y1 = bbox(w, h, rgba)
    print('content bbox %d,%d %dx%d' % (x0, y0, x1 - x0, y1 - y0))

    x0 = max(0, x0 - pad)
    y0 = max(0, y0 - pad)
    x1 = min(w, x1 + pad)
    y1 = min(h, y1 + pad)
    cw, ch = x1 - x0, y1 - y0
    th = max(1, int(round(ch * tw / cw)))
    img = resize(rgba, x0, y0, cw, ch, tw, th)
    print('out %dx%d' % (tw, th))

    lines = []
    lines.append('/* generated by tools/png2c.py from %s - do not edit */\n' % src.replace('\\', '/'))
    lines.append('#pragma once\n#include <stdint.h>\n\n')
    lines.append('#define %s_W %du\n' % (name, tw))
    lines.append('#define %s_H %du\n\n' % (name, th))
    lines.append('static const uint32_t %s_pix[%s_W * %s_H] = {\n' % (name, name, name))
    for row in img:
        vals = []
        for r, g, b, a in row:
            vals.append('0x%08X' % ((a << 24) | (r << 16) | (g << 8) | b))
        lines.append('    ' + ','.join(vals) + ',\n')
    lines.append('};\n')
    open(dst, 'w', newline='\n').write(''.join(lines))
    print('wrote %s (%.1f KB)' % (dst, sum(len(s) for s in lines) / 1024.0))
    return 0


if __name__ == '__main__':
    sys.exit(main())
