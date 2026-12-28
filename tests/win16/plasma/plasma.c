/* plasma - a demo of the kind that shipped on every shareware disk: an 8 bit picture computed with floating
 * point, animated only by turning the palette, with sprites that are drawn through masks and a score in a memory
 * bitmap. The program never waits for messages, it asks for them between two frames.
 */
#define STRICT
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <memory.h>

#define CX 256
#define CY 160
#define NCOL 236
#define SPR 32

static HINSTANCE hInst;
static HWND hMain;
static HPALETTE hPal;
static HGLOBAL hDib;
static HBITMAP hbmBack, hbmMask, hbmBall;
static struct { int x, y, dx, dy; } spr[3] = { { 20, 30, 3, 2 }, { 120, 60, -2, 3 }, { 200, 90, 4, -1 } };
static PALETTEENTRY pal[NCOL];
static int iTurn, cFrames;
static BOOL fPause, fRun = TRUE, fFull, fPaletteDevice;
static struct { LOGPALETTE lp; PALETTEENTRY more[NCOL]; } lpal;

static void Say(LPCSTR fmt, ...)
{
    char sz[160];
    lstrcpy(sz, "plasma: ");
    wvsprintf(sz + 8, fmt, (LPSTR)(&fmt + 1));
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

static void MakePalette(void)
{
    int i;
    for (i = 0; i < NCOL; i++) {
        double a = i * 6.283185307 / NCOL;
        pal[i].peRed = (BYTE)(127.5 + 127 * sin(a));
        pal[i].peGreen = (BYTE)(127.5 + 127 * sin(a + 2.094));
        pal[i].peBlue = (BYTE)(127.5 + 127 * sin(a + 4.188));
        pal[i].peFlags = PC_RESERVED;
    }
    lpal.lp.palVersion = 0x300;
    lpal.lp.palNumEntries = NCOL;
    _fmemcpy(lpal.lp.palPalEntry, pal, sizeof pal);
    hPal = CreatePalette(&lpal.lp);
}

/* Colour table of palette indexes (DIB_PAL_COLORS), bits bottom up. */
static void MakePicture(void)
{
    LPBITMAPINFOHEADER bi;
    WORD FAR *pi;
    BYTE _huge *p;
    int x, y;
    static double sx[CX];
    hDib = GlobalAlloc(GHND, sizeof(BITMAPINFOHEADER) + 256 * 2 + (DWORD)CX * CY);
    bi = (LPBITMAPINFOHEADER)GlobalLock(hDib);
    bi->biSize = sizeof *bi;
    bi->biWidth = CX;
    bi->biHeight = CY;
    bi->biPlanes = 1;
    bi->biBitCount = 8;
    pi = (WORD FAR *)(bi + 1);
    for (x = 0; x < 256; x++) pi[x] = x % NCOL;
    p = (BYTE _huge *)(pi + 256);
    for (x = 0; x < CX; x++) sx[x] = sin(x / 24.0);
    for (y = 0; y < CY; y++) {
        double sy = cos(y / 17.0);
        for (x = 0; x < CX; x++) {
            double v = sx[x] + sy + sin((x + y) / 31.0) + sin(sqrt((double)(x - 128) * (x - 128) + (double)(y - 80) * (y - 80) + 1) / 13.0);
            *p++ = (BYTE)((v + 4) * (NCOL - 1) / 8);
        }
    }
    GlobalUnlock(hDib);
}

static void MakeSprite(HDC hdcRef)
{
    HDC hdc = CreateCompatibleDC(hdcRef);
    HBITMAP hOld;
    hbmMask = CreateBitmap(SPR, SPR, 1, 1, NULL);
    hbmBall = CreateCompatibleBitmap(hdcRef, SPR, SPR);
    hOld = SelectObject(hdc, hbmMask);
    PatBlt(hdc, 0, 0, SPR, SPR, WHITENESS);
    SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    Ellipse(hdc, 0, 0, SPR, SPR);
    SelectObject(hdc, hbmBall);
    PatBlt(hdc, 0, 0, SPR, SPR, BLACKNESS);
    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    Ellipse(hdc, 0, 0, SPR, SPR);
    SelectObject(hdc, GetStockObject(GRAY_BRUSH));
    Ellipse(hdc, 8, 8, SPR - 4, SPR - 4);
    SelectObject(hdc, hOld);
    DeleteDC(hdc);
    hbmBack = CreateCompatibleBitmap(hdcRef, CX, CY);
}

static void Picture(HDC hdc)
{
    LPBITMAPINFO bi = (LPBITMAPINFO)GlobalLock(hDib);
    HPALETTE hOld = SelectPalette(hdc, hPal, FALSE);
    RealizePalette(hdc);
    SetDIBitsToDevice(hdc, 0, 0, CX, CY, 0, 0, 0, CY, (LPSTR)bi + sizeof(BITMAPINFOHEADER) + 512, bi, DIB_PAL_COLORS);
    SelectPalette(hdc, hOld, TRUE);
    GlobalUnlock(hDib);
}

static void Frame(void)
{
    HDC hdc = GetDC(hMain), hdcMem, hdcSpr;
    HBITMAP hOld;
    HPALETTE hOldPal;
    RECT r;
    char sz[20];
    int i;
    if (fPaletteDevice) {
        PALETTEENTRY turned[NCOL];
        iTurn = (iTurn + 2) % NCOL;
        for (i = 0; i < NCOL; i++) turned[i] = pal[(i + iTurn) % NCOL];
        AnimatePalette(hPal, 0, NCOL, turned);
    } else {
        PALETTEENTRY turned[NCOL];
        iTurn = (iTurn + 2) % NCOL;
        for (i = 0; i < NCOL; i++) turned[i] = pal[(i + iTurn) % NCOL];
        SetPaletteEntries(hPal, 0, NCOL, turned);
    }
    hdcMem = CreateCompatibleDC(hdc);
    hOld = SelectObject(hdcMem, hbmBack);
    Picture(hdcMem);
    hdcSpr = CreateCompatibleDC(hdc);
    for (i = 0; i < 3; i++) {
        SelectObject(hdcSpr, hbmMask);
        BitBlt(hdcMem, spr[i].x, spr[i].y, SPR, SPR, hdcSpr, 0, 0, SRCAND);
        SelectObject(hdcSpr, hbmBall);
        BitBlt(hdcMem, spr[i].x, spr[i].y, SPR, SPR, hdcSpr, 0, 0, SRCPAINT);
        spr[i].x += spr[i].dx;
        spr[i].y += spr[i].dy;
        if (spr[i].x < 0 || spr[i].x > CX - SPR) { spr[i].dx = -spr[i].dx; spr[i].x += 2 * spr[i].dx; }
        if (spr[i].y < 0 || spr[i].y > CY - SPR) { spr[i].dy = -spr[i].dy; spr[i].y += 2 * spr[i].dy; }
    }
    DeleteDC(hdcSpr);
    SetBkMode(hdcMem, TRANSPARENT);
    SetTextColor(hdcMem, RGB(255, 255, 255));
    wsprintf(sz, "Frame %04d", ++cFrames);
    TextOut(hdcMem, 4, 4, sz, lstrlen(sz));
    GetClientRect(hMain, &r);
    hOldPal = SelectPalette(hdc, hPal, FALSE);
    RealizePalette(hdc);
    SetStretchBltMode(hdc, COLORONCOLOR);
    if (r.right == CX && r.bottom == CY) BitBlt(hdc, 0, 0, CX, CY, hdcMem, 0, 0, SRCCOPY);
    else StretchBlt(hdc, 0, 0, r.right, r.bottom, hdcMem, 0, 0, CX, CY, SRCCOPY);
    SelectPalette(hdc, hOldPal, TRUE);
    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    ReleaseDC(hMain, hdc);
}

static void FullScreen(HWND h)
{
    static RECT rOld;
    static DWORD dwStyle;
    static HMENU hMenu;
    fFull = !fFull;
    if (fFull) {
        GetWindowRect(h, &rOld);
        dwStyle = GetWindowLong(h, GWL_STYLE);
        hMenu = GetMenu(h);
        SetMenu(h, NULL);
        SetWindowLong(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOPMOST, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), SWP_DRAWFRAME);
        ShowCursor(FALSE);
    } else {
        ShowCursor(TRUE);
        SetWindowLong(h, GWL_STYLE, dwStyle);
        SetMenu(h, hMenu);
        SetWindowPos(h, HWND_NOTOPMOST, rOld.left, rOld.top, rOld.right - rOld.left, rOld.bottom - rOld.top, SWP_DRAWFRAME);
    }
}

LRESULT CALLBACK _export MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    PAINTSTRUCT ps;
    switch (m) {
    case WM_PAINT:
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        if (fPause) Frame();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_QUERYNEWPALETTE:
        InvalidateRect(h, NULL, FALSE);
        return TRUE;
    case WM_ACTIVATEAPP:
        fRun = w;
        return 0;
    case WM_CHAR:
        if (w == 'p') SendMessage(h, WM_COMMAND, 10, 0L);
        if (w == ' ') SendMessage(h, WM_COMMAND, 11, 0L);
        if (w == 'f' || (w == VK_ESCAPE && fFull)) SendMessage(h, WM_COMMAND, 13, 0L);
        return 0;
    case WM_COMMAND:
        switch (w) {
        case 10: fPause = !fPause; if (!fFull) CheckMenuItem(GetMenu(h), 10, fPause ? MF_CHECKED : MF_UNCHECKED); return 0;
        case 11: if (fPause) Frame(); return 0;
        case 12: {
            HDC hdc = GetDC(h);
            Say("frames %s, palette device %d, colours %d, bits %d", (LPSTR)(cFrames > 5 ? "ok" : "BAD"), fPaletteDevice,
                GetDeviceCaps(hdc, NUMCOLORS), GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
            ReleaseDC(h, hdc);
            return 0;
        }
        case 13: FullScreen(h); return 0;
        }
        break;
    case WM_DESTROY:
        if (fFull) ShowCursor(TRUE);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    HDC hdc;
    RECT r;
    DWORD dwNext;
    hInst = hInstance;
    if (!hPrev) {
        _fmemset(&wc, 0, sizeof wc);
        wc.style = CS_BYTEALIGNCLIENT;
        wc.lpfnWndProc = MainProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_CROSS);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.lpszMenuName = "Plasma";
        wc.lpszClassName = "Plasma";
        if (!RegisterClass(&wc)) return 1;
    }
    SetRect(&r, 0, 0, CX, CY);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, TRUE);
    hMain = CreateWindow("Plasma", "Plasma", WS_OVERLAPPEDWINDOW, 100, 100, r.right - r.left, r.bottom - r.top, NULL, NULL, hInst, NULL);
    MakePalette();
    MakePicture();
    hdc = GetDC(hMain);
    fPaletteDevice = (GetDeviceCaps(hdc, RASTERCAPS) & RC_PALETTE) != 0;
    MakeSprite(hdc);
    ReleaseDC(hMain, hdc);
    ShowWindow(hMain, nShow);
    GetClientRect(hMain, &r);
    if (r.right != CX || r.bottom != CY) Say("BAD client size %d x %d", r.right, r.bottom);
    if (lpCmd[0] == '/') { fPause = TRUE; CheckMenuItem(GetMenu(hMain), 10, MF_CHECKED); }
    dwNext = GetTickCount();
    for (;;) {
        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        } else if (fPause || !fRun) {
            WaitMessage();
        } else if (GetTickCount() >= dwNext) {
            Frame();
            dwNext = GetTickCount() + 40;
        }
    }
    DeleteObject(hPal);
    DeleteObject(hbmBack);
    DeleteObject(hbmMask);
    DeleteObject(hbmBall);
    GlobalFree(hDib);
    return msg.wParam;
}
