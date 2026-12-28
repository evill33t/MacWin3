/* The library that conform loads: entry and exit, a data segment of its own, calls in both directions. */
#define STRICT
#include <windows.h>

static int nMain, nTick;
static HINSTANCE hSelf;
static WORD wHeap, wSeg;
static BOOL bCmdLine;
static int FAR *lpExit;                 /* memory of the program that WEP writes to */
static char szData[] = "library data";
static HHOOK hHook;
static int nHook;

int CALLBACK LibMain(HINSTANCE h, WORD seg, WORD heap, LPSTR cmd)
{
    nMain++;
    hSelf = h;
    wSeg = seg;
    wHeap = heap;
    bCmdLine = cmd != NULL;
    if (heap) UnlockData(0);
    return 1;
}

int CALLBACK _export WEP(int code)
{
    if (lpExit) *lpExit = code + 100;
    return 1;
}

int CALLBACK _export DllLoads(void) { return nMain; }
HINSTANCE CALLBACK _export DllSelf(void) { return hSelf; }
WORD CALLBACK _export DllHeap(void) { return wHeap; }
void CALLBACK _export DllSetExit(int FAR *p) { lpExit = p; }
LPSTR CALLBACK _export DllString(void) { return szData; }
BOOL CALLBACK _export DllSegments(void)     /* DS is that of the library, SS that of the caller */
{
    WORD wDS, wSS;
    _asm mov wDS, ds
    _asm mov wSS, ss
    return wDS == wSeg && wDS != wSS;
}
LONG CALLBACK _export DllArgs(int a, LONG b, LPSTR s, char c) { return a * 1000000L + b * 100L + lstrlen(s) * 10 + (c == 'c'); }
int FAR _cdecl _export DllCdecl(int n, ...)
{
    int sum = 0;
    int FAR *p = (int FAR *)&n + 1;
    while (n--) sum += *p++;
    return sum;
}
int CALLBACK _export DllCallBack(FARPROC f, int n)
{
    int sum = 0;
    while (n) sum += ((int (CALLBACK *)(int))f)(n--);
    return sum;
}
HLOCAL CALLBACK _export DllLocal(UINT cb)   /* from the heap of the library */
{
    HLOCAL h = LocalAlloc(LPTR, cb);
    if (h) LocalFree(h);
    return h;
}

LRESULT CALLBACK _export DllWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_USER + 1) return MAKELONG(wSeg != 0, 77);
    return DefWindowProc(h, msg, wp, lp);
}
ATOM CALLBACK _export DllRegister(void)     /* a class for everybody */
{
    WNDCLASS wc;
    wc.style = CS_GLOBALCLASS;
    wc.lpfnWndProc = DllWndProc;
    wc.cbClsExtra = wc.cbWndExtra = 0;
    wc.hInstance = hSelf;
    wc.hIcon = NULL;
    wc.hCursor = NULL;
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "ConfDllClass";
    return RegisterClass(&wc);
}
BOOL CALLBACK _export DllUnregister(void) { return UnregisterClass("ConfDllClass", hSelf); }

LRESULT CALLBACK _export DllHookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0) nHook++;
    return CallNextHookEx(hHook, code, wp, lp);
}
int CALLBACK _export DllHook(BOOL on)       /* for all programs; returns what was counted */
{
    if (on) {
        nHook = 0;
        hHook = SetWindowsHookEx(WH_CALLWNDPROC, (HOOKPROC)DllHookProc, hSelf, NULL);
        return hHook != NULL;
    }
    UnhookWindowsHookEx(hHook);
    return nHook;
}

/* Called by MMSYSTEM at any time, so it only counts. */
void CALLBACK _export DllTick(UINT id, UINT msg, DWORD user, DWORD dw1, DWORD dw2) { nTick += (int)user; }
int CALLBACK _export DllTicks(void) { return nTick; }
