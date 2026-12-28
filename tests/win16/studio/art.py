"""Draws the bitmaps of the sample: a strip of 8 tool pictures, an arrow and an icon."""
import struct, sys, os

def bmp(path, w, h, px, pal):
    """4 bit DIB file; px(x, y) gives a palette index, y counts from the top."""
    row = ((w * 4 + 31) // 32) * 4
    bits = bytearray()
    for y in reversed(range(h)):
        line = bytearray(row)
        for x in range(w):
            line[x // 2] |= px(x, y) << (0 if x & 1 else 4)
        bits += line
    hdr = struct.pack('<IiiHHIIiiII', 40, w, h, 1, 4, 0, len(bits), 0, 0, 0, 0)
    table = b''.join(bytes((b, g, r, 0)) for r, g, b in pal)
    off = 14 + 40 + len(table)
    with open(path, 'wb') as f:
        f.write(struct.pack('<2sIHHI', b'BM', off + len(bits), 0, 0, off) + hdr + table + bits)
    return hdr, table, bits

PAL = [(0, 0, 0), (128, 0, 0), (0, 128, 0), (128, 128, 0), (0, 0, 128), (128, 0, 128), (0, 128, 128), (192, 192, 192),
       (128, 128, 128), (255, 0, 0), (0, 255, 0), (255, 255, 0), (0, 0, 255), (255, 0, 255), (0, 255, 255), (255, 255, 255)]

def tool(n, x, y):
    cx, cy = x - 8, y - 8
    if n == 0: return 0 if (x in (3, 12) and 2 <= y <= 13) or (y in (2, 13) and 3 <= x <= 12) else 15 if 3 < x < 12 and 2 < y < 13 else 7
    if n == 1: return 0 if abs(cx) + abs(cy) == 6 else 11 if abs(cx) + abs(cy) < 6 else 7
    if n == 2: return 9 if cx * cx + cy * cy < 30 else 7
    if n == 3: return 12 if abs(x - y) < 2 and 1 < x < 14 else 7
    if n == 4: return 2 if abs(cx) < 2 or abs(cy) < 2 else 7
    if n == 5: return 13 if (x // 3 + y // 3) & 1 and 2 < x < 14 and 2 < y < 14 else 7
    if n == 6: return 4 if y > 13 - abs(cx) and y < 14 else 7
    return 0 if 25 < cx * cx + cy * cy < 45 else 7

out = sys.argv[1]
bmp(os.path.join(out, 'tools.bmp'), 128, 16, lambda x, y: tool(x // 16, x % 16, y), PAL)
bmp(os.path.join(out, 'arrow.bmp'), 11, 7, lambda x, y: 0 if abs(x - 5) <= 5 - y else 15, PAL)
hdr, table, bits = bmp(os.path.join(out, 'x.tmp'), 32, 32, lambda x, y: 0 if (x - 16) ** 2 + (y - 16) ** 2 > 225 else 9 + (x // 8 + y // 8) % 6, PAL)
mask = bytearray()
for y in reversed(range(32)):
    v = 0
    for x in range(32): v = v << 1 | ((x - 16) ** 2 + (y - 16) ** 2 > 225)
    mask += struct.pack('>I', v)
body = struct.pack('<IiiHHIIiiII', 40, 32, 64, 1, 4, 0, len(bits) + 128, 0, 0, 0, 0) + table + bits + mask
with open(os.path.join(out, 'studio.ico'), 'wb') as f:
    f.write(struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', 32, 32, 16, 0, 0, 0, len(body), 22) + body)
os.remove(os.path.join(out, 'x.tmp'))
