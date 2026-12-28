/* tasks - several instances of one program that work with each other and with Program Manager.
 *
 *   TASKS            the first window; starts partners, sends and posts messages to them, talks to PROGMAN with DDE
 *   TASKS partner    answers messages
 *   TASKS crash      writes through a bad pointer when told to
 *   TASKS leave      leaves without giving anything back when told to
 *
 * Results are lines in a list box and in TASKS.LOG in the Windows directory; "BAD" marks what is wrong.
 */
#define STRICT
#include <windows.h>
#include <windowsx.h>
#include <dde.h>
#include <string.h>

#define TM_ADD      (WM_USER + 1)   /* returns wParam + LOWORD(lParam) */
#define TM_BACK     (WM_USER + 2)   /* sends TM_ADD to the window in wParam and returns its answer + 1 */
#define TM_NOTE     (WM_USER + 3)   /* posted: counts */
#define TM_COUNT    (WM_USER + 4)   /* returns the count */
#define TM_BREAK    (WM_USER + 5)   /* crash / leave */
#define TM_EARLY    (WM_USER + 6)   /* ReplyMessage(77), then goes on working */
#define TM_WHO      (WM_USER + 7)   /* returns the current task */

#define ID_START    100
#define ID_SEND     101
#define ID_CRASH    102
#define ID_LEAVE    103
#define ID_GROUP    104
#define ID_LIST     105
#define ID_CLOSE    106
#define ID_DELETE   107
#define ID_ACTIVE   108

static char szClass[] = "TasksWnd";
static char szMode[16];
static HINSTANCE hInst;
static HWND hMain, hList;
static int cNotes, cActivate, cAppIn, cAppOut;
static HWND hServer;
static BOOL fInit, fAck;
static WORD wAckStatus;
static HGLOBAL hData;
static int cBad;

static void Line(LPCSTR fmt, ...)
{
    char sz[256];
    OFSTRUCT of;
    HFILE hf;
    char path[144];
    wvsprintf(sz, fmt, (LPSTR)(&fmt + 1));
    if (!_fmemcmp(sz, "BAD", 3)) cBad++;
    SendMessage(hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)sz);
    SendMessage(hList, LB_SETCURSEL, (WPARAM)SendMessage(hList, LB_GETCOUNT, 0, 0L) - 1, 0L);
    GetWindowsDirectory(path, sizeof path);
    lstrcat(path, "\\TASKS.LOG");
    hf = OpenFile(path, &of, OF_EXIST) == HFILE_ERROR ? _lcreat(path, 0) : _lopen(path, OF_WRITE);
    if (hf == HFILE_ERROR) return;
    _llseek(hf, 0L, 2);
    lstrcat(sz, "\r\n");
    _lwrite(hf, sz, lstrlen(sz));
    _lclose(hf);
}
#define CHECK(c, what) Line("%s %s", (LPSTR)((c) ? "ok " : "BAD"), (LPSTR)(what))

/* Lets other tasks and our own queue work for a while. */
static void Pump(DWORD ms)
{
    MSG msg;
    DWORD end = GetTickCount() + ms;
    do {
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    } while (GetTickCount() < end);
}

static HWND Partner(LPCSTR mode)
{
    char sz[32];
    wsprintf(sz, "Tasks %s", mode);
    return FindWindow(szClass, sz);
}

static HWND Start(LPCSTR mode)
{
    char path[160];
    UINT r;
    GetModuleFileName(hInst, path, sizeof path - 16);
    lstrcat(path, " ");
    lstrcat(path, mode);
    r = WinExec(path, SW_SHOWNOACTIVATE);
    Line("%s WinExec %s", (LPSTR)(r >= 32 ? "ok " : "BAD"), mode);
    return Partner(mode);
}

static void TestStart(void)
{
    HWND h = Start("partner");
    UINT n = GetNumTasks();
    CHECK(h != NULL, "the partner has its window when WinExec returns");
    CHECK(h && GetWindowTask(h) != GetCurrentTask(), "it is another task");
    CHECK(h && (HINSTANCE)GetWindowWord(h, GWW_HINSTANCE) != hInst, "with its own instance");
    CHECK(GetModuleUsage(hInst) >= 2, "of the same module");
    CHECK(n >= 2, "GetNumTasks counts it");
}

static void TestSend(void)
{
    HWND h = Partner("partner");
    LRESULT r;
    int i;
    if (!h) { CHECK(FALSE, "no partner"); return; }
    CHECK(SendMessage(h, TM_ADD, 40, 2L) == 42, "SendMessage returns the answer of the other task");
    CHECK((HTASK)SendMessage(h, TM_WHO, 0, 0L) == GetWindowTask(h), "which runs in its own task");
    CHECK(SendMessage(h, TM_BACK, (WPARAM)hMain, 5L) == 1006, "it can send back meanwhile");
    r = SendMessage(h, TM_EARLY, 0, 0L);
    CHECK(r == 77, "ReplyMessage answers early");
    for (i = 0; i < 5; i++) PostMessage(h, TM_NOTE, 0, 0L);
    CHECK(SendMessage(h, TM_COUNT, 0, 0L) == 0, "posted messages wait behind a sent one");
    Pump(100);
    CHECK(SendMessage(h, TM_COUNT, 0, 0L) == 5, "and arrive then");
    CHECK(PostAppMessage(GetWindowTask(h), TM_NOTE, 0, 0L), "PostAppMessage");
    Pump(100);
    CHECK(SendMessage(h, TM_COUNT, 0, 0L) == 6, "arrives without a window");
}

static void TestActive(void)
{
    HWND h = Partner("partner");
    int in = cAppIn, out = cAppOut;
    if (!h) { CHECK(FALSE, "no partner"); return; }
    SetActiveWindow(hMain);
    BringWindowToTop(h);
    Pump(150);
    CHECK(cAppOut == out + 1, "WM_ACTIVATEAPP leaves the first task once");
    CHECK(GetActiveWindow() == NULL || GetActiveWindow() == h, "the partner is active");
    SetActiveWindow(hMain);
    Pump(150);
    CHECK(cAppIn == in + 1, "and comes back once");
    CHECK(GetActiveWindow() == hMain, "the first window is active again");
}

static void TestBreak(LPCSTR mode)
{
    HWND h = Partner(mode);
    HTASK t;
    int i;
    if (!h) h = Start(mode);
    if (!h) { CHECK(FALSE, "no window to break"); return; }
    t = GetWindowTask(h);
    PostMessage(h, TM_BREAK, 0, 0L);
    for (i = 0; i < 100 && IsTask(t); i++) Pump(50);
    CHECK(!IsTask(t), "the broken task is gone");
    CHECK(!IsWindow(h), "with its window");
    CHECK(!OpenClipboard(hMain) ? FALSE : CloseClipboard(), "the clipboard is free");
    CHECK(GetCapture() == NULL, "the mouse is free");
    h = Partner("partner");
    if (h) CHECK(SendMessage(h, TM_ADD, 1, 1L) == 2, "the partner still answers");
}

/* ---- Program Manager ---- */
static BOOL Connect(void)
{
    ATOM a = GlobalAddAtom("PROGMAN"), t = GlobalAddAtom("PROGMAN");
    hServer = NULL;
    fInit = TRUE;
    SendMessage(HWND_BROADCAST, WM_DDE_INITIATE, (WPARAM)hMain, MAKELPARAM(a, t));
    fInit = FALSE;
    GlobalDeleteAtom(a);
    GlobalDeleteAtom(t);
    return hServer != NULL;
}

static BOOL Execute(LPCSTR cmd)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, lstrlen(cmd) + 1);
    DWORD end = GetTickCount() + 5000;
    lstrcpy(GlobalLock(h), cmd);
    GlobalUnlock(h);
    fAck = FALSE;
    if (!PostMessage(hServer, WM_DDE_EXECUTE, (WPARAM)hMain, MAKELPARAM(0, h))) { GlobalFree(h); return FALSE; }
    while (!fAck && GetTickCount() < end) Pump(10);
    GlobalFree(h);
    return fAck && (wAckStatus & 0x8000);
}

/* Reads an item ("" lists the groups) and shows its lines. */
static int Request(LPCSTR item, LPCSTR want)
{
    ATOM a = GlobalAddAtom(item);
    DWORD end = GetTickCount() + 5000;
    LPSTR p, q;
    BOOL found = FALSE;
    int n = 0;
    hData = NULL;
    fAck = FALSE;
    PostMessage(hServer, WM_DDE_REQUEST, (WPARAM)hMain, MAKELPARAM(CF_TEXT, a));
    while (!hData && !fAck && GetTickCount() < end) Pump(10);
    if (!hData) return -1;
    p = (LPSTR)((DDEDATA FAR *)GlobalLock(hData))->Value;
    while (*p) {
        for (q = p; *q && *q != '\r' && *q != '\n'; q++) ;
        if (q > p) {
            char c = *q;
            *q = 0;
            Line("    %.200s", p);
            if (_fstrstr(p, want)) found = TRUE;
            n++;
            *q = c;
        }
        while (*q == '\r' || *q == '\n') q++;
        p = q;
    }
    GlobalUnlock(hData);
    GlobalFree(hData);
    return found ? n : 0;
}

static void Disconnect(void)
{
    if (hServer) PostMessage(hServer, WM_DDE_TERMINATE, (WPARAM)hMain, 0L);
    Pump(200);
    hServer = NULL;
}

static void TestGroup(void)
{
    if (!Connect()) { CHECK(FALSE, "Program Manager does not answer"); return; }
    CHECK(TRUE, "Program Manager answers");
    CHECK(Execute("[CreateGroup(Tasks Group)]"), "CreateGroup");
    CHECK(Execute("[ShowGroup(Tasks Group,1)]"), "ShowGroup");
    CHECK(Execute("[AddItem(NOTEPAD.EXE,Our Notes)][AddItem(CLOCK.EXE,Our Clock)]"), "two AddItem in one command");
    CHECK(Execute("[ReplaceItem(Our Clock)][AddItem(CALC.EXE,Our Calculator)]"), "ReplaceItem");
    CHECK(Execute("[DeleteItem(Our Notes)]"), "DeleteItem");
    CHECK(!Execute("[NoSuchThing(1)]"), "an unknown command is refused");
    Disconnect();
}

static void TestList(void)
{
    if (!Connect()) { CHECK(FALSE, "Program Manager does not answer"); return; }
    CHECK(Request("PROGMAN", "Tasks Group") > 0 || Request("Groups", "Tasks Group") > 0, "the list of groups has ours");
    CHECK(Request("Tasks Group", "Our Calculator") > 0, "the group has the replaced item");
    Disconnect();
}

static void TestDelete(void)
{
    if (!Connect()) { CHECK(FALSE, "Program Manager does not answer"); return; }
    CHECK(Execute("[DeleteGroup(Tasks Group)]"), "DeleteGroup");
    CHECK(Request("Tasks Group", "Our") <= 0, "the group is gone");
    Disconnect();
}

LRESULT CALLBACK _export MainProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_CREATE:
        if (!*szMode)
            hList = CreateWindow("listbox", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 0, 0, 0, 0,
                                 h, (HMENU)1, hInst, NULL);
        return 0;
    case WM_SIZE:
        if (hList) MoveWindow(hList, 0, 0, LOWORD(l), HIWORD(l), TRUE);
        return 0;
    case WM_ACTIVATEAPP:
        if (w) cAppIn++; else cAppOut++;
        return 0;
    case TM_ADD: return w + LOWORD(l) + (*szMode ? 0 : 1000);
    case TM_BACK: return SendMessage((HWND)w, TM_ADD, 0, l) + 1;
    case TM_NOTE: cNotes++; return 0;
    case TM_COUNT: return cNotes;
    case TM_WHO: return (LRESULT)(WORD)GetCurrentTask();
    case TM_EARLY:
        ReplyMessage(77L);
        return 1;
    case TM_BREAK:
        /* Held things have to come back by themselves. */
        OpenClipboard(h);
        SetCapture(h);
        SetTimer(h, 1, 100, NULL);
        GetDC(h);
        if (!lstrcmp(szMode, "crash")) *(int FAR *)MAKELP(0x0007, 0) = 1;
        else FatalAppExit(0, "Leaving without a word.");
        return 0;
    case WM_DDE_INITIATE:
        break;
    case WM_DDE_ACK:
        if (fInit) {
            hServer = (HWND)w;
            GlobalDeleteAtom(LOWORD(l));
            GlobalDeleteAtom(HIWORD(l));
        } else {
            wAckStatus = LOWORD(l);
            fAck = TRUE;
        }
        return 0;
    case WM_DDE_DATA:
        hData = (HGLOBAL)LOWORD(l);
        GlobalDeleteAtom(HIWORD(l));
        return 0;
    case WM_DDE_TERMINATE: return 0;
    case WM_COMMAND:
        switch (w) {
        case ID_START: TestStart(); break;
        case ID_SEND: TestSend(); break;
        case ID_ACTIVE: TestActive(); break;
        case ID_CRASH: TestBreak("crash"); break;
        case ID_LEAVE: TestBreak("leave"); break;
        case ID_GROUP: TestGroup(); break;
        case ID_LIST: TestList(); break;
        case ID_DELETE: TestDelete(); break;
        case ID_CLOSE: DestroyWindow(h); return 0;
        default: return 0;
        }
        Line("done %u, %d bad", w, cBad);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, msg, w, l);
}

int PASCAL WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    MSG msg;
    HMENU bar = NULL, sub;
    char title[32];
    hInst = inst;
    lstrcpyn(szMode, cmd, sizeof szMode);
    if (!prev) {
        WNDCLASS wc;
        _fmemset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = MainProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = szClass;
        if (!RegisterClass(&wc)) return 1;
    }
    lstrcpy(title, "Tasks");
    if (*szMode) {
        lstrcat(title, " ");
        lstrcat(title, szMode);
    }
    bar = CreateMenu();
    sub = CreatePopupMenu();
    if (!*szMode) {
        AppendMenu(sub, MF_STRING, ID_START, "Start");
        AppendMenu(sub, MF_STRING, ID_SEND, "Send");
        AppendMenu(sub, MF_STRING, ID_ACTIVE, "Activate");
        AppendMenu(sub, MF_STRING, ID_CRASH, "Crash");
        AppendMenu(sub, MF_STRING, ID_LEAVE, "Leave");
        AppendMenu(sub, MF_STRING, ID_GROUP, "Make Group");
        AppendMenu(sub, MF_STRING, ID_LIST, "List Group");
        AppendMenu(sub, MF_STRING, ID_DELETE, "Delete Group");
    }
    AppendMenu(sub, MF_STRING, ID_CLOSE, "Close");
    AppendMenu(bar, MF_POPUP, (UINT)sub, *szMode ? "Partner" : "Test");
    hMain = CreateWindow(szClass, title, WS_OVERLAPPEDWINDOW, *szMode ? 440 : 20, *szMode ? 80 : 40, *szMode ? 260 : 400,
                         *szMode ? 160 : 420, NULL, bar, inst, NULL);
    if (!hMain) return 1;
    ShowWindow(hMain, show);
    UpdateWindow(hMain);
    while (GetMessage(&msg, NULL, 0, 0)) {
        if (!msg.hwnd && msg.message == TM_NOTE) cNotes++;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
