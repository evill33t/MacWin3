/* trouble - breaks in every way a program of the time broke, and watches the system through TOOLHELP the way
 * debuggers and message viewers did. Results are lines in a list box; "BAD" marks what a program could not
 * accept.
 */
#define STRICT
#include <windows.h>
#include <windowsx.h>
#include <memory.h>
#include "toolhelp.h"

static HINSTANCE hInst;
static HWND hMain, hList;
static FARPROC lpfnNotify, lpfnInt;
static BOOL fListening;

/* Events arrive in the middle of system calls of any task, so they are only recorded. */
#define MAXEV 200
static struct { WORD id; HTASK task; WORD a, b, c; char sz[24]; } ev[MAXEV];
static int cEv, cIn, cOut;

static void Line(LPCSTR fmt, ...)
{
    char sz[200];
    wvsprintf(sz, fmt, (LPSTR)(&fmt + 1));
    SendMessage(hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)sz);
    SendMessage(hList, LB_SETCURSEL, (WPARAM)SendMessage(hList, LB_GETCOUNT, 0, 0L) - 1, 0L);
}
#define CHECK(c, what) Line("%s %s", (LPSTR)((c) ? "ok " : "BAD"), (LPSTR)(what))

BOOL FAR PASCAL _export NotifyProc(WORD id, DWORD data)
{
    int i;
    if (id == NFY_TASKIN) { cIn++; return FALSE; }
    if (id == NFY_TASKOUT) { cOut++; return FALSE; }
    if (cEv == MAXEV) return FALSE;
    i = cEv++;
    ev[i].id = id;
    ev[i].task = GetCurrentTask();
    ev[i].a = LOWORD(data);
    ev[i].b = HIWORD(data);
    ev[i].sz[0] = 0;
    switch (id) {
    case NFY_LOADSEG: {
        NFYLOADSEG FAR *p = (NFYLOADSEG FAR *)data;
        ev[i].a = p->wSelector; ev[i].b = p->wSegNum; ev[i].c = p->wType << 8 | p->wcInstance;
        lstrcpyn(ev[i].sz, p->lpstrModuleName, sizeof ev[i].sz);
        break;
    }
    case NFY_STARTDLL: {
        NFYSTARTDLL FAR *p = (NFYSTARTDLL FAR *)data;
        ev[i].a = (WORD)p->hModule; ev[i].b = p->wCS; ev[i].c = p->wIP;
        break;
    }
    case NFY_OUTSTR:
        lstrcpyn(ev[i].sz, (LPSTR)data, sizeof ev[i].sz);
        break;
    case NFY_RIP: {
        NFYRIP FAR *p = (NFYRIP FAR *)data;
        ev[i].a = p->wExitCode; ev[i].b = p->wCS; ev[i].c = p->wIP;
        break;
    }
    case NFY_LOGERROR: {
        NFYLOGERROR FAR *p = (NFYLOGERROR FAR *)data;
        ev[i].a = (WORD)p->dwSize; ev[i].b = p->wErrCode;
        break;
    }
    case NFY_LOGPARAMERROR: {
        NFYLOGPARAMERROR FAR *p = (NFYLOGPARAMERROR FAR *)data;
        ev[i].a = (WORD)p->dwSize; ev[i].b = p->wErrCode; ev[i].c = LOWORD(p->lpBadParam);
        break;
    }
    }
    return FALSE;
}

static LPCSTR EventName(WORD id)
{
    static char *a[] = { "UNKNOWN", "LOADSEG", "FREESEG", "STARTDLL", "STARTTASK", "EXITTASK", "DELMODULE", "RIP",
                         "TASKIN", "TASKOUT", "INCHAR", "OUTSTR", "LOGERROR", "LOGPARAMERROR" };
    return id < 14 ? a[id] : "?";
}

static void Flush(void)
{
    int i;
    char szTask[12];
    TASKENTRY te;
    for (i = 0; i < cEv; i++) {
        te.dwSize = sizeof te;
        lstrcpy(szTask, "gone");
        if (TaskFindHandle(&te, ev[i].task)) lstrcpy(szTask, te.szModule);
        Line("%s %s %04X %u %u %s", (LPSTR)EventName(ev[i].id), (LPSTR)szTask, ev[i].a, ev[i].b, ev[i].c, (LPSTR)ev[i].sz);
    }
    if (cIn || cOut) CHECK(cIn > 0 && cIn - cOut <= 1 && cOut - cIn <= 1, "task switches come in pairs");
    cEv = cIn = cOut = 0;
}

static void Listen(WORD wFlags)
{
    if (!lpfnNotify) lpfnNotify = MakeProcInstance((FARPROC)NotifyProc, hInst);
    if (fListening) { CHECK(NotifyUnRegister(NULL), "NotifyUnRegister"); fListening = FALSE; Flush(); return; }
    CHECK(NotifyRegister(NULL, (LPFNNOTIFYCALLBACK)lpfnNotify, wFlags), "NotifyRegister");
    CHECK(!NotifyRegister(NULL, (LPFNNOTIFYCALLBACK)lpfnNotify, wFlags), "a second registration fails");
    fListening = TRUE;
}

/* ---- walking ---- */
int NEAR Probe(HTASK ht)
{
    STACKTRACEENTRY st;
    int c = 0;
    st.dwSize = sizeof st;
    if (StackTraceFirst(&st, ht)) do c++; while (c < 50 && StackTraceNext(&st));
    return c;
}

static void Walk(void)
{
    MODULEENTRY me;
    TASKENTRY te;
    GLOBALENTRY ge;
    LOCALENTRY le;
    LOCALINFO li;
    GLOBALINFO gi;
    CLASSENTRY ce;
    MEMMANINFO mm;
    SYSHEAPINFO sh;
    TIMERINFO ti;
    HMODULE hMod = GetModuleHandle("TROUBLE");
    char sz[260], buf[16];
    int c, cTasks = GetNumTasks();
    BOOL fSelf = FALSE, fData = FALSE;
    HLOCAL hl;
    DWORD dw;

    me.dwSize = sizeof me;
    for (c = 0, fSelf = ModuleFirst(&me); fSelf; fSelf = ModuleNext(&me)) { c++; if (me.hModule == hMod) fData = TRUE; }
    CHECK(c > 5 && fData, "module list has this program");
    CHECK(ModuleFindName(&me, "KERNEL") && !lstrcmp(me.szModule, "KERNEL"), "ModuleFindName");
    CHECK(ModuleFindHandle(&me, hMod) == hMod, "ModuleFindHandle");
    GetModuleFileName(hInst, sz, sizeof sz);
    CHECK(!lstrcmpi(sz, me.szExePath), "szExePath");
    me.dwSize = 3;
    CHECK(!ModuleFirst(&me), "a wrong dwSize fails");

    te.dwSize = sizeof te;
    for (c = 0, fSelf = TaskFirst(&te); fSelf; fSelf = TaskNext(&te)) c++;
    CHECK(c == cTasks || c == cTasks - 1, "as many tasks as GetNumTasks says, give or take the shell");
    CHECK(TaskFindHandle(&te, GetCurrentTask()) && te.hInst == hInst && te.hModule == hMod, "TaskFindHandle");
    CHECK(te.wStackTop < te.wStackMinimum && te.wStackMinimum <= te.wSP && te.wSP < te.wStackBottom, "stack limits");
    CHECK(!lstrcmp(te.szModule, "TROUBLE"), "task name");

    hl = LocalAlloc(LMEM_MOVEABLE, 77);
    LocalLock(hl);
    le.dwSize = sizeof le;
    for (c = 0, fData = FALSE, fSelf = LocalFirst(&le, (HGLOBAL)hInst); fSelf; fSelf = LocalNext(&le)) {
        c++;
        if (le.hHandle == hl) fData = le.wcLock == 1 && le.wSize >= 77 && (le.wFlags & LF_MOVEABLE) && le.wAddress;
    }
    li.dwSize = sizeof li;
    CHECK(fData, "local block found with its lock count");
    CHECK(LocalInfo(&li, (HGLOBAL)hInst) && (int)li.wcItems >= c && (int)li.wcItems <= c + 2, "LocalInfo");
    LocalUnlock(hl);
    LocalFree(hl);

    ge.dwSize = sizeof ge;
    for (c = 0, fData = FALSE, fSelf = GlobalFirst(&ge, GLOBAL_ALL); fSelf; fSelf = GlobalNext(&ge, GLOBAL_ALL)) {
        c++;
        if (ge.hOwner == hMod && ge.wType == GT_DGROUP) fData = ge.wHeapPresent;
    }
    gi.dwSize = sizeof gi;
    CHECK(fData, "DGROUP is in the global heap and has a local heap");
    CHECK(GlobalInfo(&gi) && (int)gi.wcItems >= c - 1 && (int)gi.wcItems <= c + 1, "GlobalInfo");
    CHECK(GlobalEntryModule(&ge, hMod, 1) && ge.wType == GT_CODE && ge.wData == 1, "code segment 1");
    CHECK(GlobalEntryHandle(&ge, (HGLOBAL)hInst) && ge.wType == GT_DGROUP, "GlobalEntryHandle");

    ce.dwSize = sizeof ce;
    for (fData = FALSE, fSelf = ClassFirst(&ce); fSelf; fSelf = ClassNext(&ce))
        if (!lstrcmpi(ce.szClassName, "Trouble")) fData = ce.hInst == hInst || ce.hInst == hMod;
    CHECK(fData, "window class");

    CHECK(Probe(GetCurrentTask()) >= 1, "stack trace");
    mm.dwSize = sizeof mm;
    CHECK(MemManInfo(&mm) && mm.wPageSize == 4096 && mm.dwTotalPages > 100, "MemManInfo");
    sh.dwSize = sizeof sh;
    CHECK(SystemHeapInfo(&sh) && sh.wUserFreePercent > 10 && sh.wUserFreePercent <= 100, "SystemHeapInfo");
    ti.dwSize = sizeof ti;
    dw = GetTickCount();
    CHECK(TimerCount(&ti) && ti.dwmsSinceStart >= dw && ti.dwmsSinceStart < dw + 1000, "TimerCount");
    lstrcpy(sz, "memory");
    CHECK(MemoryRead(SELECTOROF((LPSTR)sz), (DWORD)OFFSETOF((LPSTR)sz), buf, 7) == 7 && !lstrcmp(buf, sz), "MemoryRead");
    CHECK(MemoryWrite(SELECTOROF((LPSTR)sz), (DWORD)OFFSETOF((LPSTR)sz), "MEM", 3) == 3 && !lstrcmp(sz, "MEMory"), "MemoryWrite");
}

/* ---- breaking ---- */
static int NEAR Deep(int n)
{
    char a[400];
    a[0] = (char)n;
    return Deep(n + 1) + a[0];
}

static CATCHBUF cb;
static WORD wLastInt;

/* Entered by TOOLHELP; the frame is described with InterruptRegister. Leaves through Throw, which is how
 * programs of the time turned a fault into an error message. */
void FAR _loadds _export IntProc(void)
{
    WORD wBP, wInt;
    _asm mov wBP, bp
    wInt = *(WORD NEAR *)(wBP + 8);
    wLastInt = wInt;
    if (wInt == INT_GPFAULT || wInt == INT_DIV0) Throw(cb, 1);
}

static void Survive(void)
{
    volatile int z = 0;
    int i;
    lpfnInt = MakeProcInstance((FARPROC)IntProc, hInst);
    CHECK(InterruptRegister(NULL, lpfnInt), "InterruptRegister");
    for (i = 0; i < 2; i++) {
        if (!Catch(cb)) {
            if (i == 0) *(int FAR *)MAKELP(0, 0) = 1;
            else z = 5 / z;
            Line("BAD fault %d did not happen", i);
        } else Line("ok  survived interrupt %u", wLastInt);
    }
    CHECK(InterruptUnRegister(NULL), "InterruptUnRegister");
    FreeProcInstance(lpfnInt);
}

static void Command(HWND h, WORD w)
{
    volatile int z = 0;
    char sz[144];
    switch (w) {
    case 101: { LPSTR p = (LPSTR)MAKELP(hInst, 0xFFFF); p[0] = p[1] = 1; *(LPSTR)MAKELP(0x1234, 0) = 1; break; }
    case 102: z = 100 / z; break;
    case 103: ((FARPROC)MAKELP(0, 0))(); break;
    case 104: Deep(1); break;
    case 105: FatalExit(77); break;
    case 106: FatalAppExit(0, "This was a fatal error."); break;
    case 107: *(LPSTR)(LPVOID)Command = 0; break;
    case 201: OutputDebugString("trouble: hello debugger\r\n"); break;
    case 202: LogParamError(ERR_BAD_HWND, (FARPROC)IsWindow, (VOID FAR *)0x1234L); break;
    case 203: LogError(ERR_CREATEDLG, NULL); break;
    case 204: DebugOutput(DBF_TRACE | DBF_APPLICATION, "trace %d %s", 42, (LPSTR)"words"); break;
    case 301: Listen(NF_NORMAL | NF_RIP); break;
    case 302: Listen(NF_TASKSWITCH); break;
    case 303:
        GetModuleFileName(hInst, sz, sizeof sz);
        lstrcat(sz, " second");
        Line("WinExec %s", (LPSTR)(WinExec(sz, SW_SHOWNORMAL) >= 32 ? "ok" : "BAD"));
        break;
    case 304: {
        HINSTANCE hl = LoadLibrary("GAUGE.DLL");
        Line("LoadLibrary %s", (LPSTR)(hl >= HINSTANCE_ERROR ? "ok" : "BAD"));
        if (hl >= HINSTANCE_ERROR) FreeLibrary(hl);
        break;
    }
    case 305: Walk(); break;
    case 306: Survive(); break;
    case 307: SendMessage(hList, LB_RESETCONTENT, 0, 0L); break;
    }
}

LRESULT CALLBACK _export MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        hList = CreateWindow("LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 0, 0, 0, 0, h, (HMENU)1, hInst, NULL);
        return 0;
    case WM_SIZE:
        MoveWindow(hList, 0, 0, LOWORD(l), HIWORD(l), TRUE);
        return 0;
    case WM_COMMAND:
        if (w > 1) Command(h, w);
        return 0;
    case WM_DESTROY:
        if (fListening) NotifyUnRegister(NULL);
        PostQuitMessage(7);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    MSG msg;
    WNDCLASS wc;
    hInst = hInstance;
    if (lpCmd[0] == '@') {                     /* "@DBWIN.EXE": start a companion first */
        if (WinExec(lpCmd + 1, SW_SHOWNOACTIVATE) < 32) MessageBox(NULL, lpCmd + 1, "Cannot start", MB_OK);
        lpCmd = "";
    }
    if (!hPrev) {
        _fmemset(&wc, 0, sizeof wc);
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_EXCLAMATION);
        wc.lpfnWndProc = MainProc;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName = "Trouble";
        wc.lpszClassName = "Trouble";
        if (!RegisterClass(&wc)) return 1;
    }
    hMain = CreateWindow("Trouble", lpCmd[0] ? lpCmd : "Trouble", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, 0, 420, 380, NULL, NULL, hInst, NULL);
    ShowWindow(hMain, nShow);
    UpdateWindow(hMain);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
