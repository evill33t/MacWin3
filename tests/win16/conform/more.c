/* Things that go together: subclassing, limits set by the window, mapping modes with text, colour bitmaps,
 * the C library. */
#include "conform.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <setjmp.h>
#include <malloc.h>

MODULE("more.c")

#define WHITE 0xFFFFFFL
static char b[600];

/* ---- subclassing ---------------------------------------------------------------------------------------- */
static WNDPROC lpfnButton, lpfnEdit;
static int nChars;
LRESULT CALLBACK _export SuperButton(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_GETDLGCODE) return 0x1234L;
    if (msg == WM_USER + 50) return GetWindowWord(h, 0);     /* the standard class has bytes of its own there */
    return CallWindowProc(lpfnButton, h, msg, wp, lp);
}
LRESULT CALLBACK _export DigitsOnly(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CHAR) { nChars++; if ((wp < '0' || wp > '9') && wp != VK_BACK) return 0L; }
    return CallWindowProc(lpfnEdit, h, msg, wp, lp);
}

void TestSubclass(void)
{
    WNDCLASS wc;
    HWND h, par;
    HFONT f;
    RECT r;

    par = MakeLog(WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 300, 200, NULL, 0);
    CHECK(GetClassInfo(NULL, "BUTTON", &wc));
    CHECK(wc.lpfnWndProc != NULL && wc.hCursor != NULL);
    lpfnButton = wc.lpfnWndProc;
    wc.lpfnWndProc = SuperButton;
    wc.hInstance = ghInst;
    wc.lpszClassName = "ConformButton";
    wc.cbWndExtra += 4;
    CHECK(RegisterClass(&wc));
    h = CreateWindow("ConformButton", "Super", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 0, 80, 20, par, (HMENU)3, ghInst, NULL);
    CHECK(h != NULL);
    EQ(SendMessage(h, WM_GETDLGCODE, 0, 0L), 0x1234L);
    SendMessage(h, BM_SETCHECK, 1, 0L);
    EQ(SendMessage(h, BM_GETCHECK, 0, 0L), 1L);
    LogClear();
    SendMessage(h, WM_LBUTTONDOWN, 1, MAKELONG(3, 3));
    SendMessage(h, WM_LBUTTONUP, 0, MAKELONG(3, 3));
    CHECK(LogHas("COMMAND"));
    EQ(SendMessage(h, BM_GETCHECK, 0, 0L), 0L);
    EQ(gLastLp[WM_COMMAND], MAKELONG(h, BN_CLICKED));
    DestroyWindow(h);
    UnregisterClass("ConformButton", ghInst);

    h = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 30, 80, 20, par, (HMENU)4, ghInst, NULL);
    lpfnEdit = (WNDPROC)SetWindowLong(h, GWL_WNDPROC, (LONG)PROC(WNDPROC, DigitsOnly));
    CHECK(lpfnEdit != NULL);
    SendMessage(h, WM_CHAR, '4', 1L);
    SendMessage(h, WM_CHAR, 'x', 1L);
    SendMessage(h, WM_CHAR, '2', 1L);
    GetWindowText(h, b, sizeof b);
    EQS(b, "42");
    EQ(nChars, 3);
    SetWindowLong(h, GWL_WNDPROC, (LONG)lpfnEdit);
    CHECK((WNDPROC)GetWindowLong(h, GWL_WNDPROC) == lpfnEdit);
    SendMessage(h, WM_CHAR, 'x', 1L);
    EQ(GetWindowTextLength(h), 3);
    f = GetStockObject(ANSI_FIXED_FONT);
    EQ(SendMessage(h, WM_GETFONT, 0, 0L), 0L);               /* the System font has no handle here */
    SendMessage(h, WM_SETFONT, (WPARAM)f, 1L);
    CHECK((HFONT)SendMessage(h, WM_GETFONT, 0, 0L) == f);

    /* WM_CTLCOLOR goes to the parent. */
    LogClear();
    InvalidateRect(h, NULL, TRUE);
    UpdateWindow(h);
    CHECK(LogHas("CTLCOLOR"));
    EQ(HIWORD(gLastLp[WM_CTLCOLOR]), CTLCOLOR_EDIT);
    CHECK((HWND)LOWORD(gLastLp[WM_CTLCOLOR]) == h);
    DestroyWindow(h);

    /* A program can limit the size of its window. */
    gMinTrack.x = 250; gMinTrack.y = 150;
    gMaxTrack.x = 350; gMaxTrack.y = 260;
    SetWindowPos(par, NULL, 0, 0, 100, 50, SWP_NOMOVE | SWP_NOZORDER);
    GetWindowRect(par, &r);
    CHECK(r.right - r.left == 250 && r.bottom - r.top == 150);
    SetWindowPos(par, NULL, 0, 0, 900, 700, SWP_NOMOVE | SWP_NOZORDER);
    GetWindowRect(par, &r);
    CHECK(r.right - r.left == 350 && r.bottom - r.top == 260);
    gMinTrack.x = gMaxTrack.x = 0;

    /* It can also change its new place while it is told about it. */
    gForceX = 77;
    SetWindowPos(par, NULL, 10, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    GetWindowRect(par, &r);
    EQ(r.left, 77);
    gForceX = 0;
    DestroyWindow(par);
}

/* ---- text and shapes in logical units ------------------------------------------------------------------------ */
BOOL CALLBACK _export GrayProc(HDC h, LPARAM l, int n) { return TextOut(h, 0, 0, (LPSTR)l, n); }

void TestLogical(void)
{
    HDC s = GetDC(NULL), dc = CreateCompatibleDC(s);
    HBITMAP bm = CreateCompatibleBitmap(s, 200, 100), old = SelectObject(dc, bm);
    TEXTMETRIC tm, t2;
    HFONT f, of;
    int w, h, x, y, n;
    RECT r;
    DWORD e;
    HBRUSH br;
    HGLOBAL g;
    BITMAPINFOHEADER FAR *bi;
    BYTE FAR *p;
    HPEN pen;

    ReleaseDC(NULL, s);
    PatBlt(dc, 0, 0, 200, 100, WHITENESS);
    f = CreateFont(-240, 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, 0, 0, 0, VARIABLE_PITCH | FF_SWISS, "Arial");
    of = SelectObject(dc, f);
    SetMapMode(dc, MM_TWIPS);                                /* 240 twips are 12 points, 16 pixels */
    GetTextMetrics(dc, &tm);
    NEAR_(tm.tmHeight - tm.tmInternalLeading, 240, 15);
    e = GetTextExtent(dc, "Hello", 5);
    NEAR_(HIWORD(e), tm.tmHeight, 15);
    SelectObject(dc, of);
    DeleteObject(f);
    SetMapMode(dc, MM_TEXT);
    f = CreateFont(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, 0, 0, 0, VARIABLE_PITCH | FF_SWISS, "Arial");
    SelectObject(dc, f);
    GetTextMetrics(dc, &t2);
    NEAR_((LONG)tm.tmHeight * 96 / 1440, t2.tmHeight, 1);
    NEAR_((LONG)LOWORD(e) * 96 / 1440, LOWORD(GetTextExtent(dc, "Hello", 5)), 1);
    /* Everything twice as large. */
    w = LOWORD(GetTextExtent(dc, "Hello", 5));
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExt(dc, 1, 1);
    SetViewportExt(dc, 2, 2);
    NEAR_(LOWORD(GetTextExtent(dc, "Hello", 5)), w, 2);
    TextOut(dc, 5, 5, "H", 1);
    SetMapMode(dc, MM_TEXT);
    r.left = r.top = 1000;
    r.right = r.bottom = 0;
    for (y = 0; y < 100; y++) for (x = 0; x < 100; x++) if (GetPixel(dc, x, y) != WHITE) {
        r.left = min(r.left, x); r.top = min(r.top, y); r.right = max(r.right, x); r.bottom = max(r.bottom, y);
    }
    CHECK(r.left >= 10 && r.top >= 10);
    h = r.bottom - r.top + 1;
    CHECK(h >= 20 && h <= 26);                               /* capital letters are 0.7 of 32 */
    SelectObject(dc, of);
    DeleteObject(f);

    /* Pen width scales, width 0 does not. */
    PatBlt(dc, 0, 0, 200, 100, WHITENESS);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExt(dc, 1, 1);
    SetViewportExt(dc, 4, 4);
    pen = CreatePen(PS_SOLID, 1, 0L);
    SelectObject(dc, pen);
    MoveTo(dc, 2, 5);
    LineTo(dc, 12, 5);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    DeleteObject(pen);
    pen = CreatePen(PS_SOLID, 0, 0L);
    SelectObject(dc, pen);
    MoveTo(dc, 2, 15);
    LineTo(dc, 12, 15);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    DeleteObject(pen);
    SetMapMode(dc, MM_TEXT);
    for (y = 0, n = 0; y < 40; y++) n += GetPixel(dc, 30, y) == 0L;
    EQ(n, 4);
    for (y = 40, n = 0; y < 100; y++) n += GetPixel(dc, 30, y) == 0L;
    EQ(n, 1);

    /* Gray text differs from black text and can be measured by the function itself. */
    PatBlt(dc, 0, 0, 200, 100, WHITENESS);
    CHECK(GrayString(dc, GetStockObject(GRAY_BRUSH), PROC(GRAYSTRINGPROC, GrayProc), (LPARAM)(LPSTR)"Gray", 4, 10, 10, 0, 0));
    for (y = n = h = 0; y < 40; y++) for (x = 0; x < 80; x++) {
        if (GetPixel(dc, x, y) != WHITE) n++;
        if (GetPixel(dc, x, y) == 0L) h++;
    }
    CHECK(n > 10);
    EQ(h, 0);

    /* A brush from a packed DIB. */
    g = GlobalAlloc(GHND, sizeof(BITMAPINFOHEADER) + 8 + 32);
    bi = (BITMAPINFOHEADER FAR *)GlobalLock(g);
    bi->biSize = sizeof(BITMAPINFOHEADER);
    bi->biWidth = bi->biHeight = 8;
    bi->biPlanes = 1;
    bi->biBitCount = 1;
    p = (BYTE FAR *)(bi + 1);
    p[0] = 255;                                              /* colour 0 is blue, colour 1 is red */
    p[6] = 255;
    p[8] = 0x80;                                             /* one pixel in the lowest row */
    GlobalUnlock(g);
    br = CreateDIBPatternBrush(g, DIB_RGB_COLORS);
    CHECK(br != NULL);
    SetRect(&r, 0, 0, 16, 16);
    FillRect(dc, &r, br);
    CHECK(GetPixel(dc, 0, 7) == RGB(255, 0, 0) && GetPixel(dc, 8, 15) == RGB(255, 0, 0) && GetPixel(dc, 1, 7) == RGB(0, 0, 255) &&
          GetPixel(dc, 0, 0) == RGB(0, 0, 255));
    DeleteObject(br);
    GlobalFree(g);

    /* The bits of a colour bitmap survive a round trip whatever their format is. */
    {
        BITMAP bi2;
        LONG cb;
        HGLOBAL m;
        LPSTR q;
        HBITMAP copy;
        SelectObject(dc, old);
        GetObject(bm, sizeof bi2, &bi2);
        cb = (LONG)bi2.bmWidthBytes * bi2.bmHeight * bi2.bmPlanes;
        m = GlobalAlloc(GHND, cb);
        q = GlobalLock(m);
        EQ(GetBitmapBits(bm, cb, q), cb);
        copy = CreateBitmap(bi2.bmWidth, bi2.bmHeight, bi2.bmPlanes, bi2.bmBitsPixel, q);
        CHECK(copy != NULL);
        CHECK(SelectObject(dc, copy) != NULL);
        CHECK(GetPixel(dc, 0, 7) == RGB(255, 0, 0) && GetPixel(dc, 1, 7) == RGB(0, 0, 255) && GetPixel(dc, 100, 50) == WHITE);
        SelectObject(dc, old);
        DeleteObject(copy);
        GlobalUnlock(m);
        GlobalFree(m);
    }
    DeleteDC(dc);
    DeleteObject(bm);
}

/* ---- the C library --------------------------------------------------------------------------------------------- */
static int Compare(const void *a, const void *c) { return *(const int *)a - *(const int *)c; }
static jmp_buf jump;

void TestLibrary(void)
{
    int a[50], i, bad;
    long l = 1234567L, m = -89L;
    unsigned long ul = 0xFFFFFFF0UL;
    char *p;
    char _far *fp;

    for (i = 0; i < 50; i++) a[i] = (i * 37) % 101 - 50;
    qsort(a, 50, sizeof(int), Compare);
    for (i = 1, bad = 0; i < 50; i++) bad += a[i - 1] > a[i];
    EQ(bad, 0);
    i = a[20];
    CHECK(bsearch(&i, a, 50, sizeof(int), Compare) != NULL);
    EQ(l * m, -109876463L);
    EQ(l / m, -13871L);
    EQ(l % m, 48L);
    EQ(ul / 7UL, 613566754UL);
    EQ(ul % 1000UL, 280UL);
    EQ(m >> 3, -12L);
    EQ(ul >> 28, 15L);
    EQ(l << 9, 632098304L);
    EQ(strtol("-0x1F", NULL, 16), -31L);
    EQ(atol("987654321"), 987654321L);
    sprintf(b, "%5d|%-6ld|%04X|%lu|%c|%.2s|%%", 42, 7L, 0xAF, 4000000000UL, 'z', "abc");
    EQS(b, "   42|7     |00AF|4000000000|z|ab|%");
    sscanf("12 abc 7f", "%d %s %x", &i, b, &bad);
    CHECK(i == 12 && bad == 0x7F && strcmp(b, "abc") == 0);
    strcpy(b, "one,two;three");
    p = strtok(b, ",;");
    p = strtok(NULL, ",;");
    EQS(p, "two");
    ltoa(-255L, b, 16);
    EQS(b, "ffffff01");
    itoa(255, b, 2);
    EQS(b, "11111111");
    i = setjmp(jump);
    if (i == 0) longjmp(jump, 7);
    EQ(i, 7);
    p = malloc(3000);
    CHECK(p != NULL);
    memset(p, 0x31, 3000);
    CHECK(p[2999] == 0x31);
    free(p);
    fp = _fmalloc(500);
    CHECK(fp != NULL);
    _ffree(fp);
    CHECK(getenv("PATH") != NULL);
}
