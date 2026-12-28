/* gauge - a library with its own window class, a system-wide hook and data that all programs using it share. */
#define STRICT
#include <windows.h>
#include <memory.h>
#include "gauge.h"

static HINSTANCE hLib;
static int cUsers, nShared;
static HHOOK hHook;
static WORD cKeys;
static HWND hNotify;
static HGLOBAL hStore;                       /* name\0value\0 pairs, GMEM_SHARE */
static char szFmt[24];

typedef struct { int nPos; COLORREF rgb; HFONT hFont; } GAUGE;       /* in the window's extra bytes via a handle */

LRESULT CALLBACK GaugeProc(HWND h, UINT m, WPARAM w, LPARAM l);

int FAR PASCAL LibMain(HINSTANCE hInstance, WORD wDataSeg, WORD cbHeap, LPSTR lpCmd)
{
    WNDCLASS wc;
    if (cbHeap) UnlockData(0);
    hLib = hInstance;
    LoadString(hLib, 1, szFmt, sizeof szFmt);
    _fmemset(&wc, 0, sizeof wc);
    wc.style = CS_GLOBALCLASS | CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = GaugeProc;
    wc.cbWndExtra = sizeof(HLOCAL);
    wc.hInstance = hLib;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = GAUGECLASS;
    return RegisterClass(&wc);
}

int FAR PASCAL WEP(int nParam)
{
    if (hStore) GlobalFree(hStore);
    return 1;
}

static void Draw(HWND h, HDC hdc, GAUGE *p)
{
    RECT r, rFill;
    char sz[24];
    COLORREF back = GetSysColor(COLOR_WINDOW);
    BOOL fVert = (GetWindowLong(h, GWL_STYLE) & GS_VERT) != 0;
    int i;
    DWORD ext;
    HFONT hf = p->hFont ? SelectObject(hdc, p->hFont) : NULL;
    GetClientRect(h, &r);
    rFill = r;
    if (fVert) rFill.top = r.bottom - MulDiv(r.bottom, p->nPos, 100);
    else rFill.right = MulDiv(r.right, p->nPos, 100);
    wsprintf(sz, szFmt, p->nPos);
    ext = GetTextExtent(hdc, sz, lstrlen(sz));
    SetTextAlign(hdc, TA_CENTER | TA_TOP);
    /* The text is drawn twice, each half in the colour of the other half's ground. */
    for (i = 0; i < 2; i++) {
        SetBkColor(hdc, i ? back : p->rgb);
        SetTextColor(hdc, i ? p->rgb : back);
        ExtTextOut(hdc, r.right / 2, (r.bottom - (int)HIWORD(ext)) / 2, ETO_OPAQUE | ETO_CLIPPED, &rFill, sz, lstrlen(sz), NULL);
        if (fVert) { rFill.bottom = rFill.top; rFill.top = 0; }
        else { rFill.left = rFill.right; rFill.right = r.right; }
    }
    if (hf) SelectObject(hdc, hf);
}

LRESULT CALLBACK GaugeProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    HLOCAL hg = (HLOCAL)GetWindowWord(h, 0);
    GAUGE *p = hg ? (GAUGE *)LocalLock(hg) : NULL;
    LRESULT lr = 0;
    PAINTSTRUCT ps;
    RECT r;
    int n;
    switch (m) {
    case WM_CREATE:
        hg = LocalAlloc(LHND, sizeof(GAUGE));
        SetWindowWord(h, 0, (WORD)hg);
        ((GAUGE *)LocalLock(hg))->rgb = RGB(0, 0, 160);
        LocalUnlock(hg);
        return 0;
    case WM_NCDESTROY:
        if (hg) { LocalUnlock(hg); LocalFree(hg); SetWindowWord(h, 0, 0); }
        return DefWindowProc(h, m, w, l);
    case GM_SETPOS:
        lr = p->nPos;
        n = min(100, max(0, (int)w));
        if (n != p->nPos) {
            p->nPos = n;
            InvalidateRect(h, NULL, FALSE);
            UpdateWindow(h);
            if (n == 100) SendMessage(GetParent(h), WM_COMMAND, GetDlgCtrlID(h), MAKELPARAM(h, GN_FULL));
        }
        break;
    case GM_GETPOS: lr = p->nPos; break;
    case GM_SETRGB: p->rgb = l; InvalidateRect(h, NULL, FALSE); break;
    case WM_SETFONT: p->hFont = (HFONT)w; InvalidateRect(h, NULL, FALSE); break;
    case WM_GETFONT: lr = (LRESULT)(DWORD)(WORD)p->hFont; break;
    case WM_GETDLGCODE: lr = DLGC_WANTARROWS; break;
    case WM_LBUTTONDOWN:
        SetFocus(h);
        SetCapture(h);
        /* fall through */
    case WM_MOUSEMOVE:
        if (GetCapture() == h) {
            GetClientRect(h, &r);
            n = GetWindowLong(h, GWL_STYLE) & GS_VERT ? MulDiv(r.bottom - (int)HIWORD(l), 100, r.bottom) : MulDiv((int)LOWORD(l), 100, r.right);
            SendMessage(h, GM_SETPOS, n, 0L);
        }
        break;
    case WM_LBUTTONUP: if (GetCapture() == h) ReleaseCapture(); break;
    case WM_KEYDOWN:
        if (w == VK_LEFT || w == VK_DOWN) SendMessage(h, GM_SETPOS, max(0, p->nPos - 1), 0L);
        if (w == VK_RIGHT || w == VK_UP) SendMessage(h, GM_SETPOS, p->nPos + 1, 0L);
        break;
    case WM_ERASEBKGND: lr = 1; break;
    case WM_PAINT:
        BeginPaint(h, &ps);
        Draw(h, ps.hdc, p);
        EndPaint(h, &ps);
        break;
    default: lr = DefWindowProc(h, m, w, l);
    }
    if (p && GetWindowWord(h, 0)) LocalUnlock(hg);
    return lr;
}

int FAR PASCAL GaugeUsers(void) { return GetModuleUsage(hLib); }
int FAR PASCAL GaugeShare(int nAdd) { return nShared += nAdd; }

LRESULT CALLBACK KeyProc(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION && !(HIWORD(l) & 0x8000)) {
        cKeys++;
        if (hNotify) PostMessage(hNotify, WM_USER, w, MAKELPARAM(GetCurrentTask(), 0));
    }
    return CallNextHookEx(hHook, code, w, l);
}

BOOL FAR PASCAL GaugeHook(HWND h, BOOL fOn)
{
    if (fOn && !hHook) { hNotify = h; hHook = SetWindowsHookEx(WH_KEYBOARD, KeyProc, hLib, NULL); return hHook != NULL; }
    if (!fOn && hHook) { BOOL f = UnhookWindowsHookEx(hHook); hHook = NULL; hNotify = NULL; return f; }
    return FALSE;
}
WORD FAR PASCAL GaugeKeys(void) { return cKeys; }

BOOL FAR PASCAL GaugePut(LPCSTR lpName, LPCSTR lpValue)
{
    LPSTR p;
    DWORD cbOld = hStore ? GlobalSize(hStore) : 0L, cbNew = lstrlen(lpName) + lstrlen(lpValue) + 2;
    HGLOBAL hg = hStore ? GlobalReAlloc(hStore, cbOld + cbNew + 1, GMEM_MOVEABLE | GMEM_ZEROINIT)
                        : GlobalAlloc(GMEM_MOVEABLE | GMEM_SHARE | GMEM_ZEROINIT, cbNew + 1);
    if (!hg) return FALSE;
    hStore = hg;
    p = (LPSTR)GlobalLock(hStore);
    while (*p) p += lstrlen(p) + 1;
    lstrcpy(p, lpName);
    lstrcpy(p + lstrlen(p) + 1, lpValue);
    GlobalUnlock(hStore);
    return TRUE;
}

int FAR PASCAL GaugeGet(LPCSTR lpName, LPSTR lpBuf, int cb)
{
    LPSTR p;
    int n = 0;
    lpBuf[0] = 0;
    if (!hStore) return 0;
    for (p = (LPSTR)GlobalLock(hStore); *p; ) {
        LPSTR v = p + lstrlen(p) + 1;
        if (!lstrcmpi(p, lpName)) { lstrcpyn(lpBuf, v, cb); n = lstrlen(lpBuf); }      /* the last one counts */
        p = v + lstrlen(v) + 1;
    }
    GlobalUnlock(hStore);
    return n;
}
