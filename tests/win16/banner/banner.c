/* banner - prints the four ways programs of the time did: in bands through NEXTBAND, with nothing but Escape as
 * for Windows 3.0, with StartDoc and StartPage, and from a metafile; always with an abort procedure and a modeless
 * Cancel box. The window shows the same page scaled down with a mapping mode.
 */
#define STRICT
#include <windows.h>
#include <windowsx.h>
#include <memory.h>
#include <print.h>
#include <string.h>

static HINSTANCE hInst;
static HWND hDlgAbort;
static BOOL fAbort;
static int cAbortCalls, nCancelAt;
static char szJob[] = "Banner page";

static void Say(LPCSTR fmt, ...)
{
    char sz[200];
    lstrcpy(sz, "banner: ");
    wvsprintf(sz + 8, fmt, (LPSTR)(&fmt + 1));
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

static HDC PrinterDC(void)
{
    char sz[80], *pDriver, *pPort;
    GetProfileString("windows", "device", "", sz, sizeof sz);
    if (!(pDriver = strchr(sz, ',')) || !(pPort = strchr(pDriver + 1, ','))) { Say("BAD device=%s", (LPSTR)sz); return NULL; }
    *pDriver++ = 0;
    *pPort++ = 0;
    return CreateDC(pDriver, sz, pPort, NULL);
}

/* The page is 200 x 280 units, whatever the device. */
static void Page(HDC hdc, int cx, int cy, int nPage, LPRECT lprcBand)
{
    static POINT star[5];
    static POINT base[5] = { { 0, -40 }, { 24, 33 }, { -38, -12 }, { 38, -12 }, { -24, 33 } };
    int i;
    char sz[40];
    HFONT hf, hfOld;
    HPEN hp;
    HBRUSH hb;
    LOGFONT lf;
    int nSaved = SaveDC(hdc);
    SetMapMode(hdc, MM_ISOTROPIC);
    SetWindowExt(hdc, 200, 280);
    SetViewportExt(hdc, cx, cy);
    if (lprcBand) DPtoLP(hdc, (LPPOINT)lprcBand, 2);
    hp = SelectPen(hdc, CreatePen(PS_SOLID, 1, RGB(0, 0, 0)));
    SelectBrush(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 5, 5, 195, 275);
    for (i = 0; i < 5; i++) { star[i].x = 60 + base[i].x; star[i].y = 100 + base[i].y; }
    hb = CreateSolidBrush(RGB(255, 200, 0));
    SelectBrush(hdc, hb);
    SetPolyFillMode(hdc, WINDING);
    if (!lprcBand || (lprcBand->top < 140 && lprcBand->bottom > 55)) Polygon(hdc, star, 5);
    for (i = 0; i < 6; i++) {
        HBRUSH h = CreateHatchBrush(i, RGB(0, 0, 200)), hOld = SelectBrush(hdc, h);
        Rectangle(hdc, 110 + (i % 3) * 26, 60 + (i / 3) * 40, 132 + (i % 3) * 26, 92 + (i / 3) * 40);
        SelectBrush(hdc, hOld);
        DeleteObject(h);
    }
    _fmemset(&lf, 0, sizeof lf);
    lf.lfHeight = -16;
    lf.lfWeight = FW_BOLD;
    lstrcpy(lf.lfFaceName, "Times New Roman");
    hf = CreateFontIndirect(&lf);
    hfOld = SelectFont(hdc, hf);
    SetTextAlign(hdc, TA_CENTER | TA_BASELINE);
    SetBkMode(hdc, TRANSPARENT);
    TextOut(hdc, 100, 40, "MacWin3 Banner", 14);
    SelectFont(hdc, hfOld);
    DeleteObject(hf);
    lf.lfHeight = -8;
    lf.lfWeight = FW_NORMAL;
    for (i = 0; i < 12; i++) {
        lf.lfEscapement = lf.lfOrientation = i * 300;
        hf = CreateFontIndirect(&lf);
        SelectFont(hdc, hf);
        SetTextAlign(hdc, TA_LEFT | TA_BASELINE);
        TextOut(hdc, 100, 205, "      rotated", 13);
        SelectFont(hdc, hfOld);
        DeleteObject(hf);
    }
    lf.lfEscapement = lf.lfOrientation = 0;
    hf = CreateFontIndirect(&lf);
    SelectFont(hdc, hf);
    SetTextAlign(hdc, TA_RIGHT | TA_BASELINE);
    wsprintf(sz, "Page %d", nPage);
    TextOut(hdc, 190, 270, sz, lstrlen(sz));
    RestoreDC(hdc, nSaved);
    DeleteObject(hf);
    DeleteObject(hb);
    DeleteObject(hp);
}

BOOL CALLBACK _export AbortProc(HDC hdc, int nCode)
{
    MSG msg;
    cAbortCalls++;
    if (nCancelAt && cAbortCalls >= nCancelAt && hDlgAbort) PostMessage(hDlgAbort, WM_COMMAND, IDCANCEL, 0L);
    while (!fAbort && PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
        if (!hDlgAbort || !IsDialogMessage(hDlgAbort, &msg)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    return !fAbort;
}

BOOL CALLBACK _export AbortDlg(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG) { EnableMenuItem(GetSystemMenu(h, FALSE), SC_CLOSE, MF_GRAYED); return TRUE; }
    if (m == WM_COMMAND) { fAbort = TRUE; EnableWindow(GetParent(h), TRUE); DestroyWindow(h); hDlgAbort = NULL; return TRUE; }
    return FALSE;
}

#define TWICE for (nPage = 1; nPage <= 2 && rc > 0 && !fAbort; nPage++)
static void Print(HWND h, int nWay)
{
    HDC hdc = PrinterDC();
    FARPROC lpfnAbort = MakeProcInstance((FARPROC)AbortProc, hInst), lpfnDlg = MakeProcInstance((FARPROC)AbortDlg, hInst);
    int cx, cy, nPage, rc = 1, cBands = 0;
    long lCovered = 0;
    char sz[20];
    if (!hdc) { Say("BAD no printer"); return; }
    fAbort = FALSE;
    cAbortCalls = 0;
    nCancelAt = nWay == 13 ? 2 : 0;
    EnableWindow(h, FALSE);
    hDlgAbort = CreateDialog(hInst, "Abort", h, (DLGPROC)lpfnDlg);
    cx = GetDeviceCaps(hdc, HORZRES);
    cy = GetDeviceCaps(hdc, VERTRES);
    if (nWay == 12 || nWay == 14) {
        DOCINFO di;
        HMETAFILE hmf = NULL;
        di.cbSize = sizeof di;
        di.lpszDocName = szJob;
        di.lpszOutput = NULL;
        SetAbortProc(hdc, (ABORTPROC)lpfnAbort);
        if (nWay == 14) {
            HDC hdcMeta = CreateMetaFile(NULL);
            Page(hdcMeta, cx, cy, 9, NULL);
            hmf = CloseMetaFile(hdcMeta);
        }
        rc = StartDoc(hdc, &di);
        TWICE {
            StartPage(hdc);
            if (hmf) PlayMetaFile(hdc, hmf); else Page(hdc, cx, cy, nPage, NULL);
            rc = EndPage(hdc);
        }
        if (rc > 0 && !fAbort) EndDoc(hdc); else AbortDoc(hdc);
        if (hmf) DeleteMetaFile(hmf);
    } else {
        Escape(hdc, SETABORTPROC, 0, (LPCSTR)lpfnAbort, NULL);
        rc = Escape(hdc, STARTDOC, lstrlen(szJob), szJob, NULL);
        TWICE {
            wsprintf(sz, "page %d", nPage);
            if (hDlgAbort) SetDlgItemText(hDlgAbort, 100, sz);
            if (nWay == 11) Page(hdc, cx, cy, nPage, NULL);
            else {
                RECT rc1;
                while ((rc = Escape(hdc, NEXTBAND, 0, NULL, &rc1)) > 0 && !IsRectEmpty(&rc1) && !fAbort) {
                    cBands++;
                    lCovered += (long)(rc1.right - rc1.left) * (rc1.bottom - rc1.top) / 1000;
                    ((ABORTPROC)lpfnAbort)(hdc, 0);
                    Page(hdc, cx, cy, nPage, &rc1);
                }
                continue;                       /* the empty band has ejected the page */
            }
            rc = Escape(hdc, NEWFRAME, 0, NULL, NULL);
        }
        if (rc > 0 && !fAbort) Escape(hdc, ENDDOC, 0, NULL, NULL); else Escape(hdc, ABORTDOC, 0, NULL, NULL);
        if (nWay == 10) Say("%s bands %s", (LPSTR)(cBands >= 2 ? "ok" : "BAD"), (LPSTR)(lCovered >= (long)cx * cy / 1000 * 2 - 100 ? "cover the pages" : "BAD"));
    }
    if (!fAbort) { EnableWindow(h, TRUE); if (hDlgAbort) DestroyWindow(hDlgAbort); hDlgAbort = NULL; }
    DeleteDC(hdc);
    FreeProcInstance(lpfnAbort);
    FreeProcInstance(lpfnDlg);
    Say("way %d %s, result %d, abort procedure %s", nWay, (LPSTR)(fAbort ? "cancelled" : "done"), rc, (LPSTR)(cAbortCalls ? "called" : "not called"));
}

static void Facts(void)
{
    HDC hdc = PrinterDC(), hic;
    POINT pt;
    int n, i;
    static int aEsc[] = { NEWFRAME, NEXTBAND, SETABORTPROC, STARTDOC, ENDDOC, GETPHYSPAGESIZE, GETPRINTINGOFFSET, GETSCALINGFACTOR };
    if (!hdc) return;
    for (i = n = 0; i < sizeof aEsc / sizeof aEsc[0]; i++) if (Escape(hdc, QUERYESCSUPPORT, sizeof(int), (LPCSTR)&aEsc[i], NULL)) n++;
    Escape(hdc, GETPHYSPAGESIZE, 0, NULL, &pt);
    Say("%s escapes, technology %d, %s", (LPSTR)(n == i ? "all" : "BAD few"), GetDeviceCaps(hdc, TECHNOLOGY),
        (LPSTR)(pt.x >= GetDeviceCaps(hdc, HORZRES) && pt.y >= GetDeviceCaps(hdc, VERTRES) ? "page holds the area" : "BAD page size"));
    n = GetDeviceCaps(hdc, HORZSIZE);
    Say("%s", (LPSTR)(n > 150 && n < 300 && MulDiv(GetDeviceCaps(hdc, HORZRES), 254, GetDeviceCaps(hdc, LOGPIXELSX)) / 10 - n < 3 ? "millimetres fit" : "BAD millimetres"));
    DeleteDC(hdc);
    hic = CreateIC("DISPLAY", NULL, NULL, NULL);
    Say("%s", (LPSTR)(hic && GetDeviceCaps(hic, TECHNOLOGY) == DT_RASDISPLAY ? "display IC" : "BAD IC"));
    DeleteDC(hic);
}

static void Setup(HWND h)
{
    char sz[80], szFile[20], *pDriver, *pPort;
    HINSTANCE hDrv;
    LPFNDEVMODE lpfn;
    int cb, rc;
    HLOCAL hl;
    GetProfileString("windows", "device", "", sz, sizeof sz);
    pDriver = strchr(sz, ',');
    if (!pDriver) return;
    *pDriver++ = 0;
    if ((pPort = strchr(pDriver, ',')) != NULL) *pPort++ = 0;
    wsprintf(szFile, "%s.DRV", (LPSTR)pDriver);
    hDrv = LoadLibrary(szFile);
    if (hDrv < HINSTANCE_ERROR) { Say("BAD cannot load %s", (LPSTR)szFile); return; }
    lpfn = (LPFNDEVMODE)GetProcAddress(hDrv, "ExtDeviceMode");
    if (lpfn) {
        cb = lpfn(h, hDrv, NULL, sz, pPort, NULL, NULL, 0);
        hl = LocalAlloc(LPTR, max(cb, 1));
        rc = lpfn(h, hDrv, (LPDEVMODE)(LPSTR)(char *)hl, sz, pPort, NULL, NULL, DM_COPY);
        Say("%s DEVMODE, name %s", (LPSTR)(cb >= sizeof(DEVMODE) && rc == IDOK ? "ok" : "BAD"),
            (LPSTR)(((DEVMODE *)hl)->dmDeviceName[0] ? "set" : "BAD"));
        LocalFree(hl);
    } else Say("BAD no ExtDeviceMode");
    FreeLibrary(hDrv);
}

LRESULT CALLBACK _export MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    RECT r;
    switch (m) {
    case WM_PAINT:
        BeginPaint(h, &ps);
        GetClientRect(h, &r);
        Page(ps.hdc, r.right, r.bottom, 1, NULL);
        EndPaint(h, &ps);
        return 0;
    case WM_COMMAND:
        if (w >= 10 && w < 20) Print(h, w);
        if (w == 20) Setup(h);
        if (w == 21) Facts();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    HWND h;
    hInst = hInstance;
    if (!hPrev) {
        _fmemset(&wc, 0, sizeof wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = MainProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = GetStockObject(WHITE_BRUSH);
        wc.lpszMenuName = "Banner";
        wc.lpszClassName = "Banner";
        if (!RegisterClass(&wc)) return 1;
    }
    h = CreateWindow("Banner", "Banner", WS_OVERLAPPEDWINDOW, 80, 60, 420, 620, NULL, NULL, hInst, NULL);
    ShowWindow(h, nShow);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
