/* Device context state, mapping, raster operations, shapes, regions, objects. */
#include "conform.h"
#include <string.h>

MODULE("gdi.c")

#define RED RGB(255, 0, 0)
#define BLUE RGB(0, 0, 255)
#define WHITE 0xFFFFFFL

static HDC dc;                              /* 100 x 100 pixels in memory, as many colours as the screen has */
static HBITMAP bm, bmOld;

static void Open(void)
{
    HDC s = GetDC(NULL);
    dc = CreateCompatibleDC(s);
    bm = CreateCompatibleBitmap(s, 100, 100);
    ReleaseDC(NULL, s);
    bmOld = SelectObject(dc, bm);
    PatBlt(dc, 0, 0, 100, 100, WHITENESS);
}
static void Close(void)
{
    SelectObject(dc, bmOld);
    DeleteDC(dc);
    DeleteObject(bm);
}
static void Clear(void) { PatBlt(dc, 0, 0, 100, 100, WHITENESS); }
static LONG Px(int x, int y) { return (LONG)GetPixel(dc, x, y); }

/* Pixels that are not white in a rectangle, and the box around them. */
static int nInk;
static RECT rInk;
static void Ink(int l, int t, int r, int b)
{
    int x, y;
    nInk = 0;
    SetRect(&rInk, 1000, 1000, -1, -1);
    for (y = t; y < b; y++) for (x = l; x < r; x++) if (GetPixel(dc, x, y) != WHITE) {
        nInk++;
        rInk.left = min(rInk.left, x);
        rInk.top = min(rInk.top, y);
        rInk.right = max(rInk.right, x + 1);
        rInk.bottom = max(rInk.bottom, y + 1);
    }
}

void TestDcState(void)
{
    HDC mem, ic;
    HPEN pen, old;
    HBRUSH br;
    BITMAP bi;
    HBITMAP hb;

    Open();
    EQ(SetTextColor(dc, RED), 0L);
    EQ(SetTextColor(dc, 0L), RED);
    EQ(SetBkColor(dc, BLUE), WHITE);
    EQ(GetBkColor(dc), BLUE);
    EQ(SetBkMode(dc, TRANSPARENT), OPAQUE);
    EQ(SetROP2(dc, R2_XORPEN), R2_COPYPEN);
    EQ(SetROP2(dc, R2_COPYPEN), R2_XORPEN);
    EQ(SetPolyFillMode(dc, WINDING), ALTERNATE);
    EQ(SetStretchBltMode(dc, COLORONCOLOR), BLACKONWHITE);
    EQ(SetTextAlign(dc, TA_CENTER | TA_BASELINE), 0);
    EQ(GetTextAlign(dc), TA_CENTER | TA_BASELINE);
    EQ(SetTextCharacterExtra(dc, 3), 0);
    EQ(GetTextCharacterExtra(dc), 3);
    EQ(SetBrushOrg(dc, 1, 2), 0L);
    EQ(GetBrushOrg(dc), MAKELONG(1, 2));
    EQ(MoveTo(dc, 5, 6), 0L);
    EQ(MoveTo(dc, 7, 8), MAKELONG(5, 6));
    CHECK(LineTo(dc, 20, 8));
    EQ(GetCurrentPosition(dc), MAKELONG(20, 8));

    pen = CreatePen(PS_SOLID, 1, RED);
    old = SelectObject(dc, pen);
    CHECK(old == GetStockObject(BLACK_PEN));
    CHECK(SelectObject(dc, old) == pen);
    CHECK(DeleteObject(pen));
    CHECK(SelectObject(dc, pen) == NULL);                    /* gone */
    CHECK(SelectObject(dc, NULL) == NULL);
    br = CreateSolidBrush(BLUE);
    CHECK(SelectObject(dc, br) == GetStockObject(WHITE_BRUSH));
    CHECK(SelectObject(dc, GetStockObject(WHITE_BRUSH)) == br);
    CHECK(SelectObject(dc, GetStockObject(HOLLOW_BRUSH)) == GetStockObject(WHITE_BRUSH));
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    DeleteObject(br);

    /* A new memory DC holds one monochrome pixel. */
    mem = CreateCompatibleDC(NULL);
    CHECK(mem != NULL);
    hb = SelectObject(mem, bmOld);
    CHECK(hb != NULL);
    SelectObject(mem, hb);
    GetObject(hb, sizeof bi, &bi);
    CHECK(bi.bmWidth == 1 && bi.bmHeight == 1 && bi.bmPlanes == 1 && bi.bmBitsPixel == 1);
    CHECK(SelectObject(mem, bm) == NULL);                    /* a bitmap can only be in one DC */
    CHECK(DeleteDC(mem));
    CHECK(!DeleteDC(mem));
    EQ(GetDeviceCaps(mem, HORZRES), 0);

    ic = CreateIC("DISPLAY", NULL, NULL, NULL);
    CHECK(ic != NULL);
    EQ(GetDeviceCaps(ic, HORZRES), GetSystemMetrics(SM_CXSCREEN));
    CHECK(GetDeviceCaps(ic, LOGPIXELSX) == 96 && GetDeviceCaps(ic, LOGPIXELSY) == 96);
    CHECK(GetDeviceCaps(ic, HORZSIZE) > 100);
    DeleteDC(ic);
    ic = CreateDC("DISPLAY", NULL, NULL, NULL);
    CHECK(ic != NULL);
    DeleteDC(ic);
    Close();
}

/* ---- mapping --------------------------------------------------------------------------------------------- */
static POINT ToDevice(int x, int y)
{
    POINT p;
    p.x = x;
    p.y = y;
    LPtoDP(dc, &p, 1);
    return p;
}

void TestMapping(void)
{
    POINT p;
    RECT r;
    int id;
    DWORD ext;

    Open();
    EQ(SetMapMode(dc, MM_LOENGLISH), MM_TEXT);
    p = ToDevice(100, 100);                                  /* one inch, y goes up */
    NEAR_(p.x, 96, 1);
    NEAR_(p.y, -96, 1);
    SetMapMode(dc, MM_HIENGLISH);
    p = ToDevice(1000, -1000);
    NEAR_(p.x, 96, 1);
    NEAR_(p.y, 96, 1);
    SetMapMode(dc, MM_TWIPS);
    p = ToDevice(1440, -720);
    NEAR_(p.x, 96, 1);
    NEAR_(p.y, 48, 1);
    SetMapMode(dc, MM_LOMETRIC);
    p = ToDevice(254, -254);
    NEAR_(p.x, 96, 1);
    NEAR_(p.y, 96, 1);
    SetMapMode(dc, MM_HIMETRIC);
    p = ToDevice(2540, 0);
    NEAR_(p.x, 96, 1);
    DPtoLP(dc, &p, 1);
    NEAR_(p.x, 2540, 20);

    SetMapMode(dc, MM_TEXT);
    EQ(GetWindowExt(dc), MAKELONG(1, 1));
    EQ(GetViewportExt(dc), MAKELONG(1, 1));
    SetWindowExt(dc, 50, 50);                                /* ignored in this mode */
    p = ToDevice(10, 20);
    CHECK(p.x == 10 && p.y == 20);
    EQ(SetWindowOrg(dc, 5, 5), 0L);
    p = ToDevice(10, 20);
    CHECK(p.x == 5 && p.y == 15);
    EQ(OffsetWindowOrg(dc, 1, 1), MAKELONG(5, 5));
    EQ(GetWindowOrg(dc), MAKELONG(6, 6));
    SetWindowOrg(dc, 0, 0);
    SetViewportOrg(dc, 30, 40);
    EQ(OffsetViewportOrg(dc, -10, 0), MAKELONG(30, 40));
    p = ToDevice(1, 1);
    CHECK(p.x == 21 && p.y == 41);
    SetPixel(dc, 0, 0, RED);
    SetViewportOrg(dc, 0, 0);
    EQ(Px(20, 40), RED);

    SetMapMode(dc, MM_ANISOTROPIC);
    EQ(SetWindowExt(dc, 10, 20), MAKELONG(1, 1));
    SetViewportExt(dc, 100, 100);
    EQ(GetViewportExt(dc), MAKELONG(100, 100));
    p = ToDevice(5, 5);
    CHECK(p.x == 50 && p.y == 25);
    p.x = 50; p.y = 25;
    DPtoLP(dc, &p, 1);
    CHECK(p.x == 5 && p.y == 5);
    ScaleViewportExt(dc, 1, 2, 1, 4);
    EQ(GetViewportExt(dc), MAKELONG(50, 25));
    ScaleWindowExt(dc, 2, 1, 1, 1);
    EQ(GetWindowExt(dc), MAKELONG(20, 20));
    SetWindowExt(dc, -10, -10);                              /* mirrored */
    SetViewportExt(dc, 10, 10);
    p = ToDevice(5, -3);
    CHECK(p.x == -5 && p.y == 3);

    SetMapMode(dc, MM_ISOTROPIC);
    SetWindowExt(dc, 100, 100);
    SetViewportExt(dc, 80, 40);
    ext = GetViewportExt(dc);
    CHECK((int)LOWORD(ext) == (int)HIWORD(ext) && LOWORD(ext) == 40);     /* the smaller side counts */
    p = ToDevice(100, 100);
    CHECK(p.x == 40 && p.y == 40);

    id = SaveDC(dc);
    SetMapMode(dc, MM_TEXT);
    RestoreDC(dc, id);
    EQ(GetMapMode(dc), MM_ISOTROPIC);
    EQ(GetWindowExt(dc), MAKELONG(100, 100));
    SetMapMode(dc, MM_TEXT);
    p = ToDevice(7, 7);
    CHECK(p.x == 7 && p.y == 7);

    /* Drawing with an inverted axis. */
    Clear();
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExt(dc, 1, -1);
    SetViewportExt(dc, 1, 1);
    SetViewportOrg(dc, 0, 50);
    SetRect(&r, 10, 20, 15, 10);
    FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    GetClipBox(dc, &r);
    SetMapMode(dc, MM_TEXT);
    SetViewportOrg(dc, 0, 0);
    Ink(0, 0, 100, 100);
    EQ(rInk.left, 10);
    EQ(rInk.right, 15);
    EQ(rInk.bottom - rInk.top, 10);
    NEAR_(rInk.top, 30, 1);                                  /* one pixel up or down is not known */
    EQ(r.left, 0);
    EQ(r.right, 100);

    /* The clip region is kept in device units. */
    IntersectClipRect(dc, 10, 10, 20, 20);
    SetViewportOrg(dc, 5, 5);
    GetClipBox(dc, &r);
    EQR(r, 5, 5, 15, 15);
    Close();
}

/* ---- raster operations ------------------------------------------------------------------------------------ */
#define GRAY(v) RGB(v, v, v)

/* With pattern F0, source CC and destination AA the result is the number of the operation itself. */
static BYTE Rop3(DWORD rop)
{
    HDC src = CreateCompatibleDC(dc);
    HBITMAP sb = CreateCompatibleBitmap(dc, 8, 8), so;
    HBRUSH b = CreateSolidBrush(GRAY(0xCC)), bo;
    LONG c;
    so = SelectObject(src, sb);
    bo = SelectObject(src, b);
    PatBlt(src, 0, 0, 8, 8, PATCOPY);
    DeleteObject(SelectObject(src, bo));
    b = CreateSolidBrush(GRAY(0xAA));
    bo = SelectObject(dc, b);
    PatBlt(dc, 0, 0, 8, 8, PATCOPY);
    SelectObject(dc, bo);
    DeleteObject(b);
    b = CreateSolidBrush(GRAY(0xF0));
    bo = SelectObject(dc, b);
    BitBlt(dc, 0, 0, 8, 8, src, 0, 0, rop);
    c = Px(3, 3);
    SelectObject(dc, bo);
    DeleteObject(b);
    SelectObject(src, so);
    DeleteObject(sb);
    DeleteDC(src);
    return (BYTE)(GetRValue(c) == GetGValue(c) && GetGValue(c) == GetBValue(c) ? GetRValue(c) : 1);
}

static BYTE Rop2(int rop)
{
    HPEN pen = CreatePen(PS_SOLID, 1, GRAY(0xF0)), old = SelectObject(dc, pen);
    LONG c;
    SetPixel(dc, 3, 3, GRAY(0xAA));
    SetROP2(dc, rop);
    MoveTo(dc, 0, 3);
    LineTo(dc, 8, 3);
    SetROP2(dc, R2_COPYPEN);
    c = Px(3, 3);
    DeleteObject(SelectObject(dc, old));
    return GetGValue(c);
}

void TestRops(void)
{
    static BYTE mono[8] = {0x80, 0, 0xFF, 0, 0x55, 0, 0, 0};       /* 4 rows of 8 pixels */
    static BYTE pat[16] = {0x7F, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0};
    HDC src;
    HBITMAP m, o, c;
    HBRUSH br;
    RECT r;

    Open();
    if (GetDeviceCaps(dc, BITSPIXEL) >= 24) {
        EQ(Rop3(SRCCOPY), 0xCC);
        EQ(Rop3(SRCPAINT), 0xEE);
        EQ(Rop3(SRCAND), 0x88);
        EQ(Rop3(SRCINVERT), 0x66);
        EQ(Rop3(SRCERASE), 0x44);
        EQ(Rop3(NOTSRCCOPY), 0x33);
        EQ(Rop3(NOTSRCERASE), 0x11);
        EQ(Rop3(MERGECOPY), 0xC0);
        EQ(Rop3(MERGEPAINT), 0xBB);
        EQ(Rop3(PATCOPY), 0xF0);
        EQ(Rop3(PATPAINT), 0xFB);
        EQ(Rop3(PATINVERT), 0x5A);
        EQ(Rop3(DSTINVERT), 0x55);
        EQ(Rop3(BLACKNESS), 0x00);
        EQ(Rop3(WHITENESS), 0xFF);
        EQ(Rop3(0x00B8074AL), 0xB8);                         /* often used for disabled icons */
        EQ(Rop3(0x00E20746L), 0xE2);
        EQ(Rop3(0x00A000C9L), 0xA0);
        EQ(Rop3(0x00AA0029L), 0xAA);
        EQ(Rop3(0x000F0001L), 0x0F);
        EQ(Rop2(R2_BLACK), 0x00);
        EQ(Rop2(R2_NOTMERGEPEN), 0x05);
        EQ(Rop2(R2_MASKNOTPEN), 0x0A);
        EQ(Rop2(R2_NOTCOPYPEN), 0x0F);
        EQ(Rop2(R2_MASKPENNOT), 0x50);
        EQ(Rop2(R2_NOT), 0x55);
        EQ(Rop2(R2_XORPEN), 0x5A);
        EQ(Rop2(R2_NOTMASKPEN), 0x5F);
        EQ(Rop2(R2_MASKPEN), 0xA0);
        EQ(Rop2(R2_NOTXORPEN), 0xA5);
        EQ(Rop2(R2_NOP), 0xAA);
        EQ(Rop2(R2_MERGENOTPEN), 0xAF);
        EQ(Rop2(R2_COPYPEN), 0xF0);
        EQ(Rop2(R2_MERGEPENNOT), 0xF5);
        EQ(Rop2(R2_MERGEPEN), 0xFA);
        EQ(Rop2(R2_WHITE), 0xFF);
    }

    /* Monochrome to colour: 0 becomes the text colour, 1 the background colour. */
    Clear();
    src = CreateCompatibleDC(dc);
    m = CreateBitmap(8, 4, 1, 1, mono);
    o = SelectObject(src, m);
    SetTextColor(dc, RED);
    SetBkColor(dc, BLUE);
    CHECK(BitBlt(dc, 0, 0, 8, 4, src, 0, 0, SRCCOPY));
    EQ(Px(0, 0), BLUE);
    EQ(Px(1, 0), RED);
    EQ(Px(7, 1), BLUE);
    EQ(Px(0, 2), RED);
    EQ(Px(1, 2), BLUE);
    EQ(Px(0, 3), RED);
    EQ(GetPixel(src, 0, 0), WHITE);                          /* in the bitmap itself black and white */
    EQ(GetPixel(src, 1, 0), 0L);
    /* Colour to monochrome: the background colour of the source becomes 1, everything else 0. */
    PatBlt(src, 0, 0, 8, 4, BLACKNESS);
    SetBkColor(dc, RED);
    BitBlt(src, 0, 0, 8, 4, dc, 0, 0, SRCCOPY);
    EQ(GetPixel(src, 1, 0), WHITE);
    EQ(GetPixel(src, 0, 0), 0L);
    EQ(GetPixel(src, 0, 3), WHITE);

    /* Stretching. */
    SetBitmapBits(m, sizeof mono, mono);
    SetTextColor(dc, 0L);
    SetBkColor(dc, WHITE);
    Clear();
    CHECK(StretchBlt(dc, 0, 0, 16, 8, src, 0, 0, 8, 4, SRCCOPY));
    CHECK(Px(0, 0) == WHITE && Px(1, 1) == WHITE && Px(2, 0) == 0L && Px(2, 2) == WHITE && Px(0, 4) == 0L && Px(2, 5) == WHITE);
    StretchBlt(dc, 0, 0, 8, 4, src, 7, 0, -8, 4, SRCCOPY);   /* mirrored */
    CHECK(Px(7, 0) == WHITE && Px(0, 0) == 0L);
    Clear();
    StretchBlt(dc, 20, 0, 4, 2, src, 0, 0, 8, 4, SRCCOPY);
    Ink(0, 0, 100, 100);
    CHECK(rInk.left >= 20 && rInk.right <= 24 && rInk.bottom <= 2 && nInk > 0);
    SelectObject(src, o);
    DeleteObject(m);

    /* Overlapping source and destination in one DC. */
    Clear();
    SetRect(&r, 0, 0, 10, 10);
    FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    SetPixel(dc, 9, 0, RED);
    BitBlt(dc, 5, 0, 10, 10, dc, 0, 0, SRCCOPY);
    CHECK(Px(14, 0) == RED && Px(5, 0) == 0L && Px(9, 0) == 0L && Px(15, 0) == WHITE);
    BitBlt(dc, 2, 0, 13, 10, dc, 5, 0, SRCCOPY);
    CHECK(Px(11, 0) == RED);

    /* PatBlt with negative extents, pattern brushes aligned to the origin. */
    Clear();
    PatBlt(dc, 20, 20, -5, -5, BLACKNESS);
    Ink(0, 0, 40, 40);
    EQ(nInk, 25);
    EQ(rInk.right - rInk.left, 5);
    Clear();
    c = CreateBitmap(8, 8, 1, 1, pat);                       /* one black pixel in the corner */
    br = CreatePatternBrush(c);
    CHECK(br != NULL);
    SetTextColor(dc, RED);
    SetBkColor(dc, WHITE);
    SetRect(&r, 3, 3, 20, 20);
    FillRect(dc, &r, br);
    CHECK(Px(8, 8) == RED && Px(16, 16) == RED && Px(16, 8) == RED && Px(9, 8) == WHITE);
    Ink(0, 0, 30, 30);
    EQ(nInk, 4);
    DeleteObject(br);
    DeleteObject(c);
    Clear();
    br = CreateHatchBrush(HS_HORIZONTAL, BLUE);
    SetBkColor(dc, WHITE);
    SetRect(&r, 0, 0, 16, 16);
    FillRect(dc, &r, br);
    Ink(0, 0, 16, 16);
    EQ(nInk, 32);                                            /* two full lines */
    DeleteObject(br);

    CHECK(!BitBlt(dc, 0, 0, 1, 1, NULL, 0, 0, SRCCOPY));
    CHECK(PatBlt(dc, 0, 0, 1, 1, BLACKNESS));
    DeleteDC(src);
    Close();
}

/* ---- shapes ----------------------------------------------------------------------------------------------- */
static int nDda;
void CALLBACK _export DdaProc(int x, int y, LPARAM l) { nDda++; }

void TestShapes(void)
{
    static POINT star[5] = {{50, 5}, {77, 90}, {5, 37}, {95, 37}, {23, 90}};
    static POINT two[7] = {{10, 10}, {20, 10}, {20, 20}, {40, 10}, {50, 10}, {50, 20}, {40, 20}};
    static int counts[2] = {3, 4};
    RECT r;
    HPEN pen;
    HBRUSH br;

    Open();
    MoveTo(dc, 10, 10);
    LineTo(dc, 20, 10);
    CHECK(Px(10, 10) == 0L && Px(19, 10) == 0L && Px(20, 10) == WHITE);       /* the last point is left out */
    MoveTo(dc, 30, 30);
    LineTo(dc, 30, 25);
    CHECK(Px(30, 30) == 0L && Px(30, 26) == 0L && Px(30, 25) == WHITE);
    MoveTo(dc, 40, 40);
    LineTo(dc, 45, 45);
    CHECK(Px(42, 42) == 0L && Px(45, 45) == WHITE);
    Clear();
    MoveTo(dc, 5, 5);
    LineTo(dc, 5, 5);
    Ink(0, 0, 20, 20);
    EQ(nInk, 0);

    Clear();
    CHECK(Rectangle(dc, 10, 10, 20, 30));                    /* right and bottom are outside */
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 10, 20, 30);
    EQ(nInk, 2 * 10 + 2 * 18);
    EQ(Px(15, 20), WHITE);
    Clear();
    br = CreateSolidBrush(RED);
    SetRect(&r, 10, 10, 20, 20);
    FillRect(dc, &r, br);
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 10, 20, 20);
    EQ(nInk, 100);
    EQ(Px(10, 10), RED);
    SetRect(&r, 30, 30, 40, 40);
    FrameRect(dc, &r, br);
    CHECK(Px(30, 30) == RED && Px(39, 39) == RED && Px(31, 31) == WHITE && Px(40, 40) == WHITE);
    InvertRect(dc, &r);
    EQ(Px(35, 35), 0L);
    EQ(Px(30, 30), RGB(0, 255, 255));
    InvertRect(dc, &r);
    EQ(Px(35, 35), WHITE);
    DrawFocusRect(dc, &r);
    DrawFocusRect(dc, &r);                                   /* the second one removes it */
    EQ(Px(35, 35), WHITE);
    EQ(Px(30, 30), RED);

    /* Wide pens are centred on the line. */
    Clear();
    pen = CreatePen(PS_SOLID, 3, RED);
    SelectObject(dc, pen);
    MoveTo(dc, 20, 50);
    LineTo(dc, 60, 50);
    CHECK(Px(40, 49) == RED && Px(40, 50) == RED && Px(40, 51) == RED && Px(40, 48) == WHITE && Px(40, 52) == WHITE);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    DeleteObject(pen);
    Clear();
    pen = CreatePen(PS_INSIDEFRAME, 4, RED);                 /* stays inside of the shape */
    SelectObject(dc, pen);
    Rectangle(dc, 10, 10, 40, 40);
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 10, 40, 40);
    CHECK(Px(13, 25) == RED && Px(14, 25) == WHITE);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    DeleteObject(pen);

    Clear();
    pen = CreatePen(PS_DOT, 1, 0L);
    SelectObject(dc, pen);
    SetBkMode(dc, TRANSPARENT);
    MoveTo(dc, 0, 5);
    LineTo(dc, 100, 5);
    Ink(0, 0, 100, 10);
    CHECK(nInk > 20 && nInk < 80);
    SelectObject(dc, GetStockObject(NULL_PEN));
    DeleteObject(pen);

    /* Polygon fill modes: the middle of the star. */
    Clear();
    SelectObject(dc, br);
    SetPolyFillMode(dc, ALTERNATE);
    CHECK(Polygon(dc, star, 5));
    CHECK(Px(50, 50) == WHITE && Px(50, 25) == RED);
    SetPolyFillMode(dc, WINDING);
    Polygon(dc, star, 5);
    CHECK(Px(50, 50) == RED);
    Clear();
    CHECK(PolyPolygon(dc, two, counts, 2));
    CHECK(Px(18, 12) == RED && Px(45, 15) == RED && Px(30, 15) == WHITE);
    Clear();
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    CHECK(Polyline(dc, star, 2));
    CHECK(Px(50, 5) == 0L && Px(77, 90) == WHITE);

    Clear();
    CHECK(Ellipse(dc, 10, 20, 50, 60));
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 20, 50, 60);
    CHECK(Px(10, 20) == WHITE && Px(29, 40) == WHITE);
    {
        int x, y, bad = 0;                                   /* symmetrical in both directions */
        for (y = 0; y < 40; y++) for (x = 0; x < 20; x++)
            if (Px(10 + x, 20 + y) != Px(49 - x, 20 + y) || Px(10 + x, 20 + y) != Px(10 + x, 59 - y)) bad++;
        EQ(bad, 0);
    }
    Clear();
    CHECK(RoundRect(dc, 10, 10, 60, 40, 16, 16));
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 10, 60, 40);
    CHECK(Px(10, 10) == WHITE && Px(59, 39) == WHITE && Px(35, 10) == 0L);
    Clear();
    CHECK(Arc(dc, 0, 0, 60, 60, 60, 30, 30, 0));             /* counterclockwise from the right to the top */
    Ink(0, 0, 100, 100);
    CHECK(rInk.left >= 28 && rInk.bottom <= 32 && rInk.right == 60 && rInk.top == 0);
    Clear();
    SelectObject(dc, br);
    CHECK(Pie(dc, 0, 0, 60, 60, 60, 30, 30, 0));
    CHECK(Px(40, 20) == RED && Px(20, 20) == WHITE && Px(40, 40) == WHITE);
    Clear();
    CHECK(Chord(dc, 0, 0, 60, 60, 60, 30, 30, 0));
    CHECK(Px(35, 25) == WHITE && Px(48, 12) == RED);

    Clear();
    Rectangle(dc, 10, 10, 30, 30);
    SetPixel(dc, 35, 35, BLUE);
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    CHECK(FloodFill(dc, 60, 60, 0L));                        /* up to the black border */
    CHECK(Px(0, 0) == 0L && Px(99, 99) == 0L && Px(20, 20) == RED);
    CHECK(ExtFloodFill(dc, 20, 20, RED, FLOODFILLSURFACE));
    EQ(Px(11, 11), 0L);

    Clear();
    EQ(SetPixel(dc, 5, 5, RGB(1, 2, 3)), GetNearestColor(dc, RGB(1, 2, 3)));
    EQ(Px(5, 5), GetNearestColor(dc, RGB(1, 2, 3)));
    EQ(GetPixel(dc, -1, 5), -1L);
    EQ(GetPixel(dc, 100, 5), -1L);
    EQ(SetPixel(dc, 200, 5, RED), -1L);
    nDda = 0;
    LineDDA(0, 0, 10, 4, PROC(LINEDDAPROC, DdaProc), 0L);
    EQ(nDda, 10);
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    DeleteObject(br);
    Close();
}

/* ---- regions ------------------------------------------------------------------------------------------------- */
void TestRegions(void)
{
    static POINT tri[3] = {{0, 0}, {40, 0}, {0, 40}};
    HRGN a, b, c;
    RECT r;
    HBRUSH br = CreateSolidBrush(RED);

    a = CreateRectRgn(0, 0, 20, 20);
    b = CreateRectRgn(10, 10, 30, 30);
    c = CreateRectRgn(0, 0, 0, 0);
    EQ(GetRgnBox(c, &r), NULLREGION);
    EQ(GetRgnBox(a, &r), SIMPLEREGION);
    EQR(r, 0, 0, 20, 20);
    EQ(CombineRgn(c, a, b, RGN_AND), SIMPLEREGION);
    GetRgnBox(c, &r);
    EQR(r, 10, 10, 20, 20);
    EQ(CombineRgn(c, a, b, RGN_OR), COMPLEXREGION);
    GetRgnBox(c, &r);
    EQR(r, 0, 0, 30, 30);
    CHECK(PtInRegion(c, 5, 5) && PtInRegion(c, 25, 25) && !PtInRegion(c, 25, 5));
    EQ(CombineRgn(c, a, b, RGN_XOR), COMPLEXREGION);
    CHECK(!PtInRegion(c, 15, 15) && PtInRegion(c, 5, 5));
    EQ(CombineRgn(c, a, b, RGN_DIFF), COMPLEXREGION);
    CHECK(PtInRegion(c, 5, 5) && !PtInRegion(c, 15, 15) && !PtInRegion(c, 25, 25));
    EQ(CombineRgn(c, a, NULL, RGN_COPY), SIMPLEREGION);
    CHECK(EqualRgn(a, c));
    EQ(OffsetRgn(c, 5, 5), SIMPLEREGION);
    CHECK(!EqualRgn(a, c));
    CHECK(PtInRegion(c, 24, 24) && !PtInRegion(c, 25, 25));  /* right and bottom are outside */
    EQ(CombineRgn(c, c, c, RGN_DIFF), NULLREGION);           /* the result may be one of the operands */
    SetRectRgn(c, 100, 100, 110, 110);
    EQ(CombineRgn(c, a, c, RGN_AND), NULLREGION);
    SetRect(&r, 15, 15, 100, 100);
    CHECK(RectInRegion(a, &r));
    SetRect(&r, 20, 20, 100, 100);
    CHECK(!RectInRegion(a, &r));
    DeleteObject(c);
    CHECK(!PtInRegion(c, 1, 1));
    c = CreateRectRgnIndirect(&r);
    GetRgnBox(c, &r);
    EQR(r, 20, 20, 100, 100);
    DeleteObject(c);
    c = CreatePolygonRgn(tri, 3, ALTERNATE);
    CHECK(PtInRegion(c, 5, 5) && !PtInRegion(c, 30, 30));
    DeleteObject(c);
    c = CreateEllipticRgn(0, 0, 40, 40);
    CHECK(PtInRegion(c, 20, 20) && !PtInRegion(c, 1, 1));
    DeleteObject(c);
    c = CreateRoundRectRgn(0, 0, 40, 40, 20, 20);
    CHECK(PtInRegion(c, 20, 1) && !PtInRegion(c, 0, 0));
    DeleteObject(c);

    Open();
    EQ(GetClipBox(dc, &r), SIMPLEREGION);
    EQR(r, 0, 0, 100, 100);
    EQ(SelectClipRgn(dc, a), SIMPLEREGION);
    DeleteObject(a);                                         /* the DC has a copy */
    PatBlt(dc, 0, 0, 100, 100, BLACKNESS);
    EQ(Px(20, 20), -1L);                                     /* clipped pixels cannot be read */
    SaveDC(dc);
    SelectClipRgn(dc, NULL);
    Ink(0, 0, 100, 100);
    EQR(rInk, 0, 0, 20, 20);
    RestoreDC(dc, -1);
    EQ(ExcludeClipRect(dc, 5, 5, 15, 15), COMPLEXREGION);
    CHECK(!PtVisible(dc, 10, 10) && PtVisible(dc, 2, 2));
    SetRect(&r, 6, 6, 14, 14);
    CHECK(!RectVisible(dc, &r));
    SetRect(&r, 0, 0, 14, 14);
    CHECK(RectVisible(dc, &r));
    EQ(IntersectClipRect(dc, 0, 0, 4, 4), SIMPLEREGION);
    EQ(OffsetClipRgn(dc, 3, 0), SIMPLEREGION);
    GetClipBox(dc, &r);
    EQR(r, 3, 0, 7, 4);
    EQ(IntersectClipRect(dc, 50, 50, 60, 60), NULLREGION);
    EQ(SelectClipRgn(dc, NULL), SIMPLEREGION);
    GetClipBox(dc, &r);
    EQR(r, 0, 0, 100, 100);

    Clear();
    CHECK(FillRgn(dc, b, br));
    Ink(0, 0, 100, 100);
    EQR(rInk, 10, 10, 30, 30);
    EQ(nInk, 400);
    CHECK(InvertRgn(dc, b));
    EQ(Px(15, 15), RGB(0, 255, 255));
    CHECK(PaintRgn(dc, b));                                  /* with the brush of the DC */
    EQ(Px(15, 15), WHITE);
    CHECK(FrameRgn(dc, b, br, 2, 1));
    CHECK(Px(10, 15) == RED && Px(11, 15) == RED && Px(12, 15) == WHITE && Px(15, 10) == RED && Px(15, 11) == WHITE);
    DeleteObject(b);
    DeleteObject(br);
    Close();
}

/* ---- objects ---------------------------------------------------------------------------------------------------- */
static int nObj;
int CALLBACK _export ObjProc(void FAR *p, LPARAM l) { nObj++; return 1; }

void TestObjects(void)
{
    LOGPEN lp;
    LOGBRUSH lb;
    LOGFONT lf;
    HPEN pen;
    HBRUSH br;
    HFONT f;
    int i;

    lp.lopnStyle = PS_DASH;
    lp.lopnWidth.x = 1;
    lp.lopnWidth.y = 0;
    lp.lopnColor = RED;
    pen = CreatePenIndirect(&lp);
    CHECK(pen != NULL);
    _fmemset(&lp, 0, sizeof lp);
    EQ(GetObject(pen, sizeof lp, &lp), sizeof lp);
    CHECK(lp.lopnStyle == PS_DASH && lp.lopnWidth.x == 1 && lp.lopnColor == RED);
    CHECK(IsGDIObject(pen));
    DeleteObject(pen);
    CHECK(!IsGDIObject(pen));
    EQ(GetObject(pen, sizeof lp, &lp), 0);

    br = CreateHatchBrush(HS_CROSS, BLUE);
    EQ(GetObject(br, sizeof lb, &lb), sizeof lb);
    CHECK(lb.lbStyle == BS_HATCHED && lb.lbHatch == HS_CROSS && lb.lbColor == BLUE);
    DeleteObject(br);
    lb.lbStyle = BS_SOLID;
    lb.lbColor = RGB(1, 2, 3);
    lb.lbHatch = 0;
    br = CreateBrushIndirect(&lb);
    _fmemset(&lb, 0xFF, sizeof lb);
    GetObject(br, sizeof lb, &lb);
    CHECK(lb.lbStyle == BS_SOLID && lb.lbColor == RGB(1, 2, 3));
    CHECK(UnrealizeObject(br));
    DeleteObject(br);
    f = CreateFont(-20, 0, 0, 0, FW_BOLD, TRUE, 0, 0, ANSI_CHARSET, 0, 0, 0, VARIABLE_PITCH | FF_SWISS, "Arial");
    EQ(GetObject(f, sizeof lf, &lf), sizeof lf);
    CHECK(lf.lfHeight == -20 && lf.lfWeight == FW_BOLD && lf.lfItalic);
    EQS(lf.lfFaceName, "Arial");
    DeleteObject(f);

    for (i = 0; i <= SYSTEM_FIXED_FONT; i++) if (i != 9 && !GetStockObject(i)) break;
    EQ(i, SYSTEM_FIXED_FONT + 1);
    CHECK(GetStockObject(9) == NULL);
    CHECK(GetStockObject(30) == NULL);
    DeleteObject(GetStockObject(BLACK_BRUSH));               /* no effect */
    GetObject(GetStockObject(BLACK_BRUSH), sizeof lb, &lb);
    CHECK(lb.lbStyle == BS_SOLID && lb.lbColor == 0L);
    GetObject(GetStockObject(NULL_BRUSH), sizeof lb, &lb);
    EQ(lb.lbStyle, BS_NULL);
    GetObject(GetStockObject(GRAY_BRUSH), sizeof lb, &lb);
    EQ(lb.lbColor, RGB(128, 128, 128));
    GetObject(GetStockObject(LTGRAY_BRUSH), sizeof lb, &lb);
    EQ(lb.lbColor, RGB(192, 192, 192));
    GetObject(GetStockObject(DKGRAY_BRUSH), sizeof lb, &lb);
    EQ(lb.lbColor, RGB(64, 64, 64));
    GetObject(GetStockObject(NULL_PEN), sizeof lp, &lp);
    EQ(lp.lopnStyle, PS_NULL);

    Open();
    nObj = 0;
    EnumObjects(dc, OBJ_PEN, PROC(GOBJENUMPROC, ObjProc), NULL);
    CHECK(nObj >= 16);
    nObj = 0;
    EnumObjects(dc, OBJ_BRUSH, PROC(GOBJENUMPROC, ObjProc), NULL);
    CHECK(nObj >= 16);
    Close();
}
