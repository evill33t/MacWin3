/* bigmem - what data bases, spreadsheets and picture viewers did below the surface: blocks beyond a megabyte with
 * huge pointers, reallocation, _hread and _hwrite, many small blocks, a big packed picture, Catch and Throw through
 * several functions, and a lot of floating point. Every check is a line in the window and on the debug output;
 * the exit code is the number of failed ones.
 */
#define STRICT
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <memory.h>
#include <malloc.h>
#include <float.h>
#include <stdio.h>

static HINSTANCE hInst;
static HWND hList;
static int cBad, cOk;
static HGLOBAL hPicture;

static void Check(BOOL f, LPCSTR fmt, ...)
{
    char sz[200];
    lstrcpy(sz, f ? "ok  " : "BAD ");
    wvsprintf(sz + 4, fmt, (LPSTR)(&fmt + 1));
    SendMessage(hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)sz);
    if (f) cOk++; else cBad++;
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

/* ---- huge blocks ---- */
#define BIG 3000000L
static void Huge(void)
{
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BIG), hg2;
    long _huge *pl;
    BYTE _huge *p, _huge *q;
    long i, lBad = 0;
    WORD sel;
    HFILE hf;
    OFSTRUCT of;
    char szTemp[144];

    Check(hg != NULL && GlobalSize(hg) >= BIG, "GlobalAlloc of %ld bytes gives %ld", BIG, GlobalSize(hg));
    pl = (long _huge *)GlobalLock(hg);
    sel = SELECTOROF(pl);
    for (i = 0; i < BIG / 4; i += 97) if (pl[i]) lBad++;
    Check(!lBad, "zero filled");
    for (i = 0; i < BIG / 4; i++) pl[i] = i ^ 0x5A5A5A5AL;
    for (i = BIG / 4 - 1; i >= 0; i -= 13) if (pl[i] != (i ^ 0x5A5A5A5AL)) lBad++;
    Check(!lBad, "%ld longs read back", BIG / 4);
    p = (BYTE _huge *)pl;
    q = p + 0x20003L;
    Check(SELECTOROF(q) - sel == 16U && OFFSETOF(q) == 3, "pointer arithmetic steps by __AHINCR");
    i = (long)(q - p);
    Check(i == 0x20003L, "difference of huge pointers %ld", i);
    hmemcpy(p + 0x0FFF5L, p + 0x100010L, 0x18000L);
    for (i = 0; i < 0x18000L; i += 11) if (p[0x0FFF5L + i] != p[0x100010L + i]) lBad++;
    Check(!lBad, "hmemcpy across segments");
    GlobalUnlock(hg);
    hg2 = GlobalReAlloc(hg, BIG + 1000000L, GMEM_MOVEABLE | GMEM_ZEROINIT);
    Check(hg2 != NULL, "GlobalReAlloc to four million");
    if (hg2) hg = hg2;
    pl = (long _huge *)GlobalLock(hg);
    lBad = 0;
    for (i = 0x118000L / 4 + 8; i < BIG / 4; i += 101) if (pl[i] != (i ^ 0x5A5A5A5AL)) lBad++;
    for (i = BIG / 4 + 64; i < (BIG + 1000000L) / 4; i += 101) if (pl[i]) lBad++;
    Check(!lBad, "contents kept, the rest is zero");

    GetTempFileName(0, "big", 0, szTemp);
    hf = OpenFile(szTemp, &of, OF_CREATE | OF_READWRITE);
    Check(_hwrite(hf, (LPCSTR)pl, 200000L) == 200000L, "_hwrite 200000");
    Check(_llseek(hf, 100001L, 0) == 100001L, "_llseek");
    p = (BYTE _huge *)pl;
    Check(_hread(hf, p + 0x200000L, 150000L) == 99999L, "_hread up to the end");
    for (i = 0; i < 99999L; i += 7) if (p[0x200000L + i] != p[100001L + i]) lBad++;
    Check(!lBad, "file contents");
    _lclose(hf);
    OpenFile(szTemp, &of, OF_DELETE);
    Check(OpenFile(szTemp, &of, OF_EXIST) == HFILE_ERROR && of.nErrCode == 2, "OF_DELETE, then OF_EXIST gives error %u", of.nErrCode);
    GlobalUnlock(hg);
    Check(GlobalFree(hg) == NULL, "GlobalFree");
}

/* ---- many blocks ---- */
#define MANY 1500
static void Many(void)
{
    static HGLOBAL a[MANY];
    int i, cGot = 0, cWrong = 0;
    DWORD dwFree = GetFreeSpace(0);
    void *pn;
    void FAR *pf[60];
    for (i = 0; i < MANY; i++) {
        a[i] = GlobalAlloc(GMEM_MOVEABLE, 16 + (DWORD)i * 7);
        if (a[i]) { LPWORD lp = (LPWORD)GlobalLock(a[i]); *lp = i; GlobalUnlock(a[i]); cGot++; }
    }
    Check(cGot == MANY, "%d global blocks", cGot);
    for (i = 0; i < MANY; i += 2) GlobalFree(a[i]);
    for (i = 1; i < MANY; i += 2) {
        LPWORD lp = (LPWORD)GlobalLock(a[i]);
        if (*lp != (WORD)i || GlobalFlags(a[i]) != 1) cWrong++;
        GlobalUnlock(a[i]);
        GlobalFree(a[i]);
    }
    Check(!cWrong, "contents and lock counts");
    Check(GetFreeSpace(0) + 70000L >= dwFree, "memory comes back");
    for (i = 0; i < 60; i++) { pf[i] = _fmalloc(5000); if (pf[i]) _fmemset(pf[i], i, 5000); }
    for (i = 0, cWrong = 0; i < 60; i++) { if (!pf[i] || ((LPSTR)pf[i])[4999] != (char)i) cWrong++; else _ffree(pf[i]); }
    Check(!cWrong, "_fmalloc of 300000 bytes");
    pn = _nmalloc(2000);
    Check(pn != NULL, "_nmalloc grows the local heap");
    _nfree(pn);
}

/* ---- Catch and Throw ---- */
static CATCHBUF cb;
static int cLeft;
static int FAR Descend(int n)
{
    char pad[60];
    double d = n * 1.5;
    pad[0] = (char)n;
    if (n == 20) Throw(cb, 42);
    n = Descend(n + 1) + pad[0] + (int)d;
    cLeft++;
    return n;
}
int CALLBACK _export EnumProc(const LOGFONT FAR *lf, const TEXTMETRIC FAR *tm, int type, LPARAM l)
{
    if (l == 7) Throw(cb, 7);
    return 1;
}
static void CatchThrow(void)
{
    int rc;
    HDC hdc;
    volatile int nBefore = 1234;
    OLDFONTENUMPROC lpfn = (OLDFONTENUMPROC)MakeProcInstance((FARPROC)EnumProc, hInst);
    if ((rc = Catch(cb)) == 0) Descend(1);
    Check(rc == 42 && !cLeft && nBefore == 1234, "Throw past 20 functions returns %d", rc);
    hdc = GetDC(NULL);
    if ((rc = Catch(cb)) == 0) EnumFonts(hdc, NULL, lpfn, 7);
    Check(rc == 7, "Throw out of a call-back");
    rc = EnumFonts(hdc, NULL, lpfn, 1);
    Check(rc == 1, "the system survives that");
    ReleaseDC(NULL, hdc);
    FreeProcInstance((FARPROC)lpfn);
}

/* ---- floating point ---- */
static double Simpson(double a, double b, int n)
{
    double h = (b - a) / n, s = exp(-a * a) + exp(-b * b);
    int i;
    for (i = 1; i < n; i++) s += exp(-(a + i * h) * (a + i * h)) * (i & 1 ? 4 : 2);
    return s * h / 3;
}
static void Float(void)
{
    static double m[8][9], dZero;
    char sz[60];
    double x, e, fact;
    long double ld;
    float f = 0;
    int i, j, k, cWrong = 0;
    x = Simpson(0, 3, 200);
    sprintf(sz, "%.10f", x);
    Check(fabs(x - 0.8862073482595212) < 1e-9, "integral %s", (LPSTR)sz);
    for (e = 1, fact = 1, i = 1; i < 25; i++) { fact *= i; e += 1 / fact; }
    sprintf(sz, "%.15g %.6e %g", e, fact, 1e-5);
    Check(!strcmp(sz, "2.71828182845905 6.204484e+023 1e-005"), "series and printf %s", (LPSTR)sz);
    /* Gauss elimination of a Hilbert matrix, right side chosen for a solution of ones */
    for (i = 0; i < 8; i++) for (j = 0, m[i][8] = 0; j < 8; j++) { m[i][j] = 1.0 / (i + j + 1); m[i][8] += m[i][j]; }
    for (k = 0; k < 8; k++) for (i = 0; i < 8; i++) if (i != k) {
        double q = m[i][k] / m[k][k];
        for (j = k; j < 9; j++) m[i][j] -= q * m[k][j];
    }
    for (i = 0; i < 8; i++) if (fabs(m[i][8] / m[i][i] - 1) > 1e-4) cWrong++;
    Check(!cWrong, "linear equations");
    for (i = 0; i < 1000; i++) f += 0.1f;
    sprintf(sz, "%.3f %ld %d", f, (long)-1234567.89, (int)(f + 0.5));
    Check(!strcmp(sz, "99.999 -1234567 100"), "single precision and casts %s", (LPSTR)sz);
    ld = sqrt(2.0);
    ld = ld * ld - 2;
    Check(fabs((double)ld) < 1e-15, "sqrt");
    x = atof("-3.25e2");
    Check(x == -325 && floor(x / 100) == -4 && ceil(x / 100) == -3 && fmod(x, 100) == -25, "atof, floor, ceil, fmod");
    x = pow(2, 0.5) - sqrt(2) + atan2(1, 1) * 4 - acos(-1) + log(exp(5)) - 5 + tan(atan(3)) - 3 + log10(1000) - 3;
    Check(fabs(x) < 1e-12, "functions");
    _clear87();
    _control87(MCW_EM, MCW_EM);
    e = 1 / dZero;
    Check((_status87() & SW_ZERODIVIDE) && e > 1e100, "masked division by zero");
    _clear87();
    _fpreset();
}

/* ---- a picture larger than one segment, 4 bits a pixel, bottom up ---- */
#define PW 1200
#define PH 500
static COLORREF PictureColor(int i)
{
    BYTE r = (BYTE)(i * 17), b = (BYTE)(i & 1 ? 200 : 60);
    return RGB(r, ~r, b);
}
static void Picture(void)
{
    LPBITMAPINFO bi;
    BYTE _huge *p;
    int x, y, cb = (PW * 4 + 31) / 32 * 4;
    static BYTE aRow[(PW * 4 + 31) / 32 * 4];
    HDC hdc = GetDC(NULL);
    HBITMAP hbm;
    BITMAP bm;
    hPicture = GlobalAlloc(GHND, sizeof(BITMAPINFOHEADER) + 64 + (DWORD)cb * PH);
    bi = (LPBITMAPINFO)GlobalLock(hPicture);
    bi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi->bmiHeader.biWidth = PW;
    bi->bmiHeader.biHeight = PH;
    bi->bmiHeader.biPlanes = 1;
    bi->bmiHeader.biBitCount = 4;
    for (x = 0; x < 16; x++) {
        bi->bmiColors[x].rgbRed = (BYTE)(x * 17);
        bi->bmiColors[x].rgbGreen = (BYTE)(255 - x * 17);
        bi->bmiColors[x].rgbBlue = (BYTE)(x & 1 ? 200 : 60);
    }
    p = (BYTE _huge *)bi + sizeof(BITMAPINFOHEADER) + 64;
    for (y = 0; y < PH; y++) {
        for (x = 0; x < cb; x++) aRow[x] = (BYTE)(((x / 4 + y / 8) & 15) * 17);
        hmemcpy(p, aRow, cb);
        p += cb;
    }
    hbm = CreateDIBitmap(hdc, &bi->bmiHeader, CBM_INIT, (LPSTR)bi + sizeof(BITMAPINFOHEADER) + 64, bi, DIB_RGB_COLORS);
    Check(hbm && GetObject(hbm, sizeof bm, &bm) && bm.bmWidth == PW && bm.bmHeight == PH, "device bitmap from 300000 bytes");
    if (hbm) {
        HDC hdcMem = CreateCompatibleDC(hdc);
        HBITMAP hOld = SelectObject(hdcMem, hbm);
        int i = (PH - 1) / 8 & 15, j = (PW / 2 - 1) / 4 & 15;
        Check(GetPixel(hdcMem, 0, 0) == PictureColor(i), "top left colour");
        Check(GetPixel(hdcMem, PW - 1, PH - 1) == PictureColor(j), "bottom right colour");
        SelectObject(hdcMem, hOld);
        DeleteDC(hdcMem);
        DeleteObject(hbm);
    }
    GlobalUnlock(hPicture);
    ReleaseDC(NULL, hdc);
}

LRESULT CALLBACK _export MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    switch (m) {
    case WM_CREATE:
        hList = CreateWindow("LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 0, 0, 330, 380, h, (HMENU)1, hInst, NULL);
        return 0;
    case WM_PAINT:
        BeginPaint(h, &ps);
        if (hPicture) {
            LPSTR p = GlobalLock(hPicture);
            SetStretchBltMode(ps.hdc, COLORONCOLOR);
            StretchDIBits(ps.hdc, 340, 10, 240, 100, 0, 0, PW, PH, p + sizeof(BITMAPINFOHEADER) + 64, (LPBITMAPINFO)p, DIB_RGB_COLORS, SRCCOPY);
            StretchDIBits(ps.hdc, 340, 120, 240, 100, 1100, 100, 60, 25, p + sizeof(BITMAPINFOHEADER) + 64, (LPBITMAPINFO)p, DIB_RGB_COLORS, SRCCOPY);
            SetDIBitsToDevice(ps.hdc, 340, 230, 240, 100, 100, 50, 0, PH, p + sizeof(BITMAPINFOHEADER) + 64, (LPBITMAPINFO)p, DIB_RGB_COLORS);
            GlobalUnlock(hPicture);
        }
        EndPaint(h, &ps);
        return 0;
    case WM_DESTROY:
        if (hPicture) GlobalFree(hPicture);
        PostQuitMessage(cBad);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    HWND h;
    HCURSOR hc;
    hInst = hInstance;
    _fmemset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_APPWORKSPACE + 1);
    wc.lpszClassName = "BigMem";
    if (hPrev || !RegisterClass(&wc)) return 99;
    h = CreateWindow("BigMem", "Big Memory", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 60, 60, 600, 400, NULL, NULL, hInst, NULL);
    ShowWindow(h, nShow);
    UpdateWindow(h);
    hc = SetCursor(LoadCursor(NULL, IDC_WAIT));
    Huge();
    Many();
    CatchThrow();
    Float();
    Picture();
    SetCursor(hc);
    InvalidateRect(h, NULL, FALSE);
    Check(TRUE, "done, %d good and %d bad", cOk, cBad);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
