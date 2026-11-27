#!/usr/bin/env python3
"""Minimal PPM (P6) -> PNG converter. No dependencies (stdlib only)."""
import zlib, struct, sys

def ppm_to_png(src, dst):
    d = open(src, 'rb').read()
    assert d[:2] == b'P6', 'not a P6 PPM'
    i, vals = 2, []
    while len(vals) < 3:
        while d[i:i+1].isspace():
            i += 1
        if d[i:i+1] == b'#':
            while d[i:i+1] != b'\n':
                i += 1
            continue
        j = i
        while not d[i:i+1].isspace():
            i += 1
        vals.append(int(d[j:i]))
    w, h, _maxv = vals
    i += 1  # single whitespace after maxval
    pix = d[i:i + w * h * 3]
    assert len(pix) == w * h * 3, 'truncated pixel data'
    raw = b''.join(b'\x00' + pix[y*w*3:(y+1)*w*3] for y in range(h))

    def chunk(t, data):
        c = t + data
        return struct.pack('>I', len(data)) + c + struct.pack('>I', zlib.crc32(c))

    png = (b'\x89PNG\r\n\x1a\n'
           + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
           + chunk(b'IDAT', zlib.compress(raw, 6))
           + chunk(b'IEND', b''))
    open(dst, 'wb').write(png)
    print(f'OK {w}x{h} -> {dst}')

if __name__ == '__main__':
    ppm_to_png(sys.argv[1], sys.argv[2])
