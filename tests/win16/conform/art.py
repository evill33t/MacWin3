#!/usr/bin/env python3
"""Writes the little pictures that conform.rc includes. All of them are test patterns made here."""
import os, struct, sys

out = sys.argv[1]


def dib(w, h, bpp, colors, rows, double=0):
    """Header, colour table and bottom-up rows; rows are lists of pixel numbers from the top."""
    d = struct.pack('<IiiHHIIiiII', 40, w, h * (2 if double else 1), 1, bpp, 0, 0, 0, 0, 0, 0)
    for r, g, b in colors:
        d += bytes((b, g, r, 0))
    return d + b''.join(pack(r, bpp) for r in reversed(rows))


def pack(row, bpp):
    bits = ''.join(format(p, '0%db' % bpp) for p in row)
    bits += '0' * (-len(bits) % 32)
    return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))


def bmp(name, w, h, bpp, colors, rows):
    d = dib(w, h, bpp, colors, rows)
    off = 14 + 40 + 4 * len(colors)
    open(os.path.join(out, name), 'wb').write(b'BM' + struct.pack('<IHHI', 14 + len(d), 0, 0, off) + d)


VGA = [(0, 0, 0), (128, 0, 0), (0, 128, 0), (128, 128, 0), (0, 0, 128), (128, 0, 128), (0, 128, 128), (128, 128, 128),
       (192, 192, 192), (255, 0, 0), (0, 255, 0), (255, 255, 0), (0, 0, 255), (255, 0, 255), (0, 255, 255), (255, 255, 255)]
BW = [(0, 0, 0), (255, 255, 255)]

# 16 columns, one per colour, 4 rows; the last row is reversed.
bmp('COLORS.BMP', 16, 4, 4, VGA, [list(range(16))] * 3 + [list(range(15, -1, -1))])
# Monochrome: white with a black upper left quarter.
bmp('MONO.BMP', 8, 8, 1, BW, [[0 if x < 4 and y < 4 else 1 for x in range(8)] for y in range(8)])

# Icon: a red square of 16 x 16 in the middle, transparent around it.
inside = lambda x, y: 8 <= x < 24 and 8 <= y < 24
xor = [[9 if inside(x, y) else 0 for x in range(32)] for y in range(32)]
mask = [[0 if inside(x, y) else 1 for x in range(32)] for y in range(32)]
img = dib(32, 32, 4, VGA, xor, double=1) + b''.join(pack(r, 1) for r in reversed(mask))
open(os.path.join(out, 'SQUARE.ICO'), 'wb').write(
    struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', 32, 32, 16, 0, 0, 0, len(img), 22) + img)

# Cursor: a cross, hot spot in its centre (15, 16).
cross = [[1 if x == 15 or y == 16 else 0 for x in range(32)] for y in range(32)]
img = dib(32, 32, 1, BW, cross, double=1) + b''.join(pack([1] * 32, 1) for _ in range(32))
open(os.path.join(out, 'CROSS.CUR'), 'wb').write(
    struct.pack('<HHH', 0, 2, 1) + struct.pack('<BBBBHHII', 32, 32, 2, 0, 15, 16, len(img), 22) + img)
