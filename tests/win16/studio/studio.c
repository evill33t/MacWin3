/* studio - a drawing toy with the user interface tricks of early nineties shareware: splash screen, tool bar
 * with home-made tool tips, owner-drawn and bitmap menus, custom check marks, owner-drawn list boxes, a
 * subclassed edit control, a superclassed button, a private resource type and drawing on the screen DC.
 * What cannot be seen in a picture goes to OutputDebugString as "studio: ..." lines.
 */
#define STRICT
#include <windows.h>
#include <windowsx.h>
#include <memory.h>
#include "studio.h"

#define COLORS  8
#define TOOLS   8
#define BTN     24
#define BARH    (BTN + 8)
#define TIPID   7
#define SPLASHID 8

static HINSTANCE hInst;
static HWND hMain, hBar, hTip, hSplash;
static HBITMAP hTools, hArrow, hPat[4], hChecked, hUnchecked;
static char aNames[COLORS][12];
static COLORREF aRgb[COLORS] = { RGB(220,20,60), RGB(255,140,0), RGB(255,215,0), RGB(0,128,0), RGB(0,128,128),
                                 RGB(0,0,205), RGB(138,43,226), RGB(112,128,144) };
static LPCSTR aFaces[3] = { "Times New Roman", "Arial", "Courier New" };
static LPCSTR aTips[TOOLS] = { "New page", "Fill", "Dot", "Line", "Add", "Checker", "Valley", "Ring" };
static int iColor = 5, iPattern, iFont, iTool = 3;
static BOOL fMark;
static WNDPROC lpfnEdit, lpfnButton;
static int cMeasure, cDraw;
static POINT ptFrom, ptTo;
static BOOL fDrag;

static void Say(LPCSTR fmt, ...)
{
    char sz[160];
    lstrcpy(sz, "studio: ");
    wvsprintf(sz + 8, fmt, (LPSTR)(&fmt + 1));
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

static void LoadNames(void)
{
    HRSRC hr = FindResource(hInst, "Swatches", "SWATCH");
    HGLOBAL hg = LoadResource(hInst, hr);
    LPSTR p = (LPSTR)LockResource(hg);
    int i;
    for (i = 0; i < COLORS && *p; i++) {
        lstrcpy(aNames[i], p);
        p += lstrlen(p) + 1;
    }
    UnlockResource(hg);
    FreeResource(hg);
    Say("%d names, last %s", i, (LPSTR)aNames[COLORS - 1]);
}

/* ---- splash screen ---- */
LRESULT CALLBACK _export SplashProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    RECT rc;
    HFONT hf;
    LOGFONT lf;
    int i;
    switch (m) {
    case WM_PAINT:
        BeginPaint(h, &ps);
        GetClientRect(h, &rc);
        for (i = 0; i < 32; i++) {
            RECT r;
            HBRUSH hb = CreateSolidBrush(RGB(0, 0, 255 - i * 6));
            SetRect(&r, 0, MulDiv(rc.bottom, i, 32), rc.right, MulDiv(rc.bottom, i + 1, 32));
            FillRect(ps.hdc, &r, hb);
            DeleteObject(hb);
        }
        _fmemset(&lf, 0, sizeof lf);
        lf.lfHeight = -36;
        lf.lfWeight = FW_BOLD;
        lf.lfItalic = 1;
        lstrcpy(lf.lfFaceName, "Times New Roman");
        hf = SelectFont(ps.hdc, CreateFontIndirect(&lf));
        SetBkMode(ps.hdc, TRANSPARENT);
        SetTextColor(ps.hdc, RGB(0, 0, 0));
        OffsetRect(&rc, 2, 2);
        DrawText(ps.hdc, "Studio", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        OffsetRect(&rc, -2, -2);
        SetTextColor(ps.hdc, RGB(255, 255, 255));
        DrawText(ps.hdc, "Studio", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DeleteObject(SelectFont(ps.hdc, hf));
        EndPaint(h, &ps);
        return 0;
    case WM_TIMER:
    case WM_LBUTTONDOWN:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        KillTimer(h, SPLASHID);
        hSplash = NULL;
        Say("splash gone");
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

/* ---- tool bar and its tips ---- */
LRESULT CALLBACK _export TipProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    RECT rc;
    char sz[32];
    if (m == WM_PAINT) {
        BeginPaint(h, &ps);
        GetClientRect(h, &rc);
        GetWindowText(h, sz, sizeof sz);
        SelectObject(ps.hdc, GetStockObject(ANSI_VAR_FONT));
        SetBkMode(ps.hdc, TRANSPARENT);
        DrawText(ps.hdc, sz, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

static void ShowTip(int i)
{
    HDC hdc;
    DWORD ext;
    RECT r;
    if (i < 0) { ShowWindow(hTip, SW_HIDE); return; }
    hdc = GetDC(hTip);
    SelectObject(hdc, GetStockObject(ANSI_VAR_FONT));
    ext = GetTextExtent(hdc, aTips[i], lstrlen(aTips[i]));
    ReleaseDC(hTip, hdc);
    GetWindowRect(hBar, &r);
    SetWindowText(hTip, aTips[i]);
    SetWindowPos(hTip, HWND_TOPMOST, r.left + 6 + i * BTN, r.top + BARH + 2, LOWORD(ext) + 10, HIWORD(ext) + 6,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Say("tip %s", aTips[i]);
}

static int HitTool(int x, int y)
{
    x -= 4;
    y -= 4;
    return x >= 0 && y >= 0 && y < BTN && x < TOOLS * BTN ? x / BTN : -1;
}

static void DrawTool(HDC hdc, HDC hdcMem, int i, BOOL fDown)
{
    int x = 4 + i * BTN, y = 4, d = fDown ? 1 : 0;
    RECT r;
    SetRect(&r, x, y, x + BTN, y + BTN);
    FrameRect(hdc, &r, GetStockObject(BLACK_BRUSH));
    InflateRect(&r, -1, -1);
    FillRect(hdc, &r, GetStockObject(LTGRAY_BRUSH));
    SelectObject(hdc, GetStockObject(fDown ? BLACK_PEN : WHITE_PEN));
    MoveTo(hdc, r.left, r.bottom - 2);
    LineTo(hdc, r.left, r.top);
    LineTo(hdc, r.right - 1, r.top);
    if (!fDown) {
        HPEN hp = SelectObject(hdc, CreatePen(PS_SOLID, 1, RGB(128, 128, 128)));
        MoveTo(hdc, r.left, r.bottom - 1);
        LineTo(hdc, r.right - 1, r.bottom - 1);
        LineTo(hdc, r.right - 1, r.top - 1);
        DeleteObject(SelectObject(hdc, hp));
    }
    BitBlt(hdc, x + 4 + d, y + 4 + d, 16, 16, hdcMem, i * 16, 0, SRCCOPY);
}

LRESULT CALLBACK _export BarProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    static int iDown = -1, iHover = -1, iTip = -1;
    static DWORD dwHover;
    PAINTSTRUCT ps;
    HDC hdcMem;
    HBITMAP hbmOld;
    POINT pt;
    int i;
    switch (m) {
    case WM_CREATE:
        SetTimer(h, TIPID, 100, NULL);
        return 0;
    case WM_DESTROY:
        KillTimer(h, TIPID);
        return 0;
    case WM_PAINT:
        BeginPaint(h, &ps);
        hdcMem = CreateCompatibleDC(ps.hdc);
        hbmOld = SelectBitmap(hdcMem, hTools);
        for (i = 0; i < TOOLS; i++) DrawTool(ps.hdc, hdcMem, i, i == iTool || i == iDown);
        SelectBitmap(hdcMem, hbmOld);
        DeleteDC(hdcMem);
        EndPaint(h, &ps);
        return 0;
    case WM_LBUTTONDOWN:
        iDown = HitTool(LOWORD(l), HIWORD(l));
        if (iDown >= 0) { SetCapture(h); InvalidateRect(h, NULL, FALSE); }
        if (iTip >= 0) ShowTip(iTip = -1);
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == h) {
            ReleaseCapture();
            if (iDown == HitTool(LOWORD(l), HIWORD(l))) { iTool = iDown; Say("tool %d", iTool); }
            iDown = -1;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_TIMER:                      /* nobody tells a window that the mouse left, so it has to look */
        GetCursorPos(&pt);
        i = -1;
        if (WindowFromPoint(pt) == h) { ScreenToClient(h, &pt); i = HitTool(pt.x, pt.y); }
        if (i != iHover) { iHover = i; dwHover = GetTickCount(); if (iTip >= 0) ShowTip(iTip = -1); }
        else if (i >= 0 && iTip < 0 && iDown < 0 && GetTickCount() - dwHover > 400) ShowTip(iTip = i);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

/* ---- menus ---- */
static HBITMAP PatternBitmap(int n)
{
    HDC hdc = GetDC(NULL), hdcMem = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateCompatibleBitmap(hdc, 64, 16), hbmOld = SelectBitmap(hdcMem, hbm);
    static int aHatch[4] = { HS_BDIAGONAL, HS_CROSS, HS_DIAGCROSS, HS_VERTICAL };
    HBRUSH hb = CreateHatchBrush(aHatch[n], RGB(0, 0, 160)), hbOld;
    SetBkColor(hdcMem, RGB(255, 255, 255));
    hbOld = SelectBrush(hdcMem, hb);
    Rectangle(hdcMem, 0, 0, 64, 16);
    DeleteObject(SelectBrush(hdcMem, hbOld));
    SelectBitmap(hdcMem, hbmOld);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
    return hbm;
}

static HBITMAP CheckBitmap(BOOL fOn)
{
    DWORD d = GetMenuCheckMarkDimensions();
    int cx = LOWORD(d), cy = HIWORD(d);
    HDC hdc = GetDC(NULL), hdcMem = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateBitmap(cx, cy, 1, 1, NULL), hbmOld = SelectBitmap(hdcMem, hbm);
    PatBlt(hdcMem, 0, 0, cx, cy, WHITENESS);
    Rectangle(hdcMem, 1, 1, cx - 1, cy - 1);
    if (fOn) PatBlt(hdcMem, 3, 3, cx - 6, cy - 6, BLACKNESS);
    SelectBitmap(hdcMem, hbmOld);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
    return hbm;
}

static void BuildMenus(HWND h)
{
    HMENU hm = GetMenu(h), hs;
    int i;
    hs = GetSubMenu(hm, 1);
    DeleteMenu(hs, 0, MF_BYPOSITION);
    for (i = 0; i < COLORS; i++) AppendMenu(hs, MF_OWNERDRAW, IDM_COLOR + i, (LPCSTR)MAKELONG(i, 0x55));
    CheckMenuItem(hs, IDM_COLOR + iColor, MF_CHECKED);
    hs = GetSubMenu(hm, 2);
    DeleteMenu(hs, 0, MF_BYPOSITION);
    for (i = 0; i < 4; i++) {
        hPat[i] = PatternBitmap(i);
        AppendMenu(hs, MF_BITMAP, IDM_PATTERN + i, (LPCSTR)MAKELONG(hPat[i], 0));
    }
    CheckMenuItem(hs, IDM_PATTERN, MF_CHECKED);
    hs = GetSubMenu(hm, 3);
    DeleteMenu(hs, 0, MF_BYPOSITION);
    for (i = 0; i < 3; i++) AppendMenu(hs, MF_OWNERDRAW, IDM_FONT + i, (LPCSTR)MAKELONG(i, 0x66));
    hChecked = CheckBitmap(TRUE);
    hUnchecked = CheckBitmap(FALSE);
    SetMenuItemBitmaps(hm, IDM_MARK, MF_BYCOMMAND, hUnchecked, hChecked);
    DrawMenuBar(h);
}

static HFONT FaceFont(int i, int cy)
{
    return CreateFont(-cy, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, 0, 0, aFaces[i]);
}

static void MeasureMenu(LPMEASUREITEMSTRUCT lpm)
{
    cMeasure++;
    if (HIWORD(lpm->itemData) == 0x55) { lpm->itemWidth = 110; lpm->itemHeight = 20; return; }
    else {
        HDC hdc = GetDC(hMain);
        int i = LOWORD(lpm->itemData);
        HFONT hf = SelectFont(hdc, FaceFont(i, 18));
        DWORD d = GetTextExtent(hdc, aFaces[i], lstrlen(aFaces[i]));
        DeleteObject(SelectFont(hdc, hf));
        ReleaseDC(hMain, hdc);
        lpm->itemWidth = LOWORD(d) + 8;
        lpm->itemHeight = HIWORD(d) + 4;
    }
}

static void DrawMenuItem_(LPDRAWITEMSTRUCT lpd)
{
    int i = LOWORD(lpd->itemData);
    BOOL fSel = lpd->itemState & ODS_SELECTED;
    RECT r = lpd->rcItem;
    HBRUSH hb;
    cDraw++;
    hb = CreateSolidBrush(GetSysColor(fSel ? COLOR_HIGHLIGHT : COLOR_MENU));
    FillRect(lpd->hDC, &r, hb);
    DeleteObject(hb);
    SetTextColor(lpd->hDC, GetSysColor(fSel ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT));
    SetBkMode(lpd->hDC, TRANSPARENT);
    if (HIWORD(lpd->itemData) == 0x55) {
        RECT rs = r;
        rs.left += 20;
        rs.right = rs.left + 24;
        InflateRect(&rs, 0, -3);
        hb = CreateSolidBrush(aRgb[i]);
        FillRect(lpd->hDC, &rs, hb);
        DeleteObject(hb);
        FrameRect(lpd->hDC, &rs, GetStockObject(BLACK_BRUSH));
        r.left += 50;
        DrawText(lpd->hDC, aNames[i], -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (lpd->itemState & ODS_CHECKED) {
            hb = SelectBrush(lpd->hDC, GetStockObject(BLACK_BRUSH));
            Ellipse(lpd->hDC, lpd->rcItem.left + 5, lpd->rcItem.top + 6, lpd->rcItem.left + 13, lpd->rcItem.top + 14);
            SelectBrush(lpd->hDC, hb);
        }
    } else {
        HFONT hf = SelectFont(lpd->hDC, FaceFont(i, 18));
        TextOut(lpd->hDC, r.left + 4, r.top + 2, aFaces[i], lstrlen(aFaces[i]));
        DeleteObject(SelectFont(lpd->hDC, hf));
    }
}

/* ---- the samples dialog ---- */
LRESULT CALLBACK _export DigitsProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CHAR && w >= ' ' && (w < '0' || w > '9')) { MessageBeep(0); return 0; }
    return CallWindowProc(lpfnEdit, h, m, w, l);
}

LRESULT CALLBACK _export RoundProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    RECT r;
    char sz[20];
    LRESULT lr;
    if (m == WM_PAINT) {
        BOOL fDown = (BOOL)SendMessage(h, BM_GETSTATE, 0, 0L) & 4;
        BeginPaint(h, &ps);
        GetClientRect(h, &r);
        SelectObject(ps.hdc, GetStockObject(fDown ? GRAY_BRUSH : LTGRAY_BRUSH));
        RoundRect(ps.hdc, 0, 0, r.right, r.bottom, 16, 16);
        GetWindowText(h, sz, sizeof sz);
        SetBkMode(ps.hdc, TRANSPARENT);
        DrawText(ps.hdc, sz, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (GetFocus() == h) { InflateRect(&r, -5, -5); DrawFocusRect(ps.hdc, &r); }
        EndPaint(h, &ps);
        return 0;
    }
    lr = CallWindowProc(lpfnButton, h, m, w, l);
    if (m == BM_SETSTATE || m == WM_SETFOCUS || m == WM_KILLFOCUS) InvalidateRect(h, NULL, FALSE);
    return lr;
}

static void DrawSwatch(LPDRAWITEMSTRUCT lpd, BOOL fText)
{
    RECT r = lpd->rcItem;
    char sz[20];
    HBRUSH hb;
    int i;
    if (lpd->itemID == (UINT)-1) { if (lpd->itemAction & ODA_FOCUS) DrawFocusRect(lpd->hDC, &r); return; }
    if (lpd->itemAction == ODA_FOCUS) { DrawFocusRect(lpd->hDC, &r); return; }
    i = fText ? (int)lpd->itemID % COLORS : (int)LOWORD(lpd->itemData);
    hb = CreateSolidBrush(GetSysColor(lpd->itemState & ODS_SELECTED ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    FillRect(lpd->hDC, &r, hb);
    DeleteObject(hb);
    r.right = r.left + 20;
    InflateRect(&r, -2, -2);
    hb = SelectBrush(lpd->hDC, CreateSolidBrush(aRgb[i]));
    Rectangle(lpd->hDC, r.left, r.top, r.right, r.bottom);
    DeleteObject(SelectBrush(lpd->hDC, hb));
    r = lpd->rcItem;
    r.left += 24;
    if (fText) SendMessage(lpd->hwndItem, LB_GETTEXT, lpd->itemID, (LPARAM)(LPSTR)sz);
    else lstrcpy(sz, aNames[i]);
    SetTextColor(lpd->hDC, GetSysColor(lpd->itemState & ODS_SELECTED ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
    SetBkMode(lpd->hDC, TRANSPARENT);
    DrawText(lpd->hDC, sz, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (lpd->itemState & ODS_FOCUS) DrawFocusRect(lpd->hDC, &lpd->rcItem);
}

static void DrawFace(LPDRAWITEMSTRUCT lpd)
{
    RECT r = lpd->rcItem;
    int d = lpd->itemState & ODS_SELECTED ? 1 : 0;
    FillRect(lpd->hDC, &r, GetStockObject(LTGRAY_BRUSH));
    FrameRect(lpd->hDC, &r, GetStockObject(BLACK_BRUSH));
    SelectObject(lpd->hDC, GetStockObject(d ? GRAY_BRUSH : WHITE_BRUSH));
    Ellipse(lpd->hDC, r.left + 8 + d, r.top + 4 + d, r.right - 8 + d, r.bottom - 4 + d);
    if (lpd->itemState & ODS_FOCUS) { InflateRect(&r, -3, -3); DrawFocusRect(lpd->hDC, &r); }
}

BOOL CALLBACK _export SamplesProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    static FARPROC lpfnNew;
    char sz[40];
    int i;
    switch (m) {
    case WM_INITDIALOG:
        for (i = 0; i < COLORS; i++) {
            SendDlgItemMessage(h, IDC_LIST, LB_ADDSTRING, 0, MAKELONG(i, 0));
            SendDlgItemMessage(h, IDC_VAR, LB_ADDSTRING, 0, (LPARAM)(LPSTR)aNames[i]);
            SendDlgItemMessage(h, IDC_COMBO, CB_ADDSTRING, 0, MAKELONG(i, 0));
        }
        SendDlgItemMessage(h, IDC_LIST, LB_SETCURSEL, 2, 0L);
        SendDlgItemMessage(h, IDC_COMBO, CB_SETCURSEL, 4, 0L);
        lpfnNew = MakeProcInstance((FARPROC)DigitsProc, hInst);
        lpfnEdit = (WNDPROC)SetWindowLong(GetDlgItem(h, IDC_NUM), GWL_WNDPROC, (LONG)lpfnNew);
        SendDlgItemMessage(h, IDC_NUM, EM_LIMITTEXT, 5, 0L);
        return TRUE;
    case WM_MEASUREITEM: {
        LPMEASUREITEMSTRUCT p = (LPMEASUREITEMSTRUCT)l;
        p->itemHeight = p->CtlID == IDC_VAR ? 14 + 4 * (p->itemID % 3) : 18;
        return TRUE;
    }
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT p = (LPDRAWITEMSTRUCT)l;
        if (p->CtlID == IDC_FACE) DrawFace(p);
        else DrawSwatch(p, p->CtlID == IDC_VAR);
        return TRUE;
    }
    case WM_COMMAND:
        switch (w) {
        case IDC_LIST:
            if (HIWORD(l) == LBN_SELCHANGE) {
                i = (int)SendDlgItemMessage(h, IDC_LIST, LB_GETCURSEL, 0, 0L);
                wsprintf(sz, "List: %s", (LPSTR)aNames[LOWORD(SendDlgItemMessage(h, IDC_LIST, LB_GETITEMDATA, i, 0L))]);
                SetDlgItemText(h, IDC_STATE, sz);
                Say("%s", (LPSTR)sz);
            }
            return TRUE;
        case IDC_COMBO:
            if (HIWORD(l) == CBN_SELCHANGE)
                Say("combo %d", (int)SendDlgItemMessage(h, IDC_COMBO, CB_GETCURSEL, 0, 0L));
            return TRUE;
        case IDC_SUPER:
        case IDC_FACE:
            wsprintf(sz, "Button %d", w);
            SetDlgItemText(h, IDC_STATE, sz);
            Say("%s", (LPSTR)sz);
            return TRUE;
        case IDOK:
        case IDCANCEL:
            GetDlgItemText(h, IDC_NUM, sz, sizeof sz);
            Say("digits [%s]", (LPSTR)sz);
            SetWindowLong(GetDlgItem(h, IDC_NUM), GWL_WNDPROC, (LONG)lpfnEdit);
            FreeProcInstance(lpfnNew);
            EndDialog(h, w == IDOK);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---- screen DC ---- */
static void Magnify(HWND h)
{
    HDC hdcScreen = GetDC(NULL), hdc = GetDC(h);
    RECT r, rs;
    COLORREF before, during, after;
    GetClientRect(h, &r);
    GetWindowRect(hBar, &rs);
    rs.right = rs.left + 80;
    rs.bottom = rs.top + 40;
    before = GetPixel(hdcScreen, rs.left + 10, rs.top + 1);
    InvertRect(hdcScreen, &rs);                          /* a flash that marks the area */
    during = GetPixel(hdcScreen, rs.left + 10, rs.top + 1);
    InvertRect(hdcScreen, &rs);
    after = GetPixel(hdcScreen, rs.left + 10, rs.top + 1);
    SetStretchBltMode(hdc, COLORONCOLOR);
    StretchBlt(hdc, 20, BARH + 20, 320, 160, hdcScreen, rs.left, rs.top, 80, 40, SRCCOPY);
    ReleaseDC(h, hdc);
    ReleaseDC(NULL, hdcScreen);
    Say("screen %s %s", (LPSTR)(before == after ? "restored" : "damaged"),
        (LPSTR)(during == (before ^ 0xFFFFFFL) ? "inverted" : "not inverted"));
}

/* ---- a long computation that stays responsive ---- */
static void LongJob(HWND h)
{
    MSG msg;
    HDC hdc = GetDC(h);
    HCURSOR hc = SetCursor(LoadCursor(NULL, IDC_WAIT));
    int i, j, cPeeked = 0;
    volatile long lSum = 0;
    BOOL fStop = FALSE;
    for (i = 0; i <= 100 && !fStop; i++) {
        RECT r;
        for (j = 0; j < 2000; j++) lSum += j;
        SetRect(&r, 20, BARH + 200, 20 + i * 3, BARH + 216);
        FillRect(hdc, &r, GetStockObject(BLACK_BRUSH));
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            cPeeked++;
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) fStop = TRUE;
            if (msg.message == WM_QUIT) { PostQuitMessage(msg.wParam); fStop = TRUE; break; }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    SetCursor(hc);
    ReleaseDC(h, hdc);
    Say("job done at %d", i - 1);
}

/* ---- main window ---- */
static void Paint(HWND h)
{
    PAINTSTRUCT ps;
    RECT r;
    HBRUSH hb, hbOld;
    HFONT hf;
    BeginPaint(h, &ps);
    GetClientRect(h, &r);
    r.top += BARH;
    InflateRect(&r, -20, -20);
    if (r.right > r.left + 260 && r.bottom > r.top + 60) {
        hb = CreatePatternBrush(hPat[iPattern]);
        UnrealizeObject(hb);
        SetBrushOrg(ps.hdc, r.left & 7, r.top & 7);
        hbOld = SelectBrush(ps.hdc, hb);
        Rectangle(ps.hdc, r.right - 120, r.top, r.right, r.top + 60);
        DeleteObject(SelectBrush(ps.hdc, hbOld));
        hf = SelectFont(ps.hdc, FaceFont(iFont, 40));
        SetTextColor(ps.hdc, aRgb[iColor]);
        SetBkMode(ps.hdc, TRANSPARENT);
        TextOut(ps.hdc, r.left, r.bottom - 50, aNames[iColor], lstrlen(aNames[iColor]));
        DeleteObject(SelectFont(ps.hdc, hf));
    }
    EndPaint(h, &ps);
}

static void Rubber(HWND h)
{
    HDC hdc = GetDC(h);
    int nOld = SetROP2(hdc, R2_NOT);
    MoveTo(hdc, ptFrom.x, ptFrom.y);
    LineTo(hdc, ptTo.x, ptTo.y);
    SetROP2(hdc, nOld);
    ReleaseDC(h, hdc);
}

LRESULT CALLBACK _export MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    HDC hdc;
    HMENU hm;
    int i;
    switch (m) {
    case WM_CREATE:
        hMain = h;
        hBar = CreateWindow("StudioBar", NULL, WS_CHILD | WS_VISIBLE | WS_BORDER, 0, 0, 0, 0, h, (HMENU)1, hInst, NULL);
        BuildMenus(h);
        return 0;
    case WM_SIZE:
        MoveWindow(hBar, -1, -1, LOWORD(l) + 2, BARH + 2, TRUE);
        return 0;
    case WM_PAINT:
        Paint(h);
        return 0;
    case WM_MEASUREITEM:
        MeasureMenu((LPMEASUREITEMSTRUCT)l);
        return TRUE;
    case WM_DRAWITEM:
        DrawMenuItem_((LPDRAWITEMSTRUCT)l);
        return TRUE;
    case WM_LBUTTONDOWN:
        SetCapture(h);
        fDrag = TRUE;
        ptFrom = ptTo = MAKEPOINT(l);
        return 0;
    case WM_MOUSEMOVE:
        if (fDrag) { Rubber(h); ptTo = MAKEPOINT(l); Rubber(h); }
        return 0;
    case WM_LBUTTONUP:
        if (fDrag) {
            HPEN hp;
            Rubber(h);
            fDrag = FALSE;
            ReleaseCapture();
            ptTo = MAKEPOINT(l);
            hdc = GetDC(h);
            hp = SelectPen(hdc, CreatePen(PS_SOLID, 3, aRgb[iColor]));
            MoveTo(hdc, ptFrom.x, ptFrom.y);
            LineTo(hdc, ptTo.x, ptTo.y);
            DeleteObject(SelectPen(hdc, hp));
            ReleaseDC(h, hdc);
            Say("line %d,%d %d,%d", ptFrom.x, ptFrom.y, ptTo.x, ptTo.y);
        }
        return 0;
    case WM_RBUTTONDOWN: {
        POINT pt;
        pt = MAKEPOINT(l);
        ClientToScreen(h, &pt);
        TrackPopupMenu(GetSubMenu(GetMenu(h), 1), 0, pt.x, pt.y, 0, h, NULL);
        return 0;
    }
    case WM_COMMAND:
        hm = GetMenu(h);
        if (w >= IDM_COLOR && w < IDM_COLOR + COLORS) {
            CheckMenuItem(hm, IDM_COLOR + iColor, MF_UNCHECKED);
            iColor = w - IDM_COLOR;
            CheckMenuItem(hm, IDM_COLOR + iColor, MF_CHECKED);
            Say("colour %s, measured %d, drawn %s", (LPSTR)aNames[iColor], cMeasure, (LPSTR)(cDraw ? "yes" : "no"));
            InvalidateRect(h, NULL, TRUE);
            return 0;
        }
        if (w >= IDM_PATTERN && w < IDM_PATTERN + 4) {
            for (i = 0; i < 4; i++) CheckMenuItem(hm, IDM_PATTERN + i, i == (int)(w - IDM_PATTERN) ? MF_CHECKED : MF_UNCHECKED);
            iPattern = w - IDM_PATTERN;
            InvalidateRect(h, NULL, TRUE);
            return 0;
        }
        if (w >= IDM_FONT && w < IDM_FONT + 3) {
            iFont = w - IDM_FONT;
            InvalidateRect(h, NULL, TRUE);
            return 0;
        }
        switch (w) {
        case IDM_NEW: Say("new"); InvalidateRect(h, NULL, TRUE); return 0;
        case IDM_EXIT: PostMessage(h, WM_CLOSE, 0, 0L); return 0;
        case IDM_MARK:
            fMark = !fMark;
            CheckMenuItem(hm, IDM_MARK, fMark ? MF_CHECKED : MF_UNCHECKED);
            return 0;
        case IDM_MAGNIFY: UpdateWindow(h); Magnify(h); return 0;
        case IDM_LONG: LongJob(h); return 0;
        case IDM_SAMPLES: {
            DLGPROC lp = (DLGPROC)MakeProcInstance((FARPROC)SamplesProc, hInst);
            i = DialogBox(hInst, MAKEINTRESOURCE(IDD_SAMPLES), h, lp);
            FreeProcInstance((FARPROC)lp);
            Say("dialog %d", i);
            return 0;
        }
        }
        break;
    case WM_DESTROY:
        for (i = 0; i < 4; i++) DeleteObject(hPat[i]);
        DeleteObject(hChecked);
        DeleteObject(hUnchecked);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

static BOOL InitClasses(void)
{
    WNDCLASS wc;
    _fmemset(&wc, 0, sizeof wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpfnWndProc = MainProc;
    wc.hIcon = LoadIcon(hInst, "Studio");
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszMenuName = "Studio";
    wc.lpszClassName = "Studio";
    if (!RegisterClass(&wc)) return FALSE;
    wc.hIcon = NULL;
    wc.lpszMenuName = NULL;
    wc.lpfnWndProc = BarProc;
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "StudioBar";
    if (!RegisterClass(&wc)) return FALSE;
    wc.style = CS_SAVEBITS;
    wc.lpfnWndProc = TipProc;
    wc.hbrBackground = CreateSolidBrush(RGB(255, 255, 190));
    wc.lpszClassName = "StudioTip";
    if (!RegisterClass(&wc)) return FALSE;
    wc.lpfnWndProc = SplashProc;
    wc.hbrBackground = NULL;
    wc.lpszClassName = "StudioSplash";
    if (!RegisterClass(&wc)) return FALSE;
    if (!GetClassInfo(NULL, "BUTTON", &wc)) return FALSE;       /* superclassing */
    lpfnButton = wc.lpfnWndProc;
    wc.lpfnWndProc = RoundProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "StudioRound";
    wc.style &= (UINT)~CS_GLOBALCLASS;
    return RegisterClass(&wc);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    MSG msg;
    HACCEL hAccel;
    HWND h;
    hInst = hInstance;
    if (hPrev) {                                       /* one copy is enough: bring the first one up */
        h = FindWindow("Studio", NULL);
        if (h) { BringWindowToTop(h); if (IsIconic(h)) ShowWindow(h, SW_RESTORE); }
        Say("second copy leaves");
        return 0;
    }
    if (!InitClasses()) return 1;
    hTools = LoadBitmap(hInst, MAKEINTRESOURCE(IDB_TOOLS));
    hArrow = LoadBitmap(hInst, MAKEINTRESOURCE(IDB_ARROW));
    LoadNames();
    hSplash = CreateWindow("StudioSplash", NULL, WS_POPUP | WS_BORDER, (GetSystemMetrics(SM_CXSCREEN) - 300) / 2,
                           (GetSystemMetrics(SM_CYSCREEN) - 160) / 2, 300, 160, NULL, NULL, hInst, NULL);
    ShowWindow(hSplash, SW_SHOW);
    UpdateWindow(hSplash);
    h = CreateWindow("Studio", "Studio", WS_OVERLAPPEDWINDOW, 100, 80, 520, 400, NULL, NULL, hInst, NULL);
    if (!h) return 1;
    hTip = CreateWindow("StudioTip", "", WS_POPUP | WS_BORDER, 0, 0, 10, 10, h, NULL, hInst, NULL);
    ShowWindow(h, nShow);
    UpdateWindow(h);
    if (hSplash) {
        SetWindowPos(hSplash, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetTimer(hSplash, SPLASHID, lpCmd[0] == '/' ? 60000U : 700U, NULL);
    }
    hAccel = LoadAccelerators(hInst, "Studio");
    while (GetMessage(&msg, NULL, 0, 0)) {
        if (TranslateAccelerator(h, hAccel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    DeleteObject(hTools);
    DeleteObject(hArrow);
    return msg.wParam;
}
