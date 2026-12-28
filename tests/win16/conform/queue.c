/* Message queue, timers, hooks, clipboard, and the small functions of USER. */
#include "conform.h"
#include <string.h>

MODULE("queue.c")

static char b[300];

static HWND Plain(void)
{
    HWND h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, 0);
    ShowWindow(h, SW_SHOWNORMAL);
    UpdateWindow(h);
    Pump();
    return h;
}

/* Waits until the predicate message was dispatched to a log window or the time is over. */
static BOOL WaitLog(LPSTR name, int count, DWORD ms)
{
    DWORD t = GetTickCount();
    while (LogCount(name) < count) {
        if (GetTickCount() - t > ms) return FALSE;
        Pump();
    }
    return TRUE;
}

void TestQueue(void)
{
    HWND h, c;
    MSG msg;
    DWORD t;

    h = Plain();
    /* Posted messages arrive in order. */
    CHECK(PostMessage(h, WM_USER + 1, 1, 10L));
    PostMessage(h, WM_USER + 2, 2, 20L);
    PostMessage(h, WM_USER + 3, 3, 30L);
    CHECK(PeekMessage(&msg, h, 0, 0, PM_NOREMOVE));
    CHECK(msg.message == WM_USER + 1 && msg.hwnd == h && msg.wParam == 1 && msg.lParam == 10L);
    CHECK(PeekMessage(&msg, h, 0, 0, PM_REMOVE) && msg.message == WM_USER + 1);     /* it was still there */
    CHECK(PeekMessage(&msg, h, WM_USER + 3, WM_USER + 3, PM_REMOVE) && msg.wParam == 3);   /* a filter skips others */
    CHECK(GetMessage(&msg, NULL, 0, 0));
    CHECK(msg.message == WM_USER + 2);
    CHECK(!PeekMessage(&msg, h, WM_USER, WM_USER + 99, PM_REMOVE));
    CHECK(!PostMessage((HWND)1, WM_USER, 0, 0L));
    CHECK(!PeekMessage(&msg, NULL, WM_USER, WM_USER + 99, PM_REMOVE));

    /* Messages without a window. */
    CHECK(PostAppMessage(GetCurrentTask(), WM_USER + 9, 9, 0L));
    CHECK(GetMessage(&msg, NULL, 0, 0));
    CHECK(msg.hwnd == NULL && msg.message == WM_USER + 9);
    CHECK(PostMessage(NULL, WM_USER + 8, 8, 0L));
    CHECK(PeekMessage(&msg, NULL, 0, 0, PM_REMOVE) && msg.hwnd == NULL && msg.message == WM_USER + 8);

    /* WM_QUIT ends GetMessage and comes after what was posted before. */
    PostMessage(h, WM_USER + 1, 0, 0L);
    PostQuitMessage(17);
    CHECK(GetMessage(&msg, NULL, 0, 0) && msg.message == WM_USER + 1);
    CHECK(!GetMessage(&msg, NULL, 0, 0));
    CHECK(msg.message == WM_QUIT && msg.wParam == 17);
    CHECK(!PeekMessage(&msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE));      /* once only */

    /* SendMessage calls the procedure directly and passes everything through. */
    gSwallow = WM_USER + 5;
    gSwallowResult = 0x12345678L;
    EQ(SendMessage(h, WM_USER + 5, 0, 0L), 0x12345678L);
    EQ(SendDlgItemMessage(h, 1, WM_USER + 5, 0, 0L), 0L);    /* no such child */
    gSwallow = 0;
    CHECK(!InSendMessage());
    EQ(CallWindowProc(LogProc, h, WM_USER + 6, 0, 0L), 0L);
    EQ(DefWindowProc(h, WM_USER + 7, 0, 0L), 0L);
    CHECK(SendMessage((HWND)2, WM_USER, 0, 0L) == 0L);

    /* Messages of a destroyed window disappear. */
    c = MakeLog(WS_CHILD, 0, 0, 10, 10, h, 1);
    PostMessage(c, WM_USER + 1, 0, 0L);
    DestroyWindow(c);
    CHECK(!PeekMessage(&msg, NULL, WM_USER, WM_USER + 99, PM_REMOVE));

    PostMessage(h, WM_USER, 0, 0L);
    CHECK(HIWORD(GetQueueStatus(QS_ALLINPUT)) & QS_POSTMESSAGE);
    t = GetTickCount();
    GetMessage(&msg, NULL, 0, 0);
    CHECK(msg.time <= GetTickCount() && t - msg.time < 2000);
    EQ(GetMessageTime(), msg.time);
    EQ(GetMessagePos(), MAKELONG(msg.pt.x, msg.pt.y));
    EQ(GetMessageExtraInfo(), 0L);

    /* Keyboard messages are translated to characters. */
    msg.hwnd = h;
    msg.message = WM_KEYDOWN;
    msg.wParam = 'A';
    msg.lParam = 0x001E0001L;
    CHECK(TranslateMessage(&msg));
    CHECK(PeekMessage(&msg, h, WM_CHAR, WM_CHAR, PM_REMOVE));
    EQW(msg.wParam, 'a');
    msg.message = WM_KEYDOWN;
    msg.wParam = VK_F5;
    msg.lParam = 0x003F0001L;
    TranslateMessage(&msg);
    CHECK(!PeekMessage(&msg, h, WM_CHAR, WM_CHAR, PM_REMOVE));

    /* DefWindowProc: Alt+F4 asks to close, F10 is a system key. */
    LogClear();
    gSwallow = WM_CLOSE;
    SendMessage(h, WM_SYSCOMMAND, SC_CLOSE, 0L);
    CHECK(LogIs("SYSCOMMAND CLOSE"));
    gSwallow = 0;
    EQ(SendMessage(h, WM_QUERYENDSESSION, 0, 0L), 1);
    EQ(SendMessage(h, WM_QUERYOPEN, 0, 0L), 1);
    EQ(SendMessage(h, WM_GETDLGCODE, 0, 0L), 0);
    EQ(SendMessage(h, WM_NCACTIVATE, 1, 0L), 1);
    DestroyWindow(h);
}

static int nProc;
static UINT idProc;
static UINT msgProc;
static BOOL bTimeOk;
void CALLBACK _export TimerProc(HWND h, UINT msg, UINT id, DWORD time)
{
    nProc++;
    idProc = id;
    msgProc = msg;
    bTimeOk = GetTickCount() - time < 1000;
}

void TestTimers(void)
{
    HWND h = Plain();
    DWORD t;
    UINT id;
    MSG msg;

    CHECK(SetTimer(h, 5, 60, NULL));
    LogClear();
    t = GetTickCount();
    CHECK(WaitLog("TIMER", 1, 3000));
    CHECK(GetTickCount() - t >= 40);                         /* the clock ticks every 55 ms */
    EQW(gLastWp[WM_TIMER], 5);
    EQ(gLastLp[WM_TIMER], 0L);
    CHECK(WaitLog("TIMER", 3, 3000));                        /* it repeats */
    CHECK(KillTimer(h, 5));
    CHECK(!KillTimer(h, 5));
    while (PeekMessage(&msg, NULL, WM_TIMER, WM_TIMER, PM_REMOVE)) ;
    LogClear();
    t = GetTickCount();
    while (GetTickCount() - t < 150) Pump();
    CHECK(!LogHas("TIMER"));

    /* Missed ticks are not collected. */
    SetTimer(h, 6, 55, NULL);
    t = GetTickCount();
    while (GetTickCount() - t < 300) ;
    CHECK(PeekMessage(&msg, NULL, WM_TIMER, WM_TIMER, PM_REMOVE));
    CHECK(!PeekMessage(&msg, NULL, WM_TIMER, WM_TIMER, PM_REMOVE));
    KillTimer(h, 6);

    /* With a procedure: DispatchMessage calls it, the window hears nothing. */
    id = SetTimer(NULL, 0, 60, PROC(TIMERPROC, TimerProc));
    CHECK(id != 0);
    nProc = 0;
    LogClear();
    t = GetTickCount();
    while (!nProc && GetTickCount() - t < 3000) Pump();
    CHECK(nProc >= 1);
    EQ(idProc, id);
    EQ(msgProc, WM_TIMER);
    CHECK(bTimeOk);
    CHECK(!LogHas("TIMER"));
    CHECK(KillTimer(NULL, id));
    DestroyWindow(h);
}

/* ---- hooks --------------------------------------------------------------------------------------------- */
static HHOOK hHook, hHook2;
static int nHook, nHook2, nBlock, codeLast;
static UINT msgHook;
static char szHooks[200];

LRESULT CALLBACK _export CallWndHook(int code, WPARAM wp, LPARAM lp)
{
    /* lParam, wParam, message, window: in this order in memory. */
    struct CWP { LPARAM lParam; WPARAM wParam; UINT message; HWND hwnd; } FAR *p = (struct CWP FAR *)lp;
    if (code >= 0) { nHook++; msgHook = p->message; }
    return CallNextHookEx(hHook, code, wp, lp);
}
LRESULT CALLBACK _export GetMsgHook(int code, WPARAM wp, LPARAM lp)
{
    MSG FAR *m = (MSG FAR *)lp;
    if (code >= 0 && m->message == WM_USER + 40) { nHook++; m->message = WM_USER + 41; }
    return CallNextHookEx(hHook, code, wp, lp);
}
LRESULT CALLBACK _export GetMsgHook2(int code, WPARAM wp, LPARAM lp)
{
    nHook2++;
    return CallNextHookEx(hHook2, code, wp, lp);
}
LRESULT CALLBACK _export FilterHook(int code, WPARAM wp, LPARAM lp)
{
    codeLast = code;
    nHook++;
    return 1;
}
LRESULT CALLBACK _export CbtHook(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0 && lstrlen(szHooks) < 180) wsprintf(szHooks + lstrlen(szHooks), "%d ", code);
    if (code == nBlock && code >= 0) return 1;
    return CallNextHookEx(hHook, code, wp, lp);
}

void TestHooks(void)
{
    HWND h = Plain();
    HTASK task = GetCurrentTask();
    MSG msg;
    HWND c;

    hHook = SetWindowsHookEx(WH_CALLWNDPROC, PROC(HOOKPROC, CallWndHook), ghInst, task);
    CHECK(hHook != NULL);
    nHook = 0;
    SendMessage(h, WM_USER + 33, 0, 0L);
    EQ(nHook, 1);
    EQ(msgHook, WM_USER + 33);
    CHECK(UnhookWindowsHookEx(hHook));
    CHECK(!UnhookWindowsHookEx(hHook));
    SendMessage(h, WM_USER + 33, 0, 0L);
    EQ(nHook, 1);

    hHook = SetWindowsHookEx(WH_GETMESSAGE, PROC(HOOKPROC, GetMsgHook), ghInst, task);
    hHook2 = SetWindowsHookEx(WH_GETMESSAGE, PROC(HOOKPROC, GetMsgHook2), ghInst, task);
    nHook = nHook2 = 0;
    PostMessage(h, WM_USER + 40, 0, 0L);
    CHECK(PeekMessage(&msg, h, WM_USER, WM_USER + 99, PM_REMOVE));
    EQ(msg.message, WM_USER + 41);                           /* changed by the hook */
    CHECK(nHook == 1 && nHook2 == 1);                        /* both in the chain */
    UnhookWindowsHookEx(hHook2);
    UnhookWindowsHookEx(hHook);

    hHook = SetWindowsHookEx(WH_MSGFILTER, PROC(HOOKPROC, FilterHook), ghInst, task);
    nHook = 0;
    CHECK(CallMsgFilter(&msg, 0x1234));
    EQ(nHook, 1);
    EQ(codeLast, 0x1234);
    UnhookWindowsHookEx(hHook);
    CHECK(!CallMsgFilter(&msg, 0x1234));

    hHook = SetWindowsHookEx(WH_CBT, PROC(HOOKPROC, CbtHook), ghInst, task);
    nBlock = -1;
    szHooks[0] = 0;
    c = MakeLog(WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, h, 1);
    EQS(szHooks, "3 ");                                      /* HCBT_CREATEWND */
    szHooks[0] = 0;
    SetFocus(c);
    EQS(szHooks, "9 ");                                      /* HCBT_SETFOCUS */
    szHooks[0] = 0;
    MoveWindow(c, 1, 1, 10, 10, TRUE);
    EQS(szHooks, "");                                        /* HCBT_MOVESIZE is for the user's moves */
    DestroyWindow(c);
    CHECK(_fstrstr(szHooks, "4 ") != NULL);                  /* HCBT_DESTROYWND */
    szHooks[0] = 0;
    SetActiveWindow(ghMain);
    CHECK(_fstrstr(szHooks, "5 ") != NULL);                  /* HCBT_ACTIVATE */
    szHooks[0] = 0;
    ShowWindow(h, SW_MINIMIZE);
    CHECK(_fstrstr(szHooks, "1 ") != NULL);                  /* HCBT_MINMAX */
    nBlock = 3;
    CHECK(MakeLog(WS_CHILD, 0, 0, 10, 10, h, 1) == NULL);    /* the hook forbids it */
    nBlock = 4;
    CHECK(!DestroyWindow(h));
    CHECK(IsWindow(h));
    nBlock = -1;
    UnhookWindowsHookEx(hHook);
    DestroyWindow(h);
}

/* ---- clipboard -------------------------------------------------------------------------------------------- */
static HGLOBAL TextBlock(LPSTR s)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, lstrlen(s) + 1);
    lstrcpy(GlobalLock(h), s);
    GlobalUnlock(h);
    return h;
}

void TestClipboard(void)
{
    HWND h = Plain(), h2;
    HGLOBAL g;
    LPSTR p;
    UINT fmt = RegisterClipboardFormat("ConformData");
    static UINT aPri[3];
    HWND viewer;

    CHECK(OpenClipboard(h));
    CHECK(GetOpenClipboardWindow() == h);
    CHECK(EmptyClipboard());
    CHECK(GetClipboardOwner() == h);
    EQ(CountClipboardFormats(), 0);
    EQ(EnumClipboardFormats(0), 0);
    g = TextBlock("clip text");
    CHECK(SetClipboardData(CF_TEXT, g) == g);
    CHECK(SetClipboardData(fmt, TextBlock("private")) != NULL);
    CHECK(CloseClipboard());
    CHECK(!CloseClipboard());
    CHECK(IsClipboardFormatAvailable(CF_TEXT));
    CHECK(IsClipboardFormatAvailable(fmt));
    CHECK(!IsClipboardFormatAvailable(CF_BITMAP));
    aPri[0] = CF_BITMAP;
    aPri[1] = fmt;
    aPri[2] = CF_TEXT;
    EQW(GetPriorityClipboardFormat(aPri, 3), fmt);
    EQ(GetPriorityClipboardFormat(aPri, 1), -1);
    CHECK(GetClipboardData(CF_TEXT) == NULL);                /* it is not open */

    OpenClipboard(h);
    g = GetClipboardData(CF_TEXT);
    CHECK(g != NULL);
    p = GlobalLock(g);
    EQS(p, "clip text");
    GlobalUnlock(g);
    EQ(EnumClipboardFormats(0), CF_TEXT);                    /* in the order they were set */
    EQ(EnumClipboardFormats(CF_TEXT), fmt);
    g = GetClipboardData(CF_OEMTEXT);                        /* converted when asked for */
    CHECK(g != NULL);
    CHECK(GetClipboardData(CF_BITMAP) == NULL);
    CloseClipboard();

    /* Data on demand. */
    LogClear();
    OpenClipboard(h);
    EmptyClipboard();
    CHECK(LogHas("DESTROYCLIPBOARD"));                       /* h owned the old contents */
    SetClipboardData(fmt, NULL);
    CloseClipboard();
    CHECK(IsClipboardFormatAvailable(fmt));
    LogClear();
    h2 = Plain();
    OpenClipboard(h2);
    LogClear();
    GetClipboardData(fmt);
    CHECK(LogHas("RENDERFORMAT"));
    EQW(gLastWp[WM_RENDERFORMAT], fmt);
    CloseClipboard();
    LogClear();
    DestroyWindow(h);
    CHECK(LogHas("RENDERALLFORMATS"));                       /* the owner leaves with data outstanding */
    CHECK(GetClipboardOwner() == NULL);

    /* Viewers. */
    LogClear();
    viewer = SetClipboardViewer(h2);
    CHECK(LogHas("DRAWCLIPBOARD"));                          /* once at the start */
    CHECK(GetClipboardViewer() == h2);
    LogClear();
    OpenClipboard(ghMain);
    EmptyClipboard();
    SetClipboardData(CF_TEXT, TextBlock("x"));
    CHECK(!LogHas("DRAWCLIPBOARD"));
    CloseClipboard();
    CHECK(LogHas("DRAWCLIPBOARD"));
    ChangeClipboardChain(h2, viewer);
    CHECK(GetClipboardViewer() == viewer);
    OpenClipboard(ghMain);
    EmptyClipboard();
    CloseClipboard();
    DestroyWindow(h2);
}

/* ---- odds and ends ------------------------------------------------------------------------------------------ */
void TestMisc(void)
{
    RECT a, c, r;
    POINT pt;
    HWND h;
    COLORREF col;
    int idx, i, n;
    BYTE keys[256];
    UINT u;

    SetRect(&a, 10, 20, 30, 40);
    EQR(a, 10, 20, 30, 40);
    CopyRect(&c, &a);
    CHECK(EqualRect(&a, &c));
    InflateRect(&c, 5, -5);
    EQR(c, 5, 25, 35, 35);
    OffsetRect(&c, -5, 10);
    EQR(c, 0, 35, 30, 45);
    CHECK(IntersectRect(&r, &a, &c));
    EQR(r, 10, 35, 30, 40);
    CHECK(UnionRect(&r, &a, &c));
    EQR(r, 0, 20, 30, 45);
    SetRect(&c, 100, 100, 110, 110);
    CHECK(!IntersectRect(&r, &a, &c));
    EQR(r, 0, 0, 0, 0);
    SetRect(&c, 30, 20, 40, 40);                             /* touching is not overlapping */
    CHECK(!IntersectRect(&r, &a, &c));
    SetRectEmpty(&c);
    CHECK(IsRectEmpty(&c));
    CHECK(UnionRect(&r, &a, &c));                            /* an empty rectangle adds nothing */
    CHECK(EqualRect(&r, &a));
    SetRect(&c, 10, 10, 10, 20);
    CHECK(IsRectEmpty(&c));
    SetRect(&c, 20, 10, 10, 20);
    CHECK(IsRectEmpty(&c));
    pt.x = 10; pt.y = 20;
    CHECK(PtInRect(&a, pt));                                 /* left and top belong to it ... */
    pt.x = 30;
    CHECK(!PtInRect(&a, pt));                                /* ... right and bottom do not */
    pt.x = 29; pt.y = 39;
    CHECK(PtInRect(&a, pt));
    SetRect(&c, 5, 15, 35, 30);
    CHECK(SubtractRect(&r, &a, &c));
    EQR(r, 10, 30, 30, 40);
    SetRect(&c, 15, 25, 20, 30);                             /* a hole cannot be expressed */
    SubtractRect(&r, &a, &c);
    CHECK(EqualRect(&r, &a));

    EQ(MulDiv(100, 3, 2), 150);
    EQ(MulDiv(1, 1, 2), 1);                                  /* rounds up at the half */
    EQ(MulDiv(-7, 1, 2), -4);
    EQ(MulDiv(30000, 30000, 30000), 30000);
    EQ(MulDiv(1, 1, 0), -32768);

    col = GetSysColor(COLOR_BTNFACE);
    idx = COLOR_BTNFACE;
    {
        COLORREF now = RGB(1, 2, 3);
        SetSysColors(1, &idx, &now);
        EQ(GetSysColor(COLOR_BTNFACE), now);
        SetSysColors(1, &idx, &col);
    }
    EQ(GetSysColor(COLOR_BTNFACE), col);

    CHECK(GetSystemMetrics(SM_CXICON) == 32 && GetSystemMetrics(SM_CYICON) == 32);
    CHECK(GetSystemMetrics(SM_CXCURSOR) == 32 && GetSystemMetrics(SM_CYCURSOR) == 32);
    CHECK(GetSystemMetrics(SM_CXBORDER) == 1 && GetSystemMetrics(SM_CYBORDER) == 1);
    CHECK(GetSystemMetrics(SM_CXFULLSCREEN) <= GetSystemMetrics(SM_CXSCREEN));
    CHECK(GetSystemMetrics(SM_CXDOUBLECLK) > 0);
    EQ(GetSystemMetrics(-1), 0);
    EQ(GetSystemMetrics(100), 0);

    n = 0;
    CHECK(SystemParametersInfo(SPI_GETBORDER, 0, &n, 0));
    CHECK(n >= 0 && n < 50);
    CHECK(SystemParametersInfo(SPI_GETKEYBOARDSPEED, 0, &n, 0));
    CHECK(SystemParametersInfo(SPI_ICONHORIZONTALSPACING, 0, &n, 0));
    CHECK(n >= 32 && n < 300);
    {
        LOGFONT lf;
        lf.lfFaceName[0] = 0;
        CHECK(SystemParametersInfo(SPI_GETICONTITLELOGFONT, sizeof lf, &lf, 0));
        CHECK(lf.lfFaceName[0] != 0);
    }

    CHECK(GetDoubleClickTime() >= 100 && GetDoubleClickTime() <= 2000);
    CHECK(!SwapMouseButton(FALSE));
    GetCursorPos(&pt);
    SetCursorPos(200, 150);
    GetCursorPos(&pt);
    CHECK(pt.x == 200 && pt.y == 150);
    SetRect(&a, 100, 100, 120, 120);
    ClipCursor(&a);
    GetCursorPos(&pt);
    CHECK(PtInRect(&a, pt));
    GetClipCursor(&r);
    CHECK(EqualRect(&r, &a));
    ClipCursor(NULL);
    i = ShowCursor(FALSE);
    EQ(ShowCursor(TRUE), i + 1);
    {
        HCURSOR w = LoadCursor(NULL, IDC_WAIT), old = SetCursor(w);
        CHECK(GetCursor() == w);
        CHECK(SetCursor(old) == w);
    }

    GetKeyboardState(keys);
    keys[VK_SHIFT] = 0x80;
    keys[VK_CAPITAL] = 1;
    SetKeyboardState(keys);
    CHECK(GetKeyState(VK_SHIFT) < 0);
    CHECK(GetKeyState(VK_CAPITAL) & 1);
    keys[VK_SHIFT] = 0;
    keys[VK_CAPITAL] = 0;
    SetKeyboardState(keys);
    CHECK(GetKeyState(VK_SHIFT) >= 0);
    u = 0;
    CHECK(ToAscii('A', 0x1E, keys, (DWORD FAR *)b, 0) == 1);
    EQ(b[0], 'a');

    h = Plain();
    CreateCaret(h, NULL, 2, 12);
    SetCaretPos(33, 44);
    GetCaretPos(&pt);
    CHECK(pt.x == 33 && pt.y == 44);
    ShowCaret(h);
    HideCaret(h);
    DestroyCaret();
    CHECK(GetCaretBlinkTime() > 100);

    /* FlashWindow returns whether the window was active. */
    SetActiveWindow(h);
    CHECK(FlashWindow(h, TRUE));
    FlashWindow(h, FALSE);
    CHECK(GetLastActivePopup(h) == h);
    DestroyWindow(h);

    SetErrorMode(SetErrorMode(0));
    u = GetFreeSystemResources(GFSR_USERRESOURCES);
    CHECK(u > 0 && u <= 100);
    u = GetFreeSystemResources(GFSR_GDIRESOURCES);
    CHECK(u > 0 && u <= 100);
}
