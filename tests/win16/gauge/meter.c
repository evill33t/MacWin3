/* meter - uses gauge.dll. A dialog box is the main window and every copy of the program shows what the
 * others do: a counter in the library, a value in shared memory, a broadcast of a registered message and the title
 * of the first copy, fetched with GetInstanceData.
 */
#define STRICT
#include <windows.h>
#include <memory.h>
#include "gauge.h"

static char szFirst[20] = "nobody";
static HINSTANCE hInst;
static UINT wmShared;
static int nCopy = 1;

static void Say(LPCSTR fmt, ...)
{
    char sz[160];
    wsprintf(sz, "meter %d: ", nCopy);
    wvsprintf(sz + lstrlen(sz), fmt, (LPSTR)(&fmt + 1));
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

static void Refresh(HWND h)
{
    char sz[60], szVal[20];
    GaugeGet("last", szVal, sizeof szVal);
    wsprintf(sz, "Copy %d of %d, shared %d, first %s", nCopy, GaugeUsers(), GaugeShare(0), (LPSTR)szFirst);
    SetDlgItemText(h, 12, sz);
    wsprintf(sz, "Last \"%s\", keys %u", (LPSTR)szVal, GaugeKeys());
    SetDlgItemText(h, 13, sz);
}

LRESULT CALLBACK _export MeterProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    char sz[144];
    int i;
    if (m == wmShared && wmShared) {
        Refresh(h);
        SendDlgItemMessage(h, 11, GM_SETPOS, w, 0L);
        return 0;
    }
    switch (m) {
    case WM_COMMAND:
        switch (w) {
        case 10:
            if (HIWORD(l) == GN_FULL) Say("full");
            return 0;
        case 14:
            if (HIWORD(l) == EN_CHANGE) {
                GetDlgItemText(h, 14, sz, 20);
                GaugePut("last", sz);
                PostMessage(HWND_BROADCAST, wmShared, lstrlen(sz) * 10, 0L);
            }
            return 0;
        case 20:
            GetModuleFileName(hInst, sz, sizeof sz);
            i = WinExec(sz, SW_SHOWNORMAL);
            Say("started %s", (LPSTR)(i >= 32 ? "ok" : "BAD"));
            return 0;
        case 21:
            for (i = 0; i <= 100; i += 4) SendDlgItemMessage(h, 10, GM_SETPOS, i, 0L);
            GaugeShare(1);
            PostMessage(HWND_BROADCAST, wmShared, GaugeShare(0) * 25, 0L);
            return 0;
        case 22:
            Say("hook %d", GaugeHook(h, TRUE) || GaugeHook(h, FALSE));
            return 0;
        case IDCANCEL:
            DestroyWindow(h);
            return 0;
        }
        break;
    case WM_USER:                                    /* a key stroke somewhere */
        Say("key %u of %s program", w, (LPSTR)((HTASK)LOWORD(l) == GetCurrentTask() ? "this" : "another"));
        Refresh(h);
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefDlgProc(h, m, w, l);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    HWND h;
    char sz[20];
    hInst = hInstance;
    wmShared = RegisterWindowMessage("MeterShared");
    if (hPrev) {
        GetInstanceData(hPrev, (BYTE NEAR *)szFirst, sizeof szFirst);
        GetInstanceData(hPrev, (BYTE NEAR *)&nCopy, sizeof nCopy);
        nCopy++;
    } else {
        lstrcpy(szFirst, "Anna");
        _fmemset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = MeterProc;
        wc.cbWndExtra = DLGWINDOWEXTRA;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = "MeterDlg";
        if (!RegisterClass(&wc)) return 1;
    }
    h = CreateDialog(hInst, "Meter", NULL, NULL);
    if (!h) { Say("BAD no dialog"); return 2; }
    wsprintf(sz, "Meter %d", nCopy);
    SetWindowText(h, sz);
    SetWindowPos(h, NULL, 20 + (nCopy - 1) * 390, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    SendDlgItemMessage(h, 10, GM_SETPOS, 37, 0L);
    SendDlgItemMessage(h, 11, GM_SETRGB, 0, RGB(0, 128, 0));
    Refresh(h);
    ShowWindow(h, nShow);
    PostMessage(HWND_BROADCAST, wmShared, 10, 0L);
    while (GetMessage(&msg, NULL, 0, 0))
        if (!IsDialogMessage(h, &msg)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    PostMessage(HWND_BROADCAST, wmShared, 0, 0L);
    return 0;
}
