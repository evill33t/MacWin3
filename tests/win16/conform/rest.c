/* The functions that the other modules pass by: the ...Ex family, templates in memory, dialog keys, bounds,
 * resource handlers, selectors, faults. */
#define USECOMM                 /* this WINDOWS.H leaves out the serial ports otherwise */
#include "conform.h"
#include <string.h>
#include <dos.h>

MODULE("rest.c")

static char b[300];

/* ---- the Ex functions return their result through a pointer ------------------------------------------- */
void TestEx(void)
{
    HDC s = GetDC(NULL), dc = CreateCompatibleDC(s);
    HBITMAP bm = CreateCompatibleBitmap(s, 100, 100), old = SelectObject(dc, bm);
    POINT pt;
    SIZE sz, s2;
    DWORD e;
    RECT r;
    HFONT f, of;
    KERNINGPAIR kp[4];
    RASTERIZER_STATUS rs;
    int n;

    ReleaseDC(NULL, s);
    CHECK(SetWindowOrgEx(dc, 5, 6, &pt));
    CHECK(pt.x == 0 && pt.y == 0);
    CHECK(OffsetWindowOrgEx(dc, 2, -3, &pt));
    CHECK(pt.x == 5 && pt.y == 6);
    CHECK(GetWindowOrgEx(dc, &pt));
    CHECK(pt.x == 7 && pt.y == 3);
    EQ(GetWindowOrg(dc), MAKELONG(7, 3));
    CHECK(SetWindowOrgEx(dc, 0, 0, NULL));                   /* nobody has to ask for the old value */
    CHECK(SetViewportOrgEx(dc, 10, 20, &pt));
    CHECK(OffsetViewportOrgEx(dc, 1, 1, &pt));
    CHECK(pt.x == 10 && pt.y == 20);
    CHECK(GetViewportOrgEx(dc, &pt));
    CHECK(pt.x == 11 && pt.y == 21);
    EQ(GetViewportOrg(dc), MAKELONG(11, 21));
    SetViewportOrg(dc, 0, 0);
    SetMapMode(dc, MM_ANISOTROPIC);
    CHECK(SetWindowExtEx(dc, 100, 50, &sz));
    CHECK(SetViewportExtEx(dc, 200, 300, &sz));
    CHECK(GetWindowExtEx(dc, &sz));
    CHECK(sz.cx == 100 && sz.cy == 50);
    CHECK(ScaleWindowExtEx(dc, 1, 2, 3, 1, &sz));
    CHECK(sz.cx == 100 && sz.cy == 50);
    GetWindowExtEx(dc, &sz);
    CHECK(sz.cx == 50 && sz.cy == 150);
    CHECK(ScaleViewportExtEx(dc, 3, 2, 1, 3, &sz));
    GetViewportExtEx(dc, &sz);
    CHECK(sz.cx == 300 && sz.cy == 100);
    SetMapMode(dc, MM_TEXT);
    MoveTo(dc, 3, 4);
    CHECK(MoveToEx(dc, 30, 40, &pt));
    CHECK(pt.x == 3 && pt.y == 4);
    CHECK(GetCurrentPositionEx(dc, &pt));
    CHECK(pt.x == 30 && pt.y == 40);
    SetBrushOrg(dc, 3, 5);
    CHECK(GetBrushOrgEx(dc, &pt));
    CHECK(pt.x == 3 && pt.y == 5);
    e = GetTextExtent(dc, "Extent", 6);
    CHECK(GetTextExtentPoint(dc, "Extent", 6, &sz));
    CHECK(sz.cx == (int)LOWORD(e) && sz.cy == (int)HIWORD(e));
    CHECK(SetBitmapDimensionEx(bm, 12, 34, &s2));
    CHECK(s2.cx == 0 && s2.cy == 0);
    CHECK(GetBitmapDimensionEx(bm, &s2));
    CHECK(s2.cx == 12 && s2.cy == 34);

    /* The rectangle around everything that was drawn. */
    SetBoundsRect(dc, NULL, DCB_ENABLE | DCB_RESET);
    EQ(GetBoundsRect(dc, &r, 0) & DCB_SET, DCB_RESET);       /* empty */
    PatBlt(dc, 10, 20, 5, 5, BLACKNESS);
    PatBlt(dc, 40, 30, 10, 10, BLACKNESS);
    EQ(GetBoundsRect(dc, &r, DCB_RESET) & DCB_SET, DCB_SET);
    CHECK(r.left <= 10 && r.left > 0 && r.top <= 20 && r.top > 0 && r.right >= 50 && r.right < 70 && r.bottom >= 40 && r.bottom < 60);
    EQ(GetBoundsRect(dc, &r, 0) & DCB_SET, DCB_RESET);
    SetBoundsRect(dc, NULL, DCB_DISABLE);

    f = CreateFont(-40, 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, OUT_TT_ONLY_PRECIS, 0, 0, VARIABLE_PITCH | FF_SWISS, "Arial");
    of = SelectObject(dc, f);
    n = GetKerningPairs(dc, 0, NULL);
    CHECK(n >= 0);
    if (n > 4) {
        EQ(GetKerningPairs(dc, 4, kp), 4);
        CHECK(kp[0].wFirst >= 32 && kp[0].wSecond >= 32 && kp[0].iKernAmount != 0);
    }
    SelectObject(dc, of);
    DeleteObject(f);
    rs.nSize = sizeof rs;
    CHECK(GetRasterizerCaps(&rs, sizeof rs));
    CHECK((rs.wFlags & (TT_AVAILABLE | TT_ENABLED)) == (TT_AVAILABLE | TT_ENABLED));
    GetAspectRatioFilterEx(dc, &sz);
    CHECK(sz.cx == 0 && sz.cy == 0);

    {   /* Two squares in one region, the second with a hole. */
        static POINT p[] = {{0, 0}, {10, 0}, {10, 10}, {0, 10}, {20, 0}, {40, 0}, {40, 20}, {20, 20}, {25, 5}, {35, 5}, {35, 15}, {25, 15}};
        static int c[] = {4, 4, 4};
        HRGN g = CreatePolyPolygonRgn(p, c, 3, ALTERNATE);
        CHECK(g != NULL);
        CHECK(PtInRegion(g, 5, 5) && PtInRegion(g, 22, 2) && !PtInRegion(g, 15, 5) && !PtInRegion(g, 30, 10));
        DeleteObject(g);
        g = CreateEllipticRgnIndirect(&r);
        CHECK(g != NULL);
        DeleteObject(g);
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bm);
}

/* ---- windows ---------------------------------------------------------------------------------------------- */
static int nProps, nTops;
static BOOL bFound;
BOOL CALLBACK _export PropProc(HWND h, LPCSTR name, HANDLE data)
{
    if (HIWORD(name) && lstrcmp(name, "ConfProp") == 0) bFound = data == (HANDLE)77;
    nProps++;
    return TRUE;
}
BOOL CALLBACK _export TopProc(HWND h, LPARAM l) { nTops++; if (h == (HWND)LOWORD(l)) bFound = TRUE; return TRUE; }
LRESULT CALLBACK _export OtherProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_USER) return 4711L;
    return DefWindowProc(h, msg, wp, lp);
}

void TestWindows2(void)
{
    HWND h = MakeLog(WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_VISIBLE, 50, 50, 300, 200, NULL, 0), h2, list;
    HMENU m;
    RECT r, r2;
    HDC dc;
    DCB dcb;
    int n;
    UINT u;
    LONG old;

    SetProp(h, "ConfProp", (HANDLE)77);
    nProps = 0;
    bFound = FALSE;
    CHECK(EnumProps(h, PROC(PROPENUMPROC, PropProc)) != -1);
    CHECK(nProps == 1 && bFound);
    RemoveProp(h, "ConfProp");
    EQ(EnumProps(h, PROC(PROPENUMPROC, PropProc)), -1);

    bFound = FALSE;
    CHECK(EnumWindows(PROC(WNDENUMPROC, TopProc), (LPARAM)(DWORD)(UINT)h));
    CHECK(bFound && nTops >= 2);

    m = CreateMenu();
    AppendMenu(m, MF_STRING, 9, "Item");
    SetMenu(h, m);
    CHECK(HiliteMenuItem(h, m, 9, MF_BYCOMMAND | MF_HILITE));
    CHECK(GetMenuState(m, 9, MF_BYCOMMAND) & MF_HILITE);
    HiliteMenuItem(h, m, 0, MF_BYPOSITION | MF_UNHILITE);
    CHECK(!(GetMenuState(m, 9, MF_BYCOMMAND) & MF_HILITE));

    CHECK(EnableScrollBar(h, SB_VERT, ESB_DISABLE_BOTH));
    CHECK(!EnableScrollBar(h, SB_VERT, ESB_DISABLE_BOTH));   /* no change */
    CHECK(EnableScrollBar(h, SB_VERT, ESB_ENABLE_BOTH));

    /* A new procedure for the class is for windows made from now on. */
    old = SetClassLong(h, GCL_WNDPROC, (LONG)(WNDPROC)OtherProc);
    CHECK(old != 0L);
    h2 = CreateWindow("ConformLog", "", WS_POPUP, 0, 0, 5, 5, NULL, NULL, ghInst, NULL);
    EQ(SendMessage(h2, WM_USER, 0, 0L), 4711L);
    CHECK(SendMessage(h, WM_USER, 0, 0L) != 4711L);
    SetClassLong(h, GCL_WNDPROC, old);
    DestroyWindow(h2);

    CHECK(LockWindowUpdate(h));
    CHECK(!LockWindowUpdate(ghMain));                        /* one at a time */
    LockWindowUpdate(NULL);
    dc = GetDCEx(h, NULL, DCX_CACHE | DCX_WINDOW);
    CHECK(dc != NULL);
    GetWindowRect(h, &r);
    EQ(GetDCOrg(dc), MAKELONG(r.left, r.top));
    ReleaseDC(h, dc);

    SetRect(&r, 0, 0, 100, 100);
    r2 = r;
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    AdjustWindowRectEx(&r2, WS_OVERLAPPEDWINDOW, FALSE, 0L);
    CHECK(EqualRect(&r, &r2));
    AdjustWindowRectEx(&r2, WS_OVERLAPPEDWINDOW, TRUE, 0L);
    CHECK(r2.top < r.top);

    CloseWindow(h);
    CHECK(IsIconic(h));
    OpenIcon(h);
    CHECK(!IsIconic(h));

    u = GetDoubleClickTime();
    SetDoubleClickTime(321);
    EQ(GetDoubleClickTime(), 321);
    SetDoubleClickTime(u);
    u = GetCaretBlinkTime();
    SetCaretBlinkTime(400);
    EQ(GetCaretBlinkTime(), 400);
    SetCaretBlinkTime(u);
    EQ(GetAsyncKeyState(VK_F9), 0);
    Pump();
    CHECK(!GetInputState());
    EQ(GetKeyboardType(0), 4);
    EQ(GetKeyboardType(2), 12);
    EQ(OemKeyScan('a'), 0x1EL);
    CHECK(!IsDBCSLeadByte(0x81));

    /* Lists of files. */
    list = CreateWindow("LISTBOX", "", WS_CHILD | LBS_HASSTRINGS | LBS_SORT, 0, 0, 50, 50, h, (HMENU)30, ghInst, NULL);
    wsprintf(b, "%s*.EXE", (LPSTR)gDir);
    CHECK(DlgDirList(h, b, 30, 0, 0));
    EQS(b, "*.EXE");                                         /* the path was cut off */
    n = (int)SendMessage(list, LB_FINDSTRING, (WPARAM)-1, (LPARAM)(LPSTR)"conform.exe");
    CHECK(n >= 0);
    SendMessage(list, LB_SETCURSEL, n, 0L);
    CHECK(!DlgDirSelectEx(h, b, sizeof b, 30));              /* a file, not a directory */
    CHECK(lstrcmpi(b, "CONFORM.EXE") == 0);
    SendMessage(list, LB_RESETCONTENT, 0, 0L);
    CHECK((int)SendMessage(list, LB_DIR, DDL_DRIVES | DDL_EXCLUSIVE, (LPARAM)(LPSTR)"*.*") >= 0);
    SendMessage(list, LB_GETTEXT, 0, (LPARAM)(LPSTR)b);
    CHECK(b[0] == '[' && b[1] == '-' && b[3] == '-' && b[4] == ']');
    SendMessage(list, LB_SETCURSEL, 0, 0L);
    CHECK(DlgDirSelectEx(h, b, sizeof b, 30));
    CHECK(b[1] == ':' && b[2] == 0);
    list = CreateWindow("COMBOBOX", "", WS_CHILD | CBS_SIMPLE | CBS_HASSTRINGS, 0, 0, 50, 90, h, (HMENU)31, ghInst, NULL);
    lstrcpy(b, "*.EXE");
    CHECK(DlgDirListComboBox(h, b, 31, 0, 0));
    n = (int)SendMessage(list, CB_FINDSTRING, (WPARAM)-1, (LPARAM)(LPSTR)"conform.exe");
    CHECK(n >= 0);
    SendMessage(list, CB_SETCURSEL, n, 0L);
    CHECK(!DlgDirSelectComboBoxEx(h, b, sizeof b, 31));
    CHECK(lstrcmpi(b, "CONFORM.EXE") == 0);

    EQ(BuildCommDCB("COM2:9600,e,7,2", &dcb), 0);
    CHECK(dcb.Id == 1 && dcb.BaudRate == 9600 && dcb.Parity == EVENPARITY && dcb.ByteSize == 7 && dcb.StopBits == TWOSTOPBITS);
    CHECK(BuildCommDCB("LPX:nonsense", &dcb) != 0);
    CHECK(OpenComm("COM99", 128, 128) < 0);
    DestroyWindow(h);
}

/* ---- dialogs: keys, templates in memory ------------------------------------------------------------------------ */
static int nInit, nCommand;
BOOL CALLBACK _export KeyDlg(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) { nInit = (int)lp; return TRUE; }
    if (msg == WM_COMMAND) nCommand = wp;
    if (msg == WM_TIMER) { EndDialog(h, 55); return TRUE; }
    return FALSE;
}
BOOL CALLBACK _export TimerDlg(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) { nInit = (int)lp; SetTimer(h, 1, 10, NULL); return TRUE; }
    return KeyDlg(h, msg, wp, lp);
}

static BOOL Key(HWND dlg, UINT vk, BOOL shift)
{
    MSG m;
    BYTE keys[256];
    BOOL r;
    GetKeyboardState(keys);
    keys[VK_SHIFT] = (BYTE)(shift ? 0x80 : 0);
    SetKeyboardState(keys);
    m.hwnd = GetFocus();
    m.message = WM_KEYDOWN;
    m.wParam = vk;
    m.lParam = 1L;
    m.time = GetTickCount();
    m.pt.x = m.pt.y = 0;
    r = IsDialogMessage(dlg, &m);
    keys[VK_SHIFT] = 0;
    SetKeyboardState(keys);
    return r;
}
#define FOCUS() GetDlgCtrlID(GetFocus())

void TestDialogKeys(void)
{
    HWND d;
    HRSRC rc = FindResource(ghInst, "FONTED", RT_DIALOG);
    HGLOBAL res = LoadResource(ghInst, rc), copy;
    LPVOID p, q;
    DWORD cb = SizeofResource(ghInst, rc);
    MSG m;

    p = LockResource(res);
    nInit = 0;
    d = CreateDialogIndirectParam(ghInst, p, ghMain, PROC(DLGPROC, KeyDlg), 1234L);
    UnlockResource(res);
    CHECK(d != NULL);
    EQ(nInit, 1234);
    ShowWindow(d, SW_SHOW);
    EQ(FOCUS(), 11);                                         /* the first control with WS_TABSTOP */
    CHECK(Key(d, VK_TAB, FALSE));
    EQ(FOCUS(), 12);
    Key(d, VK_TAB, FALSE);
    EQ(FOCUS(), 13);
    Key(d, VK_TAB, TRUE);
    EQ(FOCUS(), 12);
    Key(d, VK_TAB, FALSE);
    CheckRadioButton(d, 21, 23, 22);
    /* The next stop is the group of radio buttons. All of AUTORADIOBUTTON have a tab stop only when checked. */
    SetFocus(GetDlgItem(d, 22));
    Key(d, VK_RIGHT, FALSE);
    EQ(FOCUS(), 23);
    CHECK(IsDlgButtonChecked(d, 23) && !IsDlgButtonChecked(d, 22));
    Key(d, VK_DOWN, FALSE);
    EQ(FOCUS(), 21);                                         /* around within the group */
    CHECK(IsDlgButtonChecked(d, 21));
    Key(d, VK_LEFT, FALSE);
    EQ(FOCUS(), 23);

    /* Enter presses the default button, or the button with the focus. */
    SetFocus(GetDlgItem(d, 11));
    nCommand = 0;
    Key(d, VK_RETURN, FALSE);
    EQ(nCommand, IDOK);
    SendMessage(d, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(d, IDCANCEL), 1L);
    EQ(FOCUS(), IDCANCEL);
    EQW(SendDlgItemMessage(d, IDCANCEL, WM_GETDLGCODE, 0, 0L) & DLGC_DEFPUSHBUTTON, DLGC_DEFPUSHBUTTON);
    EQW(SendDlgItemMessage(d, IDOK, WM_GETDLGCODE, 0, 0L) & DLGC_DEFPUSHBUTTON, 0);
    nCommand = 0;
    Key(d, VK_RETURN, FALSE);
    EQ(nCommand, IDCANCEL);
    nCommand = 0;
    SendMessage(d, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(d, 11), 1L);
    EQW(SendDlgItemMessage(d, IDOK, WM_GETDLGCODE, 0, 0L) & DLGC_DEFPUSHBUTTON, DLGC_DEFPUSHBUTTON);
    Key(d, VK_ESCAPE, FALSE);
    EQ(nCommand, IDCANCEL);
    SendMessage(d, DM_SETDEFID, IDCANCEL, 0L);
    EQ(SendMessage(d, DM_GETDEFID, 0, 0L), MAKELONG(IDCANCEL, DC_HASDEFID));
    SendMessage(d, DM_SETDEFID, IDOK, 0L);

    /* A message for another window is not for the dialog. */
    m.hwnd = ghMain;
    m.message = WM_USER;
    m.wParam = 0;
    m.lParam = 0L;
    CHECK(!IsDialogMessage(d, &m));
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, 11), FALSE) == GetDlgItem(d, 12));
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, 11), TRUE) == GetDlgItem(d, IDCANCEL));
    CHECK(GetNextDlgGroupItem(d, GetDlgItem(d, 23), FALSE) == GetDlgItem(d, 21));
    CHECK(GetNextDlgGroupItem(d, GetDlgItem(d, 21), TRUE) == GetDlgItem(d, 23));
    DestroyWindow(d);

    /* A template in a block of the program, and the loop of a modal dialog. */
    copy = GlobalAlloc(GMEM_MOVEABLE, cb);
    p = LockResource(res);
    q = GlobalLock(copy);
    _fmemcpy(q, p, (size_t)cb);
    GlobalUnlock(copy);
    UnlockResource(res);
    FreeResource(res);
    nInit = 0;
    EQ(DialogBoxIndirectParam(ghInst, copy, ghMain, PROC(DLGPROC, TimerDlg), 99L), 55);
    EQ(nInit, 99);
    CHECK(IsWindowEnabled(ghMain));
    GlobalFree(copy);
}

/* ---- KERNEL ---------------------------------------------------------------------------------------------------------- */
static int nLoads;
HGLOBAL CALLBACK _export ResHandler(HGLOBAL h, HINSTANCE inst, HRSRC rc)
{
    LPSTR p;
    nLoads++;
    if (!h) h = GlobalAlloc(GMEM_MOVEABLE, 20);
    p = GlobalLock(h);
    lstrcpy(p, "made up");
    GlobalUnlock(h);
    return h;
}

static int nFaults;
void _interrupt _far DivideFault(unsigned es, unsigned ds, unsigned di, unsigned si, unsigned bp, unsigned sp, unsigned bx,
                                 unsigned dx, unsigned cx, unsigned ax, unsigned ip, unsigned cs, unsigned flags)
{
    nFaults++;
    ax = 4242;
    ip += 2;                                                 /* past "div cx" */
}

static void SetVector(void (_interrupt _far *f)())           /* the Windows library has no _dos_setvect */
{
    _asm {
        push ds
        lds dx, f
        mov ax, 2500h
        int 21h
        pop ds
    }
}

void TestSystem2(void)
{
    HRSRC rc;
    HGLOBAL h;
    LPSTR p;
    UINT sel, al;
    DWORD dos;
    static BYTE code[] = {0xB8, 0x34, 0x12, 0xCB};           /* mov ax,1234h / retf */
    RSRCHDLRPROC prev;
    void (_interrupt _far *oldInt)();
    int quot;
    SEGINFO si;

    prev = SetResourceHandler(ghInst, "CUSTOM", PROC(RSRCHDLRPROC, ResHandler));
    rc = FindResource(ghInst, "THING", "CUSTOM");
    CHECK(rc != NULL);
    h = LoadResource(ghInst, rc);
    CHECK(nLoads >= 1);
    p = LockResource(h);
    EQS(p, "made up");
    UnlockResource(h);
    FreeResource(h);

    /* Code in a data segment runs through an alias. */
    al = AllocDStoCSAlias((UINT)HIWORD((LPVOID)code));
    CHECK(al != 0);
    EQ(((int (FAR PASCAL *)(void))MAKELP(al, LOWORD((LPVOID)code)))(), 0x1234);
    FreeSelector(al);
    sel = AllocSelector((UINT)HIWORD((LPVOID)code));
    CHECK(sel != 0);
    EQ(*(BYTE FAR *)MAKELP(sel, LOWORD((LPVOID)code)), 0xB8);
    CHECK(PrestoChangoSelector(sel, sel) != 0);              /* data becomes code */
    CHECK(IsBadWritePtr(MAKELP(sel, LOWORD((LPVOID)code)), 1));
    FreeSelector(sel);

    dos = GlobalDosAlloc(100L);
    CHECK(dos != 0L);
    EQ(GetSelectorBase(LOWORD(dos)), (LONG)HIWORD(dos) << 4);
    CHECK(GetSelectorBase(LOWORD(dos)) < 0x100000L);
    EQ(GlobalDosFree(LOWORD(dos)), 0);

    h = GlobalAlloc(GMEM_MOVEABLE, 70000L);
    p = GlobalLock(h);
    CHECK(!IsBadHugeReadPtr(p, 70000L));
    CHECK(IsBadHugeReadPtr(p, 300000L));
    GlobalUnlock(h);
    GlobalFix(h);
    GlobalUnfix(h);
    p = GlobalWire(h);
    CHECK(p != NULL);
    CHECK(GlobalUnWire(h) || GlobalFlags(h) == 0);
    GlobalFree(h);
    CHECK(LocalShrink(NULL, 0) > 1000);
    EQW(GetExpWinVer(ghInst), 0x030A);
    si.cbAlloc = 0;
    GetCodeInfo((FARPROC)TestSystem2, &si);
    CHECK(si.cbAlloc > 100);

    /* A program may handle a division by zero itself. */
    oldInt = _dos_getvect(0);
    SetVector((void (_interrupt _far *)())DivideFault);
    quot = 0;
    _asm {
        mov ax, 7
        xor dx, dx
        xor cx, cx
        div cx
        mov quot, ax
    }
    EQ(nFaults, 1);
    EQ(quot, 4242);
    SetVector(oldInt);
}
