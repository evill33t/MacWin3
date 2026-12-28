/* Bitmaps, device independent bitmaps, palettes, icons. */
#include "conform.h"
#include <string.h>

MODULE("bitmap.c")

#define RED RGB(255, 0, 0)
#define WHITE 0xFFFFFFL

static COLORREF aVga[16] = {
    RGB(0, 0, 0), RGB(128, 0, 0), RGB(0, 128, 0), RGB(128, 128, 0), RGB(0, 0, 128), RGB(128, 0, 128), RGB(0, 128, 128),
    RGB(128, 128, 128), RGB(192, 192, 192), RGB(255, 0, 0), RGB(0, 255, 0), RGB(255, 255, 0), RGB(0, 0, 255),
    RGB(255, 0, 255), RGB(0, 255, 255), RGB(255, 255, 255)};

static HDC MemDC(HBITMAP h, HBITMAP *old)
{
    HDC s = GetDC(NULL), m = CreateCompatibleDC(s);
    ReleaseDC(NULL, s);
    *old = SelectObject(m, h);
    return m;
}

void TestBitmaps(void)
{
    static BYTE bits[16] = {0xF0, 0, 0x0F, 0, 0xAA, 0, 0x55, 0, 0xFF, 0, 0, 0, 0x81, 0, 0x7E, 0};
    static BYTE back[16];
    HBITMAP h, old, c;
    BITMAP bm;
    HDC m, s;
    int i, bad;
    HICON icon;

    h = CreateBitmap(8, 8, 1, 1, bits);
    CHECK(h != NULL);
    EQ(GetObject(h, sizeof bm, &bm), sizeof bm);
    CHECK(bm.bmType == 0 && bm.bmWidth == 8 && bm.bmHeight == 8 && bm.bmWidthBytes == 2 && bm.bmPlanes == 1 && bm.bmBitsPixel == 1);
    EQ(GetBitmapBits(h, 16L, back), 16L);
    for (i = bad = 0; i < 16; i += 2) bad += back[i] != bits[i];
    EQ(bad, 0);
    EQ(SetBitmapDimension(h, 30, 40), 0L);
    EQ(GetBitmapDimension(h), MAKELONG(30, 40));
    m = MemDC(h, &old);
    EQ(GetPixel(m, 0, 0), WHITE);
    EQ(GetPixel(m, 4, 0), 0L);
    EQ(GetPixel(m, 7, 6), WHITE);
    SetPixel(m, 4, 0, WHITE);
    SetPixel(m, 0, 0, RGB(10, 10, 10));                      /* dark colours become black */
    SelectObject(m, old);
    GetBitmapBits(h, 16L, back);
    EQ(back[0], 0x78);
    EQ(SetBitmapBits(h, 2L, bits + 8), 2L);
    GetBitmapBits(h, 16L, back);
    CHECK(back[0] == 0xFF && back[2] == 0x0F);
    DeleteObject(h);
    EQ(GetObject(h, sizeof bm, &bm), 0);

    h = CreateBitmap(17, 3, 1, 1, NULL);
    GetObject(h, sizeof bm, &bm);
    EQ(bm.bmWidthBytes, 4);                                  /* rows end on words */
    DeleteObject(h);
    bm.bmWidth = 5;
    bm.bmHeight = 5;
    bm.bmWidthBytes = 2;
    bm.bmBits = NULL;
    h = CreateBitmapIndirect(&bm);
    CHECK(h != NULL);
    DeleteObject(h);

    s = GetDC(NULL);
    h = CreateCompatibleBitmap(s, 10, 6);
    GetObject(h, sizeof bm, &bm);
    EQ(bm.bmPlanes * bm.bmBitsPixel, GetDeviceCaps(s, PLANES) * GetDeviceCaps(s, BITSPIXEL));
    c = CreateDiscardableBitmap(s, 10, 6);
    CHECK(c != NULL);
    DeleteObject(c);
    m = CreateCompatibleDC(s);
    c = CreateCompatibleBitmap(m, 10, 6);                    /* a fresh memory DC is monochrome */
    GetObject(c, sizeof bm, &bm);
    EQ(bm.bmBitsPixel, 1);
    DeleteObject(c);
    DeleteDC(m);
    DeleteObject(h);
    ReleaseDC(NULL, s);

    h = LoadBitmap(ghInst, "COLORS");
    CHECK(h != NULL);
    GetObject(h, sizeof bm, &bm);
    CHECK(bm.bmWidth == 16 && bm.bmHeight == 4);
    m = MemDC(h, &old);
    for (i = bad = 0; i < 16; i++) bad += GetPixel(m, i, 0) != aVga[i] || GetPixel(m, i, 3) != aVga[15 - i];
    EQ(bad, 0);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(h);
    h = LoadBitmap(ghInst, "MONO");
    GetObject(h, sizeof bm, &bm);
    CHECK(bm.bmWidth == 8 && bm.bmBitsPixel * bm.bmPlanes == 1);          /* black and white stays monochrome */
    m = MemDC(h, &old);
    CHECK(GetPixel(m, 0, 0) == 0L && GetPixel(m, 4, 0) == WHITE && GetPixel(m, 0, 4) == WHITE);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(h);

    /* Icons and cursors. */
    icon = LoadIcon(ghInst, "SQUARE");
    CHECK(icon != NULL);
    CHECK(LoadIcon(ghInst, "SQUARE") == icon);               /* shared */
    s = GetDC(NULL);
    h = CreateCompatibleBitmap(s, 40, 40);
    ReleaseDC(NULL, s);
    m = MemDC(h, &old);
    PatBlt(m, 0, 0, 40, 40, WHITENESS);
    CHECK(DrawIcon(m, 2, 2, icon));
    EQ(GetPixel(m, 20, 20), RED);
    EQ(GetPixel(m, 10, 10), RED);
    EQ(GetPixel(m, 9, 9), WHITE);
    EQ(GetPixel(m, 25, 25), RED);
    EQ(GetPixel(m, 26, 26), WHITE);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(h);
    CHECK(LoadCursor(ghInst, "CROSS") != NULL);
    {
        static BYTE and1[128], xor1[128];
        HICON made;
        HCURSOR cur;
        _fmemset(and1, 0xFF, sizeof and1);
        made = CreateIcon(ghInst, 32, 32, 1, 1, and1, xor1);
        CHECK(made != NULL);
        CHECK(DestroyIcon(made));
        cur = CreateCursor(ghInst, 3, 4, 32, 32, and1, xor1);
        CHECK(cur != NULL);
        CHECK(DestroyCursor(cur));
        made = CopyIcon(ghInst, icon);
        CHECK(made != NULL && made != icon);
        DestroyIcon(made);
    }
}

/* ---- DIBs --------------------------------------------------------------------------------------------- */
typedef struct { BITMAPINFOHEADER h; RGBQUAD c[256]; } INFO;
static INFO in, out;
static BYTE src[16 * 16 * 3 + 64], dst[16 * 16 * 3 + 64];

static int Stride(int w, int bpp) { return (w * bpp + 31) / 32 * 4; }

static void Head(INFO *p, int w, int h, int bpp)
{
    memset(p, 0, sizeof *p);
    p->h.biSize = sizeof(BITMAPINFOHEADER);
    p->h.biWidth = w;
    p->h.biHeight = h;
    p->h.biPlanes = 1;
    p->h.biBitCount = bpp;
}

static void Quad(RGBQUAD *q, COLORREF c)
{
    q->rgbRed = GetRValue(c);
    q->rgbGreen = GetGValue(c);
    q->rgbBlue = GetBValue(c);
    q->rgbReserved = 0;
}

static int Index(BYTE *row, int x, int bpp)
{
    int v = row[bpp == 8 ? x : x / 2];
    return bpp == 8 ? v : x & 1 ? v & 15 : v >> 4;
}

/* Bits in, bits out, in every depth, with a pattern that uses the 16 standard colours. */
static void RoundTrip(int bpp)
{
    HDC dc = GetDC(NULL);
    HBITMAP h, old;
    HDC m;
    int x, y, i, st = Stride(16, bpp), colors = bpp <= 8 ? 1 << bpp : 0, bad;
    BYTE *row;

    Head(&in, 16, 16, bpp);
    for (i = 0; i < colors; i++)
        Quad(&in.c[i], bpp == 1 ? (i ? RED : RGB(0, 0, 128)) : i < 16 ? aVga[i] : RGB(i, 255 - i, i / 2));
    for (y = 0; y < 16; y++) {
        row = src + y * st;
        memset(row, 0, st);
        for (x = 0; x < 16; x++) {
            int v = bpp == 8 ? y * 16 + x : (x + y) & (bpp == 1 ? 1 : 15);
            if (bpp == 1) row[x / 8] |= v << (7 - x % 8);
            else if (bpp == 4) row[x / 2] |= x & 1 ? v : v << 4;
            else if (bpp == 8) row[x] = (BYTE)v;
            else { row[x * 3] = GetBValue(aVga[v]); row[x * 3 + 1] = GetGValue(aVga[v]); row[x * 3 + 2] = GetRValue(aVga[v]); }
        }
    }
    h = CreateDIBitmap(dc, &in.h, CBM_INIT, src, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS);
    CHECK(h != NULL);
    m = MemDC(h, &old);
    if (bpp == 4) {
        EQ(GetPixel(m, 0, 15), aVga[0]);                     /* the first row in memory is the lowest */
        EQ(GetPixel(m, 9, 15), aVga[9]);
        EQ(GetPixel(m, 0, 14), aVga[1]);
    } else if (bpp == 1) {
        EQ(GetPixel(m, 1, 15), RED);
        EQ(GetPixel(m, 0, 15), RGB(0, 0, 128));
    } else if (bpp == 24) {
        EQ(GetPixel(m, 9, 15), RED);
    }
    SelectObject(m, old);
    DeleteDC(m);

    Head(&out, 16, 16, bpp);
    EQ(GetDIBits(dc, h, 0, 16, NULL, (BITMAPINFO FAR *)&out, DIB_RGB_COLORS), 16);
    CHECK(out.h.biSizeImage == (DWORD)st * 16 || out.h.biSizeImage == 0L);
    Head(&out, 16, 16, bpp);
    memset(dst, 0xEE, sizeof dst);
    EQ(GetDIBits(dc, h, 0, 16, dst, (BITMAPINFO FAR *)&out, DIB_RGB_COLORS), 16);
    CHECK(dst[st * 16] == 0xEE);                             /* not a byte too much */
    /* The table may have another order: compare colours. For 1 bit the colours are not known to survive. */
    if (bpp != 1) {
        for (y = bad = 0; y < 16; y++) for (x = 0; x < 16; x++) {
            BYTE *p = src + y * st, *q = dst + y * st;
            RGBQUAD a, b;
            if (bpp == 24) { if (memcmp(p + 3 * x, q + 3 * x, 3)) bad++; continue; }
            a = in.c[Index(p, x, bpp)];
            b = out.c[Index(q, x, bpp)];
            /* 8 bits: the driver chooses the table, so only the 16 standard colours must come back. */
            if ((bpp == 4 || p[x] < 16) && (a.rgbRed != b.rgbRed || a.rgbGreen != b.rgbGreen || a.rgbBlue != b.rgbBlue)) bad++;
        }
        EQ(bad, 0);
    }
    /* A part: three rows from the fifth one from below. */
    Head(&out, 16, 16, 24);
    memset(dst, 0xEE, sizeof dst);
    EQ(GetDIBits(dc, h, 5, 3, dst, (BITMAPINFO FAR *)&out, DIB_RGB_COLORS), 3);
    CHECK(dst[Stride(16, 24) * 3] == 0xEE);
    if (bpp == 24) CHECK(memcmp(dst, src + 5 * st, 48) == 0);
    DeleteObject(h);
    ReleaseDC(NULL, dc);
}

void TestDibs(void)
{
    HDC dc, m;
    HBITMAP h, old;
    int i, bad;
    static BYTE rle8[] = {3, 1,  0, 3, 2, 3, 4, 0,  0, 0,          /* 1 1 1 2 3 4, end of line */
                          0, 2, 2, 1,  2, 5,  0, 1};               /* move 2 right, 1 up; 5 5; end */
    static BYTE rle4[] = {5, 0x12,  0, 0,  0, 5, 0x34, 0x56, 0x70, 0,  0, 1};    /* 1 2 1 2 1; 3 4 5 6 7 */
    struct { BITMAPCOREHEADER h; RGBTRIPLE c[2]; } core;
    static struct { BITMAPINFOHEADER h; WORD i[16]; } pal;
    static struct { WORD v, n; PALETTEENTRY e[16]; } lp;
    HPALETTE hp, hpOld;

    RoundTrip(1);
    RoundTrip(4);
    RoundTrip(8);
    RoundTrip(24);

    dc = GetDC(NULL);
    h = CreateCompatibleBitmap(dc, 40, 40);
    m = MemDC(h, &old);
    PatBlt(m, 0, 0, 40, 40, WHITENESS);
    RoundTrip(4);                                            /* leaves its pattern in "in" and "src" */
    EQ(SetDIBitsToDevice(m, 10, 12, 16, 16, 0, 0, 0, 16, src, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS), 16);
    EQ(GetPixel(m, 10, 27), aVga[0]);
    EQ(GetPixel(m, 11, 27), aVga[1]);
    EQ(GetPixel(m, 19, 27), aVga[9]);
    EQ(GetPixel(m, 9, 27), WHITE);
    EQ(GetPixel(m, 26, 27), WHITE);
    PatBlt(m, 0, 0, 40, 40, WHITENESS);
    EQ(StretchDIBits(m, 0, 0, 32, 32, 0, 0, 16, 16, src, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS, SRCCOPY), 16);
    CHECK(GetPixel(m, 0, 31) == aVga[0] && GetPixel(m, 18, 31) == aVga[9] && GetPixel(m, 19, 30) == aVga[9]);
    EQ(StretchDIBits(m, 0, 0, 4, 1, 8, 0, 4, 1, src, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS, SRCCOPY) > 0, 1);
    EQ(GetPixel(m, 1, 0), aVga[9]);                          /* the source counts from the lower left corner */
    SelectObject(m, old);
    in.h.biHeight = 40;                                      /* the rows 24 to 39 from below, of 40 */
    EQ(SetDIBits(dc, h, 24, 16, src, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS), 16);
    SelectObject(m, h);
    CHECK(GetPixel(m, 0, 15) == aVga[0] && GetPixel(m, 9, 15) == aVga[9]);

    /* Run length encoding. */
    Head(&in, 6, 2, 8);
    in.h.biCompression = BI_RLE8;
    in.h.biSizeImage = sizeof rle8;
    for (i = 0; i < 16; i++) Quad(&in.c[i], aVga[i]);
    in.h.biClrUsed = 16;
    PatBlt(m, 0, 0, 40, 40, WHITENESS);
    EQ(SetDIBitsToDevice(m, 0, 0, 6, 2, 0, 0, 0, 2, rle8, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS), 2);
    CHECK(GetPixel(m, 0, 1) == aVga[1] && GetPixel(m, 2, 1) == aVga[1] && GetPixel(m, 3, 1) == aVga[2] && GetPixel(m, 5, 1) == aVga[4]);
    Head(&in, 5, 2, 4);
    in.h.biCompression = BI_RLE4;
    in.h.biSizeImage = sizeof rle4;
    for (i = 0; i < 16; i++) Quad(&in.c[i], aVga[i]);
    SetDIBitsToDevice(m, 0, 0, 5, 2, 0, 0, 0, 2, rle4, (BITMAPINFO FAR *)&in, DIB_RGB_COLORS);
    CHECK(GetPixel(m, 0, 1) == aVga[1] && GetPixel(m, 1, 1) == aVga[2] && GetPixel(m, 4, 1) == aVga[1]);
    CHECK(GetPixel(m, 0, 0) == aVga[3] && GetPixel(m, 4, 0) == aVga[7]);

    /* The header of OS/2 1.x. */
    core.h.bcSize = sizeof core.h;
    core.h.bcWidth = 8;
    core.h.bcHeight = 1;
    core.h.bcPlanes = 1;
    core.h.bcBitCount = 1;
    core.c[0].rgbtRed = 255; core.c[0].rgbtGreen = 0; core.c[0].rgbtBlue = 0;
    core.c[1].rgbtRed = 0; core.c[1].rgbtGreen = 0; core.c[1].rgbtBlue = 255;
    src[0] = 0x7F;
    SetDIBitsToDevice(m, 0, 0, 8, 1, 0, 0, 0, 1, src, (BITMAPINFO FAR *)&core, DIB_RGB_COLORS);
    CHECK(GetPixel(m, 0, 0) == RED && GetPixel(m, 1, 0) == RGB(0, 0, 255));

    /* Colours from the palette of the DC. */
    lp.v = 0x300;
    lp.n = 16;
    for (i = 0; i < 16; i++) {
        lp.e[i].peRed = GetRValue(aVga[i]); lp.e[i].peGreen = GetGValue(aVga[i]); lp.e[i].peBlue = GetBValue(aVga[i]);
        lp.e[i].peFlags = 0;
        pal.i[i] = 15 - i;                                   /* the table holds indices */
    }
    hp = CreatePalette((LOGPALETTE FAR *)&lp);
    hpOld = SelectPalette(m, hp, FALSE);
    RealizePalette(m);
    Head(&in, 4, 1, 4);
    pal.h = in.h;
    src[0] = 0x06; src[1] = 0x9F;
    SetDIBitsToDevice(m, 0, 0, 4, 1, 0, 0, 0, 1, src, (BITMAPINFO FAR *)&pal, DIB_PAL_COLORS);
    for (i = bad = 0; i < 4; i++) { static BYTE v[4] = {0, 6, 9, 15}; bad += GetPixel(m, i, 0) != aVga[15 - v[i]]; }
    EQ(bad, 0);
    SelectPalette(m, hpOld, FALSE);
    DeleteObject(hp);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(h);
    ReleaseDC(NULL, dc);
}

void TestPalette(void)
{
    static struct { WORD v, n; PALETTEENTRY e[8]; } lp;
    static PALETTEENTRY pe[8];
    HPALETTE h;
    WORD n;
    HDC dc;
    int i;

    lp.v = 0x300;
    lp.n = 4;
    lp.e[0].peRed = 10;
    lp.e[1].peGreen = 200;
    lp.e[2].peBlue = 200;
    lp.e[3].peRed = lp.e[3].peGreen = lp.e[3].peBlue = 255;
    h = CreatePalette((LOGPALETTE FAR *)&lp);
    CHECK(h != NULL);
    EQ(GetObject(h, sizeof n, &n), sizeof n);
    EQ(n, 4);
    EQ(GetPaletteEntries(h, 1, 2, pe), 2);
    CHECK(pe[0].peGreen == 200 && pe[1].peBlue == 200);
    EQ(GetNearestPaletteIndex(h, RGB(240, 250, 250)), 3);
    EQ(GetNearestPaletteIndex(h, RGB(5, 5, 190)), 2);
    EQ(GetNearestPaletteIndex(h, RGB(0, 0, 0)), 0);
    pe[0].peRed = 99;
    pe[0].peGreen = pe[0].peBlue = 0;
    EQ(SetPaletteEntries(h, 0, 1, pe), 1);
    GetPaletteEntries(h, 0, 1, pe + 4);
    EQ(pe[4].peRed, 99);
    CHECK(ResizePalette(h, 6));
    GetObject(h, sizeof n, &n);
    EQ(n, 6);
    dc = GetDC(ghMain);
    SelectPalette(dc, h, FALSE);
    i = RealizePalette(dc);
    CHECK(i >= 0);
    EQ(GetNearestColor(dc, RED), RED);
    CHECK(GetNearestColor(dc, PALETTEINDEX(1)) == RGB(0, 200, 0) || !(GetDeviceCaps(dc, RASTERCAPS) & RC_PALETTE));
    SelectPalette(dc, GetStockObject(DEFAULT_PALETTE), FALSE);
    ReleaseDC(ghMain, dc);
    CHECK(DeleteObject(h));
    EQ(GetPaletteEntries(GetStockObject(DEFAULT_PALETTE), 0, 0, NULL), 20);
}
