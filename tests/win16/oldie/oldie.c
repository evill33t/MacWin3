/* oldie - a program marked for Windows 3.0 with the habits of its time: near pointers made from lParam because the
 * stack lies in the data segment, exports by hand, ChangeMenu, the first kind of hooks, a private local heap in a
 * global block, resources read through a file handle, menu templates with flags of one byte, and a window that is
 * destroyed after the message loop. Every check is a line in the list and on the debug output; the exit code is the
 * number of failed ones.
 */
#define WINVER 0x0300
#include <windows.h>
#include <string.h>
#include "oldie.h"

long FAR PASCAL MainProc(HWND, WORD, WORD, LONG);
BOOL FAR PASCAL PanelProc(HWND, WORD, WORD, LONG);
DWORD FAR PASCAL MsgHook(int, WORD, LONG);
WORD FAR PASCAL TimerProc(HWND, WORD, int, DWORD);
BOOL FAR PASCAL EnumProc(HWND, LONG);

static HANDLE hInst;
static HWND hList, hMain;
static int cBad, cOk, cHook, cTimer, cEnum;
static BOOL fNear, fNearText;
static FARPROC lpfnHook, lpfnOldHook;
static int nInstance = 1;
static char szClass[] = "Oldie", szTitle[] = "Oldie";

static void Check(BOOL f, LPSTR lpsz)
{
    char sz[120];
    lstrcpy(sz, f ? "ok  " : "BAD ");
    lstrcat(sz, lpsz);
    SendMessage(hList, LB_ADDSTRING, 0, (LONG)(LPSTR)sz);
    if (f) cOk++; else cBad++;
    lstrcat(sz, "\r\n");
    OutputDebugString(sz);
}

/* ---- menus ---- */
static BYTE rgbMenu[] = {
    MF_POPUP, 'O', 'l', 'd', 0,
        0, 0x2C, 1, 'O', 'n', 'e', 0,
        MF_CHECKED | MF_END, 0x2D, 1, 'T', 'w', 'o', 0,
    MF_END, 0x2E, 1, 'L', 'a', 's', 't', 0
};
static void Menus(void)
{
    HMENU hm = GetMenu(hMain), hSub = GetSubMenu(hm, 0), hOld;
    char sz[20];

    ChangeMenu(hSub, 0, "&Second", IDM_FIRST + 1, MF_APPEND);
    ChangeMenu(hSub, IDM_FIRST, "F&ront", IDM_FIRST + 2, MF_BYCOMMAND | MF_INSERT);
    ChangeMenu(hSub, IDM_FIRST + 1, "&Changed", IDM_FIRST + 3, MF_BYCOMMAND | MF_CHANGE);
    Check(GetMenuItemCount(hSub) == 3 && GetMenuItemID(hSub, 0) == IDM_FIRST + 2, "ChangeMenu inserts and appends");
    GetMenuString(hSub, IDM_FIRST + 3, sz, sizeof sz, MF_BYCOMMAND);
    Check(!strcmp(sz, "&Changed"), "ChangeMenu changes");
    ChangeMenu(hSub, IDM_FIRST + 2, NULL, 0, MF_BYCOMMAND | MF_DELETE);
    Check(GetMenuItemCount(hSub) == 2, "ChangeMenu deletes");
    hOld = LoadMenuIndirect((LPSTR)rgbMenu);
    Check(hOld && GetMenuItemCount(hOld) == 2, "template of Windows 2.x");
    hSub = GetSubMenu(hOld, 0);
    GetMenuString(hSub, 0x012D, sz, sizeof sz, MF_BYCOMMAND);
    Check(!strcmp(sz, "Two") && (GetMenuState(hSub, 0x012D, MF_BYCOMMAND) & MF_CHECKED), "its items");
    DestroyMenu(hOld);
    DrawMenuBar(hMain);
}

/* ---- memory ---- */
static void Heaps(void)
{
    HANDLE hg = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4096L);
    WORD sel, h1, h2, cb, p;

    GlobalLock(hg);
    sel = HIWORD(GlobalHandle(hg)) ? HIWORD(GlobalLock(hg)) : 0;
    Check(sel && LocalInit(sel, 0, 4095), "LocalInit in a global block");
    _asm {
        push    ds
        mov     ds, sel
        mov     ax, LMEM_MOVEABLE or LMEM_ZEROINIT
        push    ax
        mov     ax, 100
        push    ax
        call    far ptr LocalAlloc
        mov     h1, ax
        push    ax
        call    far ptr LocalSize
        mov     cb, ax
        mov     ax, LMEM_FIXED
        push    ax
        mov     ax, 50
        push    ax
        call    far ptr LocalAlloc
        mov     h2, ax
        push    h1
        call    far ptr LocalLock
        mov     p, ax
        pop     ds
    }
    Check(h1 && h2 && cb >= 100, "LocalAlloc with another DS");
    Check(p && p + 100 < 4096 && *((LPSTR)MAKELONG(p, sel) + 99) == 0, "LocalLock with another DS");
    GlobalUnlock(hg);
    GlobalUnlock(hg);
    GlobalFree(hg);
    Check(GetFreeSpace(0) > 100000L && GlobalCompact(0L) > 60000L, "free memory");
}

/* ---- resources and files ---- */
static void Files(void)
{
    HANDLE hr = FindResource(hInst, "table", "TABLE");
    int fh = AccessResource(hInst, hr);
    OFSTRUCT of;
    char sz[80];

    memset(sz, 0, sizeof sz);
    Check(fh >= 0 && _lread(fh, sz, 12) == 12 && !strncmp(sz, "0123456789BA", 12), "AccessResource reads the resource");
    if (fh >= 0) _lclose(fh);
    Check(SizeofResource(hInst, hr) >= 16, "SizeofResource");
    Check(OpenFile("OLDIE.EXE", &of, OF_EXIST) != -1 && of.fFixedDisk, "OpenFile finds the program");
    AnsiToOem(of.szPathName, sz);
    OemToAnsi(sz, sz);
    Check(!lstrcmpi(sz, of.szPathName), "AnsiToOem and back");
}

/* ---- metafiles ---- */
static void Pictures(void)
{
    HDC hdc = CreateMetaFile(NULL), hdcMem, hdcWin;
    HANDLE hmf, hBits;
    HBITMAP hbm, hbmOld;
    DWORD rgb;

    SelectObject(hdc, GetStockObject(GRAY_BRUSH));
    Rectangle(hdc, 2, 2, 20, 20);
    hmf = CloseMetaFile(hdc);
    hBits = GetMetaFileBits(hmf);
    Check(hBits && GlobalSize(hBits) > 18L, "GetMetaFileBits");
    hmf = SetMetaFileBits(hBits);
    hdcWin = GetDC(hMain);
    hdcMem = CreateCompatibleDC(hdcWin);
    hbm = CreateDiscardableBitmap(hdcWin, 30, 30);
    ReleaseDC(hMain, hdcWin);
    hbmOld = SelectObject(hdcMem, hbm);
    PatBlt(hdcMem, 0, 0, 30, 30, WHITENESS);
    PlayMetaFile(hdcMem, hmf);
    rgb = GetPixel(hdcMem, 10, 10);
    Check(rgb != 0xFFFFFFL && rgb != 0L && GetPixel(hdcMem, 25, 25) == 0xFFFFFFL, "PlayMetaFile");
    SelectObject(hdcMem, hbmOld);
    DeleteDC(hdcMem);
    DeleteObject(hbm);
    DeleteMetaFile(hmf);
}

/* ---- windows ---- */
static void Windows(void)
{
    FARPROC lpfn = MakeProcInstance((FARPROC)PanelProc, hInst);
    HWND hDlg = CreateDialog(hInst, "panel", hMain, lpfn);
    char sz[80];

    Check(hDlg && !DlgDirList(hDlg, "OLDIE.EXE", ID_NAMES, ID_PATH, 0), "DlgDirList leaves a plain file name alone");
    lstrcpy(sz, "OLD*.EXE");
    Check(DlgDirList(hDlg, sz, ID_NAMES, ID_PATH, 0) && !strcmp(sz, "OLD*.EXE"), "DlgDirList with a pattern");
    SendDlgItemMessage(hDlg, ID_NAMES, LB_SETCURSEL, 0, 0L);
    sz[0] = 0;
    Check(!DlgDirSelect(hDlg, sz, ID_NAMES) && !lstrcmpi(sz, "oldie.exe"), "DlgDirSelect");
    DestroyWindow(hDlg);
    FreeProcInstance(lpfn);
    lpfn = MakeProcInstance((FARPROC)EnumProc, hInst);
    EnumTaskWindows(GetCurrentTask(), lpfn, 7L);
    Check(cEnum == 1, "EnumTaskWindows");
    FreeProcInstance(lpfn);
    Check(GetCurrentTime() / 1000 == GetTickCount() / 1000 || GetTickCount() % 1000 < 50, "GetCurrentTime");
    Check(LOBYTE(GetVersion()) == 3, "GetVersion");
}

BOOL FAR PASCAL PanelProc(HWND h, WORD m, WORD w, LONG l)
{
    return m == WM_INITDIALOG;
}
BOOL FAR PASCAL EnumProc(HWND h, LONG l)
{
    if (h == hMain && l == 7L) cEnum++;
    return TRUE;
}
DWORD FAR PASCAL MsgHook(int nCode, WORD w, LONG l)
{
    LPMSG lpmsg = (LPMSG)l;
    if (nCode >= 0 && lpmsg->message == WM_TIMER) cHook++;
    return DefHookProc(nCode, w, l, (FARPROC FAR *)&lpfnOldHook);
}
WORD FAR PASCAL TimerProc(HWND h, WORD m, int id, DWORD dw)
{
    if (h == hMain && m == WM_TIMER && ++cTimer == 3) {
        KillTimer(h, id);
        Check(cHook >= 3, "SetWindowsHook sees the messages");
        UnhookWindowsHook(WH_GETMESSAGE, lpfnHook);
        Check(cBad == 0, "done");
    }
    return 0;
}

long FAR PASCAL MainProc(HWND h, WORD m, WORD w, LONG l)
{
    switch (m) {
    case WM_CREATE: {
        /* The whole program is one data segment, stack included, so the offset is enough. */
        CREATESTRUCT NEAR *pcs = (CREATESTRUCT NEAR *)LOWORD(l);
        fNear = pcs->cx == 380 && pcs->hInstance == hInst;
        fNearText = !lstrcmp(pcs->lpszName, szTitle);
        hList = CreateWindow("listbox", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL, 0, 0, 0, 0, h, ID_LIST, hInst, NULL);
        return 0;
    }
    case WM_SIZE:
        MoveWindow(hList, 0, 0, LOWORD(l), HIWORD(l), TRUE);
        return 0;
    case WM_CTLCOLOR:
        if (HIWORD(l) == CTLCOLOR_LISTBOX) {
            SetTextColor(w, RGB(0, 0, 128));
            return GetStockObject(WHITE_BRUSH);
        }
        break;
    case WM_CLOSE:
        PostQuitMessage(cBad);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int PASCAL WinMain(HANDLE hInstance, HANDLE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    FARPROC lpfnTimer;

    hInst = hInstance;
    if (!hPrev) {
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = MainProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = COLOR_WINDOW + 1;
        wc.lpszMenuName = "main";
        wc.lpszClassName = szClass;
        if (!RegisterClass(&wc)) return 99;
    } else {
        GetInstanceData(hPrev, (NPSTR)&nInstance, sizeof nInstance);
        nInstance++;
    }
    hMain = CreateWindow(szClass, szTitle, WS_OVERLAPPEDWINDOW, 100 * nInstance, 60, 380, 420, NULL, NULL, hInst, NULL);
    ShowWindow(hMain, nShow);
    UpdateWindow(hMain);
    if (hPrev) Check(nInstance == 2, "GetInstanceData");
    Check(fNear, "near pointer to the creation data");
    Check(fNearText, "far pointer in the creation data");
    Menus();
    Heaps();
    Files();
    Pictures();
    Windows();
    lpfnHook = MakeProcInstance((FARPROC)MsgHook, hInst);
    lpfnOldHook = SetWindowsHook(WH_GETMESSAGE, lpfnHook);
    lpfnTimer = MakeProcInstance((FARPROC)TimerProc, hInst);
    SetTimer(hMain, 1, 60, lpfnTimer);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    DestroyWindow(hMain);
    if (!hPrev) UnregisterClass(szClass, hInst);
    return msg.wParam;
}
