/* Update regions, WM_PAINT, device contexts of windows. */
#include "conform.h"
#include <string.h>

MODULE("paint.c")

#define RED RGB(255, 0, 0)

static HWND Shown(int cx, int cy)
{
    HWND h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, cx, cy, NULL, 0);
    ShowWindow(h, SW_SHOWNORMAL);
    UpdateWindow(h);
    Pump();
    return h;
}

static void Fill(HWND h, COLORREF c)
{
    HDC dc = GetDC(h);
    RECT r;
    HBRUSH br = CreateSolidBrush(c);
    GetClientRect(h, &r);
    FillRect(dc, &r, br);
    ReleaseDC(h, dc);
    DeleteObject(br);
}

static COLORREF At(HWND h, int x, int y)
{
    HDC dc = GetDC(h);
    COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(h, dc);
    return c;
}

void TestPaint(void)
{
    HWND h, c;
    RECT r, r2;
    HRGN rgn, rgn2;
    PAINTSTRUCT ps;
    MSG msg;
    HDC dc;
    int n;

    h = Shown(300, 250);
    CHECK(!GetUpdateRect(h, &r, FALSE));
    EQR(r, 0, 0, 0, 0);
    SetRect(&r, 10, 20, 60, 50);
    InvalidateRect(h, &r, FALSE);
    CHECK(GetUpdateRect(h, &r2, FALSE));
    EQR(r2, 10, 20, 60, 50);
    SetRect(&r, 100, 20, 120, 80);
    InvalidateRect(h, &r, FALSE);
    GetUpdateRect(h, &r2, FALSE);
    EQR(r2, 10, 20, 120, 80);                                /* the bounding box of both */
    rgn = CreateRectRgn(0, 0, 1, 1);
    EQ(GetUpdateRgn(h, rgn, FALSE), COMPLEXREGION);
    CHECK(PtInRegion(rgn, 15, 25) && PtInRegion(rgn, 110, 70) && !PtInRegion(rgn, 80, 30));
    SetRect(&r, 100, 0, 200, 200);
    ValidateRect(h, &r);
    GetUpdateRect(h, &r2, FALSE);
    EQR(r2, 10, 20, 60, 50);
    EQ(GetUpdateRgn(h, rgn, FALSE), SIMPLEREGION);
    LogClear();
    UpdateWindow(h);
    CHECK(LogIs("PAINT"));                                   /* no erasing was asked for */
    EQR(gPaint.rcPaint, 10, 20, 60, 50);
    CHECK(!gPaint.fErase);
    CHECK(!GetUpdateRect(h, &r, FALSE));

    /* Erasing. DefWindowProc returns TRUE for WM_ERASEBKGND, so fErase says "done". */
    InvalidateRect(h, NULL, TRUE);
    LogClear();
    UpdateWindow(h);
    CHECK(LogOrder("PAINT ERASEBKGND"));
    CHECK(!gPaint.fErase);
    GetClientRect(h, &r);
    CHECK(EqualRect(&gPaint.rcPaint, &r));
    gSwallow = WM_ERASEBKGND;
    gSwallowResult = 0;
    InvalidateRect(h, NULL, TRUE);
    UpdateWindow(h);
    CHECK(gPaint.fErase);                                    /* the program has to do it */
    gSwallow = 0;
    /* A later request without erasing does not cancel an earlier one with it. */
    InvalidateRect(h, NULL, TRUE);
    InvalidateRect(h, NULL, FALSE);
    LogClear();
    UpdateWindow(h);
    CHECK(LogHas("ERASEBKGND"));
    InvalidateRect(h, NULL, TRUE);
    LogClear();
    GetUpdateRect(h, &r, TRUE);                              /* erases at once if told to */
    CHECK(LogHas("ERASEBKGND"));
    ValidateRect(h, NULL);
    CHECK(!GetUpdateRect(h, NULL, FALSE));

    /* Clipped to the client area. */
    SetRect(&r, -50, -50, 20, 20);
    InvalidateRect(h, &r, FALSE);
    GetUpdateRect(h, &r2, FALSE);
    EQR(r2, 0, 0, 20, 20);
    ValidateRect(h, NULL);
    SetRect(&r, 1000, 1000, 1100, 1100);
    InvalidateRect(h, &r, FALSE);
    CHECK(!GetUpdateRect(h, NULL, FALSE));

    /* Regions. */
    rgn2 = CreateEllipticRgn(0, 0, 50, 50);
    InvalidateRgn(h, rgn2, FALSE);
    EQ(GetUpdateRgn(h, rgn, FALSE), COMPLEXREGION);
    CHECK(EqualRgn(rgn, rgn2));
    dc = GetDC(h);
    CHECK(ExcludeUpdateRgn(dc, h) != ERROR);
    CHECK(!PtVisible(dc, 25, 25));
    CHECK(PtVisible(dc, 1, 1));
    ReleaseDC(h, dc);
    ValidateRgn(h, rgn2);
    CHECK(!GetUpdateRect(h, NULL, FALSE));
    DeleteObject(rgn2);

    /* BeginPaint clips to the update region and empties it. */
    Fill(h, RGB(255, 255, 255));
    SetRect(&r, 10, 10, 20, 20);
    InvalidateRect(h, &r, FALSE);
    dc = BeginPaint(h, &ps);
    CHECK(dc != NULL && dc == ps.hdc);
    GetClipBox(dc, &r2);
    EQR(r2, 10, 10, 20, 20);
    CHECK(!GetUpdateRect(h, NULL, FALSE));
    PatBlt(dc, 0, 0, 100, 100, BLACKNESS);
    EndPaint(h, &ps);
    EQ(At(h, 15, 15), 0L);
    EQ(At(h, 9, 15), 0xFFFFFFL);
    EQ(At(h, 20, 20), 0xFFFFFFL);
    /* Without an update region everything is clipped away. */
    dc = BeginPaint(h, &ps);
    CHECK(GetClipBox(dc, &r2) == NULLREGION);
    CHECK(IsRectEmpty(&ps.rcPaint));
    EndPaint(h, &ps);

    /* WM_PAINT comes when there is nothing else, and stays until the region is empty. */
    InvalidateRect(h, NULL, FALSE);
    PostMessage(h, WM_USER, 1, 0L);
    CHECK(PeekMessage(&msg, NULL, 0, 0, PM_REMOVE) && msg.message == WM_USER);
    CHECK(PeekMessage(&msg, h, WM_PAINT, WM_PAINT, PM_REMOVE) && msg.message == WM_PAINT);
    CHECK(PeekMessage(&msg, h, WM_PAINT, WM_PAINT, PM_REMOVE));        /* still not painted */
    DefWindowProc(h, WM_PAINT, 0, 0L);                       /* validates */
    CHECK(!PeekMessage(&msg, h, WM_PAINT, WM_PAINT, PM_REMOVE));

    /* Parent and child. */
    c = MakeLog(WS_CHILD | WS_VISIBLE, 50, 50, 60, 60, h, 1);
    UpdateWindow(h);
    Pump();
    gLogTags = TRUE;
    CHECK(!GetUpdateRect(c, NULL, FALSE));
    InvalidateRect(h, NULL, FALSE);
    CHECK(GetUpdateRect(c, NULL, FALSE));                    /* without WS_CLIPCHILDREN children are included */
    LogClear();
    Pump();
    CHECK(LogOrder("PAINT 1:PAINT"));
    LogClear();
    InvalidateRect(c, NULL, FALSE);
    CHECK(!GetUpdateRect(h, NULL, FALSE));
    Pump();
    CHECK(LogIs("1:PAINT"));
    Fill(h, RED);                                            /* paints over the child ... */
    EQ(At(c, 5, 5), RED);
    SetWindowLong(h, GWL_STYLE, GetWindowLong(h, GWL_STYLE) | WS_CLIPCHILDREN);
    Fill(c, 0L);
    Fill(h, RED);                                            /* ... and now around it */
    EQ(At(c, 5, 5), 0L);
    EQ(At(h, 49, 49), RED);
    SetRect(&r, 40, 40, 70, 70);
    LogClear();
    InvalidateRect(h, &r, FALSE);
    EQ(GetUpdateRgn(h, rgn, FALSE), SIMPLEREGION);           /* the child is left out when drawing, not here */
    Pump();

    /* RedrawWindow. */
    LogClear();
    CHECK(RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_NOCHILDREN | RDW_UPDATENOW));
    CHECK(LogIs("PAINT"));
    LogClear();
    RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    CHECK(LogOrder("PAINT ERASEBKGND 1:PAINT 1:ERASEBKGND") || LogHas("1:PAINT"));
    InvalidateRect(h, NULL, TRUE);
    RedrawWindow(h, NULL, NULL, RDW_VALIDATE | RDW_ALLCHILDREN);
    CHECK(!GetUpdateRect(h, NULL, FALSE) && !GetUpdateRect(c, NULL, FALSE));
    LogClear();
    RedrawWindow(h, NULL, NULL, RDW_INTERNALPAINT);
    Pump();
    CHECK(LogHas("PAINT"));                                  /* even with nothing to paint */
    gLogTags = FALSE;

    /* Hidden windows have no update region that would lead to WM_PAINT. */
    ShowWindow(c, SW_HIDE);
    Pump();
    LogClear();
    InvalidateRect(c, NULL, TRUE);
    Pump();
    CHECK(!LogHas("PAINT"));
    DestroyWindow(c);
    Pump();

    /* LockWindowUpdate, WM_SETREDRAW. */
    SendMessage(h, WM_SETREDRAW, FALSE, 0L);
    LogClear();
    InvalidateRect(h, NULL, TRUE);
    Pump();
    CHECK(!LogHas("PAINT"));
    SendMessage(h, WM_SETREDRAW, TRUE, 0L);
    InvalidateRect(h, NULL, TRUE);
    Pump();
    CHECK(LogHas("PAINT"));

    /* Scrolling moves pixels and uncovers a part that has to be painted. */
    Fill(h, RGB(255, 255, 255));
    dc = GetDC(h);
    SetRect(&r, 0, 0, 30, 30);
    FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    ReleaseDC(h, dc);
    ScrollWindow(h, 40, 0, NULL, NULL);
    EQ(At(h, 45, 5), 0L);
    CHECK(GetUpdateRect(h, &r, FALSE));
    GetClientRect(h, &r2);
    EQR(r, 0, 0, 40, r2.bottom);
    ValidateRect(h, NULL);
    SetRect(&r, 0, 100, 100, 150);
    ScrollWindow(h, 0, -10, &r, &r);
    GetUpdateRect(h, &r2, FALSE);
    EQR(r2, 0, 140, 100, 150);
    ValidateRect(h, NULL);
    EQ(ScrollWindowEx(h, 5, 0, NULL, NULL, rgn, &r2, 0), SIMPLEREGION);
    EQ(r2.right, 5);
    CHECK(!GetUpdateRect(h, NULL, FALSE));                   /* only reported without SW_INVALIDATE */
    dc = GetDC(h);
    SetRect(&r, 0, 0, 100, 100);
    CHECK(ScrollDC(dc, 0, 7, &r, &r, rgn, &r2));
    EQR(r2, 0, 0, 100, 7);
    ReleaseDC(h, dc);
    /* A pending update region moves along. */
    SetRect(&r, 50, 50, 60, 60);
    InvalidateRect(h, &r, FALSE);
    ScrollWindow(h, 0, 20, NULL, NULL);
    GetUpdateRgn(h, rgn, FALSE);
    CHECK(PtInRegion(rgn, 55, 75) && PtInRegion(rgn, 55, 5));
    ValidateRect(h, NULL);

    /* Making a window larger invalidates the new part; CS_HREDRAW is not set. */
    GetWindowRect(h, &r);
    GetClientRect(h, &r2);
    LogClear();
    SetWindowPos(h, NULL, 0, 0, r.right - r.left + 30, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    n = r2.right;
    CHECK(GetUpdateRect(h, &r, FALSE));
    CHECK(r.left >= n - 1 && r.right == n + 30);
    DeleteObject(rgn);
    DestroyWindow(h);
}

/* ---- device contexts of windows ------------------------------------------------------------------------ */
void TestGetDC(void)
{
    HWND h, c, own;
    HDC dc, dc2;
    HPEN pen;
    RECT r;
    WNDCLASS wc;
    int id;
    POINT pt;

    h = Shown(300, 250);
    dc = GetDC(h);
    CHECK(dc != NULL);
    EQ(GetMapMode(dc), MM_TEXT);
    EQ(GetBkColor(dc), 0xFFFFFFL);
    EQ(GetTextColor(dc), 0L);
    EQ(GetBkMode(dc), OPAQUE);
    EQ(GetROP2(dc), R2_COPYPEN);
    EQ(GetPolyFillMode(dc), ALTERNATE);
    EQ(GetStretchBltMode(dc), BLACKONWHITE);
    EQ(GetTextAlign(dc), TA_LEFT | TA_TOP | TA_NOUPDATECP);
    EQ(GetTextCharacterExtra(dc), 0);
    EQ(GetCurrentPosition(dc), 0L);
    EQ(GetBrushOrg(dc), 0L);
    CHECK(SelectObject(dc, GetStockObject(BLACK_PEN)) == GetStockObject(BLACK_PEN));
    CHECK(SelectObject(dc, GetStockObject(WHITE_BRUSH)) == GetStockObject(WHITE_BRUSH));
    CHECK(SelectObject(dc, GetStockObject(SYSTEM_FONT)) == GetStockObject(SYSTEM_FONT));
    GetClipBox(dc, &r);
    GetClientRect(h, &r);
    {
        RECT cb;
        EQ(GetClipBox(dc, &cb), SIMPLEREGION);
        CHECK(EqualRect(&cb, &r));
    }
    pt.x = pt.y = 0;
    ClientToScreen(h, &pt);
    EQ(GetDCOrg(dc), MAKELONG(pt.x, pt.y));
    CHECK(WindowFromPoint(pt) == h);

    /* A common DC is reset when it is given back. */
    SetTextColor(dc, RED);
    SetBkMode(dc, TRANSPARENT);
    SetMapMode(dc, MM_LOMETRIC);
    MoveTo(dc, 5, 5);
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    EQ(ReleaseDC(h, dc), 1);
    dc = GetDC(h);
    EQ(GetTextColor(dc), 0L);
    EQ(GetBkMode(dc), OPAQUE);
    EQ(GetMapMode(dc), MM_TEXT);
    EQ(GetCurrentPosition(dc), 0L);
    CHECK(SelectObject(dc, GetStockObject(WHITE_BRUSH)) == GetStockObject(WHITE_BRUSH));
    dc2 = GetDC(h);
    CHECK(dc2 != NULL && dc2 != dc);                         /* several at once */
    ReleaseDC(h, dc2);

    /* SaveDC and RestoreDC work as a stack. */
    id = SaveDC(dc);
    EQ(id, 1);
    SetTextColor(dc, RED);
    EQ(SaveDC(dc), 2);
    SetTextColor(dc, 0xFFL << 8);
    pen = CreatePen(PS_SOLID, 1, RED);
    SelectObject(dc, pen);
    CHECK(RestoreDC(dc, -1));
    EQ(GetTextColor(dc), RED);
    CHECK(SelectObject(dc, pen) == GetStockObject(BLACK_PEN));
    CHECK(SaveDC(dc) == 2);
    CHECK(RestoreDC(dc, 1));                                 /* skips the second */
    EQ(GetTextColor(dc), 0L);
    CHECK(!RestoreDC(dc, 1));
    CHECK(DeleteObject(pen));
    IntersectClipRect(dc, 0, 0, 10, 10);
    SaveDC(dc);
    IntersectClipRect(dc, 0, 0, 5, 5);
    RestoreDC(dc, -1);
    GetClipBox(dc, &r);
    EQR(r, 0, 0, 10, 10);
    ReleaseDC(h, dc);

    /* CS_OWNDC keeps everything. */
    _fmemset(&wc, 0, sizeof wc);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProc;
    wc.hInstance = ghInst;
    wc.lpszClassName = "ConformOwn";
    CHECK(RegisterClass(&wc));
    own = CreateWindow("ConformOwn", "", WS_CHILD | WS_VISIBLE, 10, 10, 50, 50, h, NULL, ghInst, NULL);
    dc = GetDC(own);
    SetTextColor(dc, RED);
    ReleaseDC(own, dc);
    CHECK(GetDC(own) == dc);
    EQ(GetTextColor(dc), RED);
    DestroyWindow(own);
    UnregisterClass("ConformOwn", ghInst);

    c = MakeLog(WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 10, 50, 40, h, 1);
    dc = GetDC(c);
    pt.x = pt.y = 0;
    ClientToScreen(c, &pt);
    EQ(GetDCOrg(dc), MAKELONG(pt.x, pt.y));
    ReleaseDC(c, dc);
    dc = GetWindowDC(c);                                     /* starts at the border */
    GetWindowRect(c, &r);
    EQ(GetDCOrg(dc), MAKELONG(r.left, r.top));
    {
        RECT cb;
        GetClipBox(dc, &cb);
        EQR(cb, 0, 0, 50, 40);
    }
    ReleaseDC(c, dc);
    dc = GetDC(NULL);
    GetClipBox(dc, &r);
    EQR(r, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    EQ(GetDeviceCaps(dc, HORZRES), GetSystemMetrics(SM_CXSCREEN));
    EQ(GetDeviceCaps(dc, TECHNOLOGY), DT_RASDISPLAY);
    CHECK(GetDeviceCaps(dc, RASTERCAPS) & RC_BITBLT);
    ReleaseDC(NULL, dc);
    DestroyWindow(h);
}
