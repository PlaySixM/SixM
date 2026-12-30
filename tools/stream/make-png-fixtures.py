"""Writes the PNG fixtures of tests/stream_tests.cpp (tests/fixtures/stream) with Python's own zlib, so the SixM PNG
decoder is checked against an independent encoder. Usage: py -I tools/stream/make-png-fixtures.py tests/fixtures/stream
"""
import zlib, struct, sys, os
out = sys.argv[1]
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
def png(w, h, depth, colour, rows, extra=b'', interlace=0, level=9):
    raw = b''.join(b'\x00' + r for r in rows) if not isinstance(rows, bytes) else rows
    ihdr = struct.pack('>IIBBBBB', w, h, depth, colour, 0, 0, interlace)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + extra + chunk(b'IDAT', zlib.compress(raw, level)) + chunk(b'IEND', b'')
# 1) RGBA 37x23 gradient, dynamic huffman, with varied filters
w, h = 37, 23
rows = []
for y in range(h):
    r = bytearray()
    for x in range(w):
        r += bytes([(x * 7) & 255, (y * 11) & 255, (x * y) & 255, 255 - x])
    rows.append(bytes(r))
open(os.path.join(out, 'rgba-37x23.png'), 'wb').write(png(w, h, 8, 6, rows))
# expected raw rgba for comparison
open(os.path.join(out, 'rgba-37x23.rgba'), 'wb').write(b''.join(rows))
# 1b) same image, every row with a different filter (Sub/Up/Avg/Paeth), computed here
def paeth(a, b, c):
    p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else (b if pb <= pc else c)
raw = bytearray(); prev = bytes(w * 4)
for y, r in enumerate(rows):
    f = y % 5; bpp = 4; o = bytearray()
    for i in range(len(r)):
        a = r[i - bpp] if i >= bpp else 0; b = prev[i]; c = prev[i - bpp] if i >= bpp else 0
        o.append((r[i] - [0, a, b, (a + b) // 2, paeth(a, b, c)][f]) & 255)
    raw += bytes([f]) + o; prev = r
open(os.path.join(out, 'rgba-filters.png'), 'wb').write(png(w, h, 8, 6, bytes(raw)))
# 2) palette 4-bit 10x3 with tRNS
pal = bytes([255,0,0, 0,255,0, 0,0,255, 255,255,255])
rows = [bytes([0x01, 0x23, 0x01, 0x23, 0x00]) for _ in range(3)]
open(os.path.join(out, 'palette-10x3.png'), 'wb').write(png(10, 3, 4, 3, rows, chunk(b'PLTE', pal) + chunk(b'tRNS', bytes([255, 128]))))
# 3) grey 16-bit 4x2
rows = [struct.pack('>4H', 0, 0x8000, 0xffff, 0x1234) for _ in range(2)]
open(os.path.join(out, 'grey16-4x2.png'), 'wb').write(png(4, 2, 16, 0, rows))
# 4) interlaced (refused)
rows = [bytes([1, 2, 3, 255]) * 4 for _ in range(4)]
open(os.path.join(out, 'interlaced.png'), 'wb').write(png(4, 4, 8, 6, rows, interlace=1))
# 5) large-ish 512x512 RGB with noise-like pattern (exercises long matches and distances)
import random
random.seed(7)
w = h = 96
rows = []
for y in range(h):
    rows.append(bytes(((x ^ y) * 3 + random.randrange(4)) & 255 for x in range(w * 3)))
open(os.path.join(out, 'rgb-96.png'), 'wb').write(png(w, h, 8, 2, rows, level=6))
import hashlib
open(os.path.join(out, 'rgb-96.sha256'), 'w').write(hashlib.sha256(b''.join(r[i:i+3] + b'\xff' for r in rows for i in range(0, len(r), 3))).hexdigest() + '\n')
print('ok')
