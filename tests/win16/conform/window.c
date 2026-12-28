/* Creating, arranging, showing and focusing windows: the order of messages and the state behind them. */
#include "conform.h"
#include <string.h>

MODULE("window.c")

static char b[200];

/* ---- creation and destruction ------------------------------------------------------------------ */
void TestCreate(void)
{
    HWND h, c, c2;
    WNDCLASS wc;
    LONG style;
    static char param[] = "parameter";
    RECT r;

    LogClear();
    h = CreateWindow("ConformLog", "Title", WS_OVERLAPPEDWINDOW, 120, 90, 300, 200, NULL, NULL, ghInst, param);
    CHECK(h != NULL);
    CHECK(LogOrder("GETMINMAXINFO NCCREATE NCCALCSIZE CREATE"));
    /* The first WM_SIZE and WM_MOVE of an overlapped window come with its first ShowWindow. */
    CHECK(!LogHas("SIZE") && !LogHas("MOVE") && !LogHas("SHOWWINDOW") && !LogHas("ACTIVATE") && !LogHas("PAINT"));
    CHECK(gCreate.lpCreateParams == (LPVOID)param);
    CHECK(gCreate.x == 120 && gCreate.y == 90 && gCreate.cx == 300 && gCreate.cy == 200);
    CHECK(gCreate.hInstance == ghInst && gCreate.hwndParent == NULL);
    EQS(gCreate.lpszClass, "ConformLog");
    EQS(gCreate.lpszName, "Title");
    CHECK(IsWindow(h));
    CHECK(!IsWindowVisible(h));
    CHECK(IsWindowEnabled(h));
    style = GetWindowLong(h, GWL_STYLE);
    CHECK((style & (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME)) == (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME));
    CHECK(style & WS_CLIPSIBLINGS);                          /* added to every top-level window */
    CHECK(!(style & (WS_VISIBLE | WS_CHILD | WS_POPUP)));
    GetWindowRect(h, &r);
    EQR(r, 120, 90, 420, 290);
    LogClear();
    CHECK(DestroyWindow(h));
    CHECK(LogOrder("DESTROY NCDESTROY"));
    CHECK(!LogHas("CLOSE"));
    CHECK(!IsWindow(h));
    CHECK(!DestroyWindow(h));

    /* WM_CLOSE destroys through DefWindowProc. */
    h = MakeLog(WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, 0);
    LogClear();
    SendMessage(h, WM_CLOSE, 0, 0L);
    CHECK(LogOrder("CLOSE DESTROY NCDESTROY"));
    CHECK(!IsWindow(h));

    /* Default position and size. */
    h = CreateWindow("ConformLog", "", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, 0, CW_USEDEFAULT, 0, NULL, NULL, ghInst, NULL);
    GetWindowRect(h, &r);
    CHECK(r.left >= 0 && r.top >= 0 && r.right - r.left > 200 && r.bottom - r.top > 150);
    CHECK(gCreate.x == r.left && gCreate.cx == r.right - r.left);     /* the structure has the real numbers */
    DestroyWindow(h);

    /* A creation that fails. */
    gSwallow = WM_CREATE;
    gSwallowResult = -1;
    LogClear();
    h = MakeLog(WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, 0);
    CHECK(h == NULL);
    CHECK(LogOrder("NCCREATE CREATE DESTROY NCDESTROY"));
    gSwallow = WM_NCCREATE;
    gSwallowResult = 0;
    LogClear();
    h = MakeLog(WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, 0);
    CHECK(h == NULL);
    CHECK(LogHas("NCCREATE") && !LogHas("CREATE"));
    gSwallow = 0;
    CHECK(CreateWindow("NoSuchClass", "", 0, 0, 0, 10, 10, NULL, NULL, ghInst, NULL) == NULL);
    CHECK(CreateWindow("ConformLog", "", WS_CHILD, 0, 0, 10, 10, NULL, NULL, ghInst, NULL) == NULL);  /* no parent */

    /* Children. */
    h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, 0);
    gLogTags = TRUE;
    LogClear();
    c = MakeLog(WS_CHILD, 10, 20, 50, 40, h, 7);
    /* Unlike overlapped windows, children hear about their size at once. */
    CHECK(LogOrder("7:NCCREATE 7:NCCALCSIZE 7:CREATE 7:SIZE 7:MOVE PARENTNOTIFY"));
    CHECK(!LogHas("7:GETMINMAXINFO"));
    EQ(gLastLp[WM_SIZE], MAKELONG(50, 40));
    EQ(gLastLp[WM_MOVE], MAKELONG(10, 20));
    EQW(gLastWp[WM_PARENTNOTIFY], WM_CREATE);
    EQ(gLastLp[WM_PARENTNOTIFY], MAKELONG(c, 7));
    CHECK(gCreate.hwndParent == h);
    CHECK((UINT)gCreate.hMenu == 7);
    LogClear();
    c2 = CreateWindowEx(WS_EX_NOPARENTNOTIFY, "ConformLog", "", WS_CHILD, 0, 0, 5, 5, h, (HMENU)8, ghInst, NULL);
    CHECK(!LogHas("PARENTNOTIFY"));
    CHECK(GetWindowLong(c2, GWL_EXSTYLE) == WS_EX_NOPARENTNOTIFY);
    LogClear();
    DestroyWindow(c);
    CHECK(LogOrder("PARENTNOTIFY 7:DESTROY 7:NCDESTROY"));
    EQW(gLastWp[WM_PARENTNOTIFY], WM_DESTROY);
    EQ(gLastLp[WM_PARENTNOTIFY], MAKELONG(c, 7));
    LogClear();
    DestroyWindow(h);
    /* The parent hears of it first and while its children exist, WM_NCDESTROY comes last. */
    CHECK(LogOrder("DESTROY 8:DESTROY 8:NCDESTROY NCDESTROY"));
    CHECK(!IsWindow(c2));
    gLogTags = FALSE;

    /* Classes. */
    _fmemset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = LogProc;
    wc.hInstance = ghInst;
    wc.cbClsExtra = 6;
    wc.cbWndExtra = 8;
    wc.style = CS_DBLCLKS;
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "ConformExtra";
    CHECK(RegisterClass(&wc) >= 0xC000);
    EQW(RegisterClass(&wc), 0);                              /* the name is taken */
    _fmemset(&wc, 0, sizeof wc);
    CHECK(GetClassInfo(ghInst, "conformextra", &wc));
    CHECK(wc.cbClsExtra == 6 && wc.cbWndExtra == 8 && (wc.style & CS_DBLCLKS));
    CHECK(wc.hbrBackground == GetStockObject(LTGRAY_BRUSH));
    CHECK(!GetClassInfo(ghInst, "NoSuchClass", &wc));
    CHECK(GetClassInfo(NULL, "EDIT", &wc));
    h = CreateWindow("ConformExtra", "x", WS_OVERLAPPED, 0, 0, 50, 50, NULL, NULL, ghInst, NULL);
    EQ(GetWindowWord(h, 0), 0);
    EQ(GetWindowLong(h, 4), 0L);
    EQW(SetWindowWord(h, 0, 0x1111), 0);
    EQW(SetWindowWord(h, 0, 0x2222), 0x1111);
    EQ(SetWindowLong(h, 2, 0x44443333L), 0L);
    EQW(GetWindowWord(h, 2), 0x3333);
    EQW(GetWindowWord(h, 4), 0x4444);
    EQ(GetWindowLong(h, 0), 0x33332222L);
    EQW(SetClassWord(h, 4, 5), 0);
    EQW(GetClassWord(h, 4), 5);
    EQW(GetClassWord(h, GCW_CBWNDEXTRA), 8);
    EQW(GetClassWord(h, GCW_CBCLSEXTRA), 6);
    CHECK(GetClassWord(h, GCW_HMODULE) != 0);                /* module or instance? not known */
    CHECK((WNDPROC)GetClassLong(h, GCL_WNDPROC) == LogProc);
    CHECK((WNDPROC)GetWindowLong(h, GWL_WNDPROC) == LogProc);
    CHECK((HINSTANCE)GetWindowWord(h, GWW_HINSTANCE) == ghInst);
    EQ(GetClassName(h, b, sizeof b), 12);
    EQS(b, "ConformExtra");
    EQ(GetClassName(h, b, 5), 4);
    EQS(b, "Conf");
    CHECK(!UnregisterClass("ConformExtra", ghInst));         /* still in use */
    DestroyWindow(h);
    CHECK(UnregisterClass("ConformExtra", ghInst));
    CHECK(!GetClassInfo(ghInst, "ConformExtra", &wc));
    CHECK(CreateWindow("ConformExtra", "", 0, 0, 0, 9, 9, NULL, NULL, ghInst, NULL) == NULL);
}

/* ---- the window tree ----------------------------------------------------------------------------- */
static int nEnum;
static HWND aEnum[10];
static LPARAM lEnum;
BOOL CALLBACK _export CollectWindows(HWND h, LPARAM l)
{
    if (nEnum < 10) aEnum[nEnum] = h;
    nEnum++;
    lEnum = l;
    return nEnum < 1000;
}
BOOL CALLBACK _export FirstWindow(HWND h, LPARAM l) { nEnum++; return FALSE; }

void TestTree(void)
{
    HWND h, a, c, d, p, inner;
    int i, seen;
    POINT pt;
    RECT r;

    h = MakeLog(WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 300, 200, NULL, 0);
    a = MakeLog(WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, h, 1);
    c = MakeLog(WS_CHILD | WS_VISIBLE, 60, 0, 50, 50, h, 2);
    d = MakeLog(WS_CHILD, 120, 0, 50, 50, h, 3);
    inner = MakeLog(WS_CHILD | WS_VISIBLE, 5, 5, 20, 20, c, 4);

    /* New children go behind the older ones. */
    CHECK(GetTopWindow(h) == a);
    CHECK(GetWindow(h, GW_CHILD) == a);
    CHECK(GetWindow(a, GW_HWNDNEXT) == c);
    CHECK(GetNextWindow(c, GW_HWNDNEXT) == d);
    CHECK(GetWindow(d, GW_HWNDNEXT) == NULL);
    CHECK(GetWindow(d, GW_HWNDPREV) == c);
    CHECK(GetWindow(c, GW_HWNDFIRST) == a);
    CHECK(GetWindow(c, GW_HWNDLAST) == d);
    CHECK(GetWindow(c, GW_CHILD) == inner);
    CHECK(GetTopWindow(inner) == NULL);
    CHECK(GetParent(a) == h);
    CHECK(GetParent(h) == NULL);
    CHECK(GetParent(inner) == c);
    CHECK(IsChild(h, a));
    CHECK(IsChild(h, inner));
    CHECK(!IsChild(a, inner));
    CHECK(!IsChild(h, h));
    CHECK(!IsChild(a, h));
    CHECK(GetDlgItem(h, 2) == c);
    CHECK(GetDlgItem(h, 4) == NULL);                         /* direct children only */
    EQ(GetDlgCtrlID(d), 3);
    EQW(SetWindowWord(d, GWW_ID, 33), 3);
    CHECK(GetDlgItem(h, 33) == d);

    nEnum = 0;
    CHECK(EnumChildWindows(h, PROC(WNDENUMPROC, CollectWindows), 77L));
    EQ(nEnum, 4);
    CHECK(aEnum[0] == a && aEnum[1] == c && aEnum[2] == inner && aEnum[3] == d);   /* children of children, too */
    EQ(lEnum, 77);
    nEnum = 0;
    EnumChildWindows(h, PROC(WNDENUMPROC, FirstWindow), 0L);
    EQ(nEnum, 1);
    nEnum = 0;
    CHECK(EnumTaskWindows(GetCurrentTask(), PROC(WNDENUMPROC, CollectWindows), 0L));
    for (i = seen = 0; i < nEnum && i < 10; i++) seen += (aEnum[i] == h) + (aEnum[i] == ghMain) + 100 * (aEnum[i] == a);
    EQ(seen, 2);

    /* Owned windows. */
    p = MakeLog(WS_POPUP, 10, 10, 50, 50, h, 0);
    CHECK(GetWindow(p, GW_OWNER) == h);
    CHECK(GetParent(p) == h);
    CHECK(GetWindow(h, GW_OWNER) == NULL);
    CHECK(!IsChild(h, p));
    p = MakeLog(WS_POPUP, 10, 10, 50, 50, c, 0);             /* the owner is always a top-level window */
    CHECK(GetWindow(p, GW_OWNER) == h);

    CHECK(SetParent(inner, a) == c);
    CHECK(GetParent(inner) == a);
    CHECK(GetWindow(c, GW_CHILD) == NULL);
    GetWindowRect(inner, &r);
    pt.x = pt.y = 5;
    ClientToScreen(a, &pt);
    CHECK(r.left == pt.x && r.top == pt.y);                  /* same position in the new parent */

    /* Z-order of children. */
    CHECK(SetWindowPos(d, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
    CHECK(GetTopWindow(h) == d);
    SetWindowPos(d, a, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    CHECK(GetTopWindow(h) == a && GetWindow(a, GW_HWNDNEXT) == d);
    BringWindowToTop(c);
    CHECK(GetTopWindow(h) == c);
    SetWindowPos(c, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    CHECK(GetWindow(a, GW_HWNDLAST) == c);

    /* Points. */
    pt.x = 65; pt.y = 5;
    CHECK(ChildWindowFromPoint(h, pt) == c);
    pt.x = 125;
    CHECK(ChildWindowFromPoint(h, pt) == d);                 /* hidden ones count */
    pt.y = 100;
    CHECK(ChildWindowFromPoint(h, pt) == h);
    pt.x = -1;
    CHECK(ChildWindowFromPoint(h, pt) == NULL);
    pt.x = 65; pt.y = 45;
    ClientToScreen(h, &pt);
    CHECK(WindowFromPoint(pt) == c);
    pt.x += 60;
    CHECK(WindowFromPoint(pt) == h);                         /* here hidden ones do not count */
    EnableWindow(c, FALSE);
    pt.x -= 60;
    CHECK(WindowFromPoint(pt) == h);                         /* neither do disabled ones */
    EnableWindow(c, TRUE);
    pt.x = 3; pt.y = 4;
    MapWindowPoints(c, h, &pt, 1);
    CHECK(pt.x == 63 && pt.y == 4);
    MapWindowPoints(h, NULL, &pt, 1);
    ScreenToClient(h, &pt);
    CHECK(pt.x == 63 && pt.y == 4);

    CHECK(FindWindow("ConformLog", NULL) != NULL);
    SetWindowText(h, "Unique title 42");
    CHECK(FindWindow(NULL, "unique TITLE 42") == h);         /* case does not matter */
    CHECK(FindWindow("conformlog", "Unique title 42") == h);
    CHECK(FindWindow("ConformMain", "Unique title 42") == NULL);
    CHECK(FindWindow(NULL, "Unique title 4") == NULL);
    EQ(GetWindowTextLength(h), 15);
    EQ(GetWindowText(h, b, sizeof b), 15);
    EQ(GetWindowText(h, b, 7), 6);
    EQS(b, "Unique");
    LogClear();
    SetWindowText(h, "x");
    CHECK(LogHas("SETTEXT"));
    EQ(SendMessage(h, WM_GETTEXTLENGTH, 0, 0L), 1);
    EQ(SendMessage(h, WM_GETTEXT, sizeof b, (LPARAM)(LPSTR)b), 1);

    SetProp(h, "Conform1", (HANDLE)5);
    CHECK(GetProp(h, "CONFORM1") == (HANDLE)5);
    CHECK(GetProp(a, "Conform1") == NULL);
    SetProp(h, "Conform1", (HANDLE)6);
    CHECK(RemoveProp(h, "Conform1") == (HANDLE)6);
    CHECK(GetProp(h, "Conform1") == NULL);

    CHECK(GetDesktopWindow() != NULL);
    CHECK(GetParent(GetDesktopWindow()) == NULL);
    GetWindowRect(GetDesktopWindow(), &r);
    EQR(r, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    CHECK(!IsWindow(NULL));
    DestroyWindow(h);
    CHECK(!IsWindow(inner) && !IsWindow(p));                 /* owned windows go with their owner */
}

/* ---- SetWindowPos --------------------------------------------------------------------------------- */
#define SWP_STILL (SWP_NOZORDER | SWP_NOACTIVATE)

void TestWindowPos(void)
{
    HWND h, c, c2;
    HDWP hdwp;
    RECT r, rc;
    WINDOWPLACEMENT wp;

    h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, 0);
    ShowWindow(h, SW_SHOWNORMAL);
    UpdateWindow(h);
    Pump();

    LogClear();
    CHECK(SetWindowPos(h, NULL, 150, 120, 0, 0, SWP_NOSIZE | SWP_STILL));
    CHECK(LogOrder("WINDOWPOSCHANGING WINDOWPOSCHANGED MOVE"));
    CHECK(!LogHas("SIZE"));
    GetWindowRect(h, &r);
    EQR(r, 150, 120, 450, 320);
    GetClientRect(h, &rc);
    EQ(rc.left, 0);
    EQ(rc.top, 0);
    ClientToScreen(h, (POINT FAR *)&rc);
    EQ(gLastLp[WM_MOVE], MAKELONG(rc.left, rc.top));
    CHECK(gPosOut.x == 150 && gPosOut.y == 120 && (gPosOut.flags & SWP_NOSIZE) && gPosOut.hwnd == h);

    LogClear();
    SetWindowPos(h, NULL, 0, 0, 320, 210, SWP_NOMOVE | SWP_STILL);
    CHECK(LogOrder("WINDOWPOSCHANGING NCCALCSIZE WINDOWPOSCHANGED SIZE"));
    CHECK(!LogHas("MOVE"));
    EQW(gLastWp[WM_SIZE], SIZE_RESTORED);
    GetClientRect(h, &rc);
    EQ(gLastLp[WM_SIZE], MAKELONG(rc.right, rc.bottom));
    CHECK(gPosOut.cx == 320 && gPosOut.cy == 210 && (gPosOut.flags & SWP_NOMOVE));

    LogClear();
    SetWindowPos(h, NULL, 150, 120, 320, 210, SWP_STILL);    /* where it is already */
    CHECK(LogHas("WINDOWPOSCHANGING") && !LogHas("SIZE") && !LogHas("MOVE") && !LogHas("PAINT"));

    LogClear();
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_STILL | SWP_DRAWFRAME);
    CHECK(LogHas("NCCALCSIZE") && LogHas("NCPAINT") && !LogHas("SIZE") && !LogHas("MOVE"));

    /* Without DefWindowProc for WM_WINDOWPOSCHANGED there is no WM_SIZE. */
    gSwallow = WM_WINDOWPOSCHANGED;
    gSwallowResult = 0;
    LogClear();
    SetWindowPos(h, NULL, 0, 0, 300, 200, SWP_NOMOVE | SWP_STILL);
    CHECK(LogHas("WINDOWPOSCHANGED") && !LogHas("SIZE"));
    gSwallow = 0;

    /* Hiding and showing. */
    LogClear();
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_STILL | SWP_HIDEWINDOW);
    CHECK(!IsWindowVisible(h));
    CHECK(!LogHas("SHOWWINDOW"));                            /* that comes from ShowWindow only */
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_STILL | SWP_SHOWWINDOW);
    CHECK(IsWindowVisible(h));
    Pump();

    /* MoveWindow in client coordinates of the parent, with and without repainting. */
    c = MakeLog(WS_CHILD | WS_VISIBLE, 10, 10, 50, 50, h, 1);
    c2 = MakeLog(WS_CHILD | WS_VISIBLE, 100, 10, 50, 50, h, 2);
    UpdateWindow(h);
    UpdateWindow(c);
    UpdateWindow(c2);
    Pump();
    gLogTags = TRUE;
    LogClear();
    CHECK(MoveWindow(c, 20, 30, 60, 40, TRUE));
    CHECK(LogOrder("1:WINDOWPOSCHANGING 1:WINDOWPOSCHANGED"));
    Pump();                                                  /* whether MoveWindow updates at once is not known */
    CHECK(LogHas("1:PAINT"));
    EQ(gLastLp[WM_SIZE], MAKELONG(60, 40));
    EQ(gLastLp[WM_MOVE], MAKELONG(20, 30));
    GetWindowRect(c, &r);
    ScreenToClient(h, (POINT FAR *)&r.left);
    ScreenToClient(h, (POINT FAR *)&r.right);
    EQR(r, 20, 30, 80, 70);
    Pump();
    LogClear();
    MoveWindow(c, 25, 30, 60, 40, FALSE);
    CHECK(!LogHas("1:PAINT") && !LogHas("1:ERASEBKGND") && !LogHas("ERASEBKGND"));
    gLogTags = FALSE;

    hdwp = BeginDeferWindowPos(2);
    CHECK(hdwp != NULL);
    hdwp = DeferWindowPos(hdwp, c, NULL, 0, 0, 30, 30, SWP_NOZORDER | SWP_NOACTIVATE);
    hdwp = DeferWindowPos(hdwp, c2, NULL, 40, 0, 30, 30, SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(c, &r);
    EQ(r.right - r.left, 60);                                /* nothing happened yet */
    CHECK(EndDeferWindowPos(hdwp));
    GetWindowRect(c, &r);
    EQ(r.right - r.left, 30);
    GetWindowRect(c2, &r);
    ScreenToClient(h, (POINT FAR *)&r);
    EQ(r.left, 40);

    /* The outer size for a wanted client area. */
    SetRect(&r, 0, 0, 200, 100);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    MoveWindow(h, 100, 100, r.right - r.left, r.bottom - r.top, TRUE);
    GetClientRect(h, &rc);
    EQR(rc, 0, 0, 200, 100);
    SetRect(&r, 10, 20, 30, 40);
    AdjustWindowRect(&r, WS_CHILD, FALSE);
    EQR(r, 10, 20, 30, 40);                                  /* no border, nothing to add */
    AdjustWindowRect(&r, WS_CHILD | WS_BORDER, FALSE);
    EQR(r, 10 - GetSystemMetrics(SM_CXBORDER), 20 - GetSystemMetrics(SM_CYBORDER), 30 + GetSystemMetrics(SM_CXBORDER),
        40 + GetSystemMetrics(SM_CYBORDER));

    /* A child with border and scroll bars. */
    DestroyWindow(c);
    c = MakeLog(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL, 0, 0, 100, 80, h, 1);
    GetClientRect(c, &rc);
    /* Scroll bar and border may share a line of pixels. */
    NEAR_(rc.right, 100 - 2 * GetSystemMetrics(SM_CXBORDER) - GetSystemMetrics(SM_CXVSCROLL), 1);
    NEAR_(rc.bottom, 80 - 2 * GetSystemMetrics(SM_CYBORDER) - GetSystemMetrics(SM_CYHSCROLL), 1);
    ShowScrollBar(c, SB_VERT, FALSE);
    CHECK(!(GetWindowLong(c, GWL_STYLE) & WS_VSCROLL));
    GetClientRect(c, &r);
    CHECK(r.right > rc.right && r.bottom == rc.bottom);
    SetScrollRange(c, SB_HORZ, 10, 50, FALSE);
    EQ(SetScrollPos(c, SB_HORZ, 30, TRUE), 10);
    EQ(GetScrollPos(c, SB_HORZ), 30);
    EQ(SetScrollPos(c, SB_HORZ, 99, TRUE), 30);
    EQ(GetScrollPos(c, SB_HORZ), 50);                        /* held within the range */
    GetScrollRange(c, SB_HORZ, &r.left, &r.top);
    CHECK(r.left == 10 && r.top == 50);

    CHECK(GetSystemMetrics(SM_CXSCREEN) > 0);
    wp.length = sizeof wp;
    CHECK(GetWindowPlacement(h, &wp));
    EQW(wp.showCmd, SW_SHOWNORMAL);
    GetWindowRect(h, &r);
    CHECK(EqualRect(&wp.rcNormalPosition, &r));
    SetRect(&wp.rcNormalPosition, 130, 140, 330, 300);
    CHECK(SetWindowPlacement(h, &wp));
    GetWindowRect(h, &r);
    EQR(r, 130, 140, 330, 300);
    DestroyWindow(h);
}

/* ---- showing, minimizing, maximizing ---------------------------------------------------------------- */
void TestShow(void)
{
    HWND h, c, p;
    RECT r, r2;

    h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, 0);
    LogClear();
    CHECK(!ShowWindow(h, SW_SHOWNORMAL));                    /* it was hidden */
    CHECK(LogOrder("SHOWWINDOW NCACTIVATE ACTIVATE SETFOCUS"));
    CHECK(LogOrder("SHOWWINDOW SIZE MOVE"));
    CHECK(LogOrder("NCPAINT ERASEBKGND"));
    CHECK(!LogHas("PAINT"));
    EQ(LogCount("SIZE"), 1);
    EQ(LogCount("SHOWWINDOW"), 1);
    EQW(gLastWp[WM_SHOWWINDOW], 1);
    EQ(gLastLp[WM_SHOWWINDOW], 0L);
    EQW(gLastWp[WM_ACTIVATE], WA_ACTIVE);
    EQW(gLastWp[WM_SIZE], SIZE_RESTORED);
    GetClientRect(h, &r);
    EQ(gLastLp[WM_SIZE], MAKELONG(r.right, r.bottom));
    CHECK(GetActiveWindow() == h);
    CHECK(GetFocus() == h);
    LogClear();
    UpdateWindow(h);
    CHECK(LogIs("PAINT"));                                   /* the background was erased before */
    LogClear();
    UpdateWindow(h);
    CHECK(LogIs(""));
    CHECK(ShowWindow(h, SW_SHOWNORMAL));                     /* it was visible */
    CHECK(!LogHas("SHOWWINDOW") && !LogHas("SIZE"));

    LogClear();
    ShowWindow(h, SW_HIDE);
    CHECK(LogHas("SHOWWINDOW"));
    EQW(gLastWp[WM_SHOWWINDOW], 0);
    CHECK(LogOrder("SHOWWINDOW NCACTIVATE ACTIVATE KILLFOCUS"));
    CHECK(!IsWindowVisible(h));
    CHECK(GetActiveWindow() != h);
    LogClear();
    ShowWindow(h, SW_SHOWNA);
    CHECK(IsWindowVisible(h) && !LogHas("ACTIVATE") && GetActiveWindow() != h);
    EQ(LogCount("SIZE"), 0);                                 /* only the first time */
    ShowWindow(h, SW_SHOW);
    CHECK(GetActiveWindow() == h);
    Pump();

    GetWindowRect(h, &r);
    LogClear();
    ShowWindow(h, SW_MINIMIZE);
    CHECK(IsIconic(h));
    CHECK(IsWindowVisible(h));
    CHECK(GetWindowLong(h, GWL_STYLE) & WS_MINIMIZE);
    CHECK(LogHas("SIZE"));
    EQW(gLastWp[WM_SIZE], SIZE_MINIMIZED);
    CHECK(GetActiveWindow() != h);
    LogClear();
    ShowWindow(h, SW_RESTORE);
    CHECK(LogHas("QUERYOPEN"));
    CHECK(!IsIconic(h));
    EQW(gLastWp[WM_SIZE], SIZE_RESTORED);
    CHECK(GetActiveWindow() == h);
    GetWindowRect(h, &r2);
    CHECK(EqualRect(&r, &r2));
    LogClear();
    ShowWindow(h, SW_SHOWMAXIMIZED);
    CHECK(IsZoomed(h));
    CHECK(LogOrder("GETMINMAXINFO WINDOWPOSCHANGING WINDOWPOSCHANGED"));
    EQW(gLastWp[WM_SIZE], SIZE_MAXIMIZED);
    GetWindowRect(h, &r2);
    CHECK(r2.right - r2.left > r.right - r.left && r2.bottom - r2.top > r.bottom - r.top);
    ShowWindow(h, SW_SHOWNORMAL);
    CHECK(!IsZoomed(h));
    GetWindowRect(h, &r2);
    CHECK(EqualRect(&r, &r2));
    ShowWindow(h, SW_SHOWMINNOACTIVE);
    CHECK(IsIconic(h));
    gSwallow = WM_QUERYOPEN;                                 /* a program that stays an icon */
    gSwallowResult = 0;
    ShowWindow(h, SW_RESTORE);
    CHECK(IsIconic(h));
    gSwallow = 0;
    CHECK(OpenIcon(h));
    CHECK(!IsIconic(h));

    /* Children hear when their parent goes away, but stay "visible" themselves. */
    c = MakeLog(WS_CHILD | WS_VISIBLE, 0, 0, 20, 20, h, 1);
    CHECK(IsWindowVisible(c));
    ShowWindow(h, SW_HIDE);
    CHECK(!IsWindowVisible(c));
    CHECK(GetWindowLong(c, GWL_STYLE) & WS_VISIBLE);
    ShowWindow(h, SW_SHOW);

    p = MakeLog(WS_POPUP | WS_VISIBLE, 10, 10, 50, 50, h, 0);
    LogClear();
    ShowOwnedPopups(h, FALSE);
    CHECK(!IsWindowVisible(p));
    EQ(gLastLp[WM_SHOWWINDOW], (LONG)SW_PARENTCLOSING);
    ShowOwnedPopups(h, TRUE);
    CHECK(IsWindowVisible(p));

    LogClear();
    CHECK(!EnableWindow(h, FALSE));                          /* was not disabled */
    CHECK(LogHas("ENABLE"));
    EQW(gLastWp[WM_ENABLE], 0);
    CHECK(!IsWindowEnabled(h));
    CHECK(GetWindowLong(h, GWL_STYLE) & WS_DISABLED);
    CHECK(IsWindowEnabled(c));                               /* only its own state counts */
    CHECK(EnableWindow(h, TRUE));
    LogClear();
    EnableWindow(h, TRUE);
    CHECK(!LogHas("ENABLE"));
    DestroyWindow(h);
}

/* ---- activation and focus ------------------------------------------------------------------------------ */
void TestFocus(void)
{
    HWND h, h2, a, c;

    h = MakeLog(WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, 0);
    ShowWindow(h, SW_SHOWNORMAL);
    a = MakeLog(WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, h, 1);
    c = MakeLog(WS_CHILD | WS_VISIBLE, 60, 0, 50, 50, h, 2);
    Pump();
    gLogTags = TRUE;
    CHECK(GetFocus() == h);
    LogClear();
    CHECK(SetFocus(a) == h);
    CHECK(LogIs("KILLFOCUS 1:SETFOCUS"));
    CHECK((HWND)gLastWp[WM_KILLFOCUS] == a);
    CHECK((HWND)gLastWp[WM_SETFOCUS] == h);
    LogClear();
    CHECK(SetFocus(c) == a);
    CHECK(LogIs("1:KILLFOCUS 2:SETFOCUS"));
    LogClear();
    CHECK(SetFocus(c) == c);
    CHECK(LogIs(""));
    CHECK(SetFocus(NULL) == c);
    CHECK(GetFocus() == NULL);
    SetFocus(a);

    /* Another window of the program. */
    h2 = MakeLog(WS_OVERLAPPEDWINDOW, 200, 200, 200, 100, NULL, 0);
    LogClear();
    ShowWindow(h2, SW_SHOWNORMAL);
    CHECK(LogOrder("NCACTIVATE ACTIVATE NCACTIVATE ACTIVATE 1:KILLFOCUS SETFOCUS"));
    CHECK(!LogHas("ACTIVATEAPP"));                           /* the same program */
    CHECK(GetActiveWindow() == h2);
    LogClear();
    CHECK(SetActiveWindow(h) == h2);
    CHECK(GetActiveWindow() == h);
    CHECK(LogOrder("ACTIVATE ACTIVATE"));
    /* DefWindowProc gives the focus to the window itself, not to the child that had it. */
    CHECK(GetFocus() == h);
    SetActiveWindow(h2);
    LogClear();
    SetFocus(c);                                             /* a child of the other window */
    CHECK(GetActiveWindow() == h);
    CHECK(GetFocus() == c);
    CHECK(LogOrder("NCACTIVATE ACTIVATE 2:SETFOCUS"));
    gLogTags = FALSE;

    SetActiveWindow(h2);
    LogClear();
    DestroyWindow(h2);
    CHECK(LogOrder("NCACTIVATE ACTIVATE DESTROY NCDESTROY"));
    CHECK(GetActiveWindow() != NULL);

    CHECK(GetCapture() == NULL);
    CHECK(SetCapture(a) == NULL);
    CHECK(GetCapture() == a);
    CHECK(SetCapture(c) == a);
    ReleaseCapture();
    CHECK(GetCapture() == NULL);

    /* The focus of a destroyed child goes away. */
    SetFocus(a);
    DestroyWindow(a);
    CHECK(GetFocus() != a);
    DestroyWindow(h);
}
