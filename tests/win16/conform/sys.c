/* Libraries, other tasks, and the smaller system libraries. */
#include "conform.h"
#include <string.h>
#include <shellapi.h>
#include <toolhelp.h>
#include <mmsystem.h>
#include <ver.h>
#include <lzexpand.h>
#include <print.h>

MODULE("sys.c")

static char b[400];

static void Wait(DWORD ms)
{
    DWORD t = GetTickCount();
    while (GetTickCount() - t < ms) Pump();
}

/* ---- a library ------------------------------------------------------------------------------------- */
int CALLBACK _export Square(int n) { return n * n; }

void TestDll(void)
{
    HINSTANCE h, h2;
    FARPROC f;
    static int nExit;
    HWND w;
    WNDCLASS wc;

    h = LoadLibrary("CONFDLL.DLL");
    CHECK(h >= HINSTANCE_ERROR);
    if (h < HINSTANCE_ERROR) return;
#define DLL(name) f = GetProcAddress(h, name); CHECK(f != NULL)
    DLL("DllLoads");
    CHECK(GetProcAddress(h, MAKEINTRESOURCE(2)) == f);
    EQ(((int (CALLBACK *)(void))f)(), 1);
    h2 = LoadLibrary("CONFDLL");
    CHECK(h2 == h);
    EQ(((int (CALLBACK *)(void))f)(), 1);                    /* LibMain runs once */
    EQ(GetModuleUsage(h), 2);
    DLL("DllSelf");
    CHECK(((HINSTANCE (CALLBACK *)(void))f)() == h);
    DLL("DllHeap");
    EQ(((WORD (CALLBACK *)(void))f)(), 2048);
    DLL("DllSegments");
    CHECK(((BOOL (CALLBACK *)(void))f)());
    DLL("DllString");
    EQS(((LPSTR (CALLBACK *)(void))f)(), "library data");
    DLL("DllArgs");
    EQ(((LONG (CALLBACK *)(int, LONG, LPSTR, char))f)(3, 1234L, "four", 'c'), 3123441L);
    DLL("_DllCdecl");
    EQ(((int (FAR _cdecl *)(int, ...))f)(3, 10, 20, 12), 42);
    DLL("DllCallBack");
    EQ(((int (CALLBACK *)(FARPROC, int))f)(PROC(FARPROC, Square), 4), 30);
    DLL("DllLocal");
    CHECK(((HLOCAL (CALLBACK *)(UINT))f)(1000) != NULL);
    CHECK(((HLOCAL (CALLBACK *)(UINT))f)(20000) != NULL);    /* its heap grows, too */
    EQ(LoadString(h, 1, b, sizeof b), 16);
    EQS(b, "From the library");
    EQ(LoadString(h, 17, b, sizeof b), 0);                   /* that one is in the program */
    GetModuleFileName(h, b, sizeof b);
    CHECK(_fstrstr(b, "\\CONFDLL.DLL") != NULL);

    /* A global class can be used without the handle of the library. */
    DLL("DllRegister");
    CHECK(((ATOM (CALLBACK *)(void))f)());
    CHECK(GetClassInfo(ghInst, "ConfDllClass", &wc));
    w = CreateWindow("ConfDllClass", "", WS_POPUP, 0, 0, 10, 10, NULL, NULL, ghInst, NULL);
    CHECK(w != NULL);
    EQ(SendMessage(w, WM_USER + 1, 0, 0L), MAKELONG(1, 77));
    DestroyWindow(w);
    DLL("DllUnregister");
    CHECK(((BOOL (CALLBACK *)(void))f)());

    DLL("DllHook");
    CHECK(((int (CALLBACK *)(BOOL))f)(TRUE));
    SendMessage(ghMain, WM_USER, 0, 0L);
    SendMessage(ghMain, WM_USER, 0, 0L);
    EQ(((int (CALLBACK *)(BOOL))f)(FALSE), 2);

    /* A multimedia timer, called back at the time of an interrupt. */
    DLL("DllTick");
    {
        TIMECAPS tc;
        UINT id;
        DWORD t = timeGetTime();
        EQ(timeGetDevCaps(&tc, sizeof tc), 0);
        CHECK(tc.wPeriodMin >= 1 && tc.wPeriodMax > 1000);
        timeBeginPeriod(5);
        id = timeSetEvent(20, 5, (LPTIMECALLBACK)f, 1L, TIME_PERIODIC);
        CHECK(id != 0);
        t = GetTickCount();
        while (GetTickCount() - t < 300) ;                   /* the program does not have to cooperate */
        EQ(timeKillEvent(id), 0);
        DLL("DllTicks");
        CHECK(((int (CALLBACK *)(void))f)() >= 6 && ((int (CALLBACK *)(void))f)() <= 20);
        timeEndPeriod(5);
    }

    DLL("DllSetExit");
    ((void (CALLBACK *)(int FAR *))f)(&nExit);
    FreeLibrary(h);
    EQ(nExit, 0);
    FreeLibrary(h);
    CHECK(nExit != 0);                                       /* WEP was called */
    CHECK(GetModuleHandle("CONFDLL") == NULL);
}

/* ---- another instance of this program ------------------------------------------------------------------- */
#define CM_PING   (WM_USER + 10)            /* returns what it got, plus one */
#define CM_FACTS  (WM_USER + 11)            /* wParam: which one */
#define CM_BLOCK  (WM_USER + 12)            /* writes to a global block */
#define CM_REPLY  (WM_USER + 13)            /* answers early */
#define CM_BACK   (WM_USER + 14)            /* sends a message back to the caller */

static HINSTANCE hPrevious;
static int nSecret = 5;                     /* every instance has its own */

LRESULT CALLBACK _export SecondProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case CM_PING: return lp + 1;
    case CM_FACTS:
        switch (wp) {
        case 0: return (LRESULT)(DWORD)(UINT)hPrevious;
        case 1: return nSecret;
        case 2: return InSendMessage();
        case 3: return GetModuleUsage(ghInst);
        case 4: return (LRESULT)(DWORD)(UINT)GetCurrentTask();
        case 5: { int n = 0; GetInstanceData(hPrevious, (NPSTR)&nSecret, sizeof nSecret); n = nSecret; nSecret = 5; return n; }
        case 6: return GlobalFindAtom("ConformShared");
        }
        return 0L;
    case CM_BLOCK: {
        LPSTR p = GlobalLock((HGLOBAL)wp);
        if (!p) return 0L;
        lstrcat(p, " and back");
        GlobalUnlock((HGLOBAL)wp);
        return 1L;
    }
    case CM_REPLY:
        ReplyMessage(123L);
        nSecret = 9;                                         /* runs after the sender went on */
        return 5L;
    case CM_BACK: return SendMessage((HWND)wp, WM_USER + 5, 0, 0L) + 1;
    case WM_DESTROY: PostQuitMessage(0); return 0L;
    }
    return DefWindowProc(h, msg, wp, lp);
}

int SecondInstance(HINSTANCE hPrev, int show)
{
    MSG msg;
    WNDCLASS wc;
    HWND h;

    hPrevious = hPrev;
    if (!hPrev) return 6;
    _fmemset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = SecondProc;
    wc.hInstance = ghInst;
    wc.lpszClassName = "ConformSecond";
    RegisterClass(&wc);
    nSecret = 8;
    h = CreateWindow("ConformSecond", "Second instance", WS_OVERLAPPEDWINDOW, 300, 200, 200, 150, NULL, NULL, ghInst, NULL);
    nSecret = 7;
    ShowWindow(h, show);
    while (GetMessage(&msg, NULL, 0, 0)) DispatchMessage(&msg);
    return 0;
}

void TestTasks(void)
{
    HWND h, w;
    DWORD t;
    HGLOBAL g;
    LPSTR p;
    int n = GetNumTasks();
    ATOM a;
    char cmd[160];

    wsprintf(cmd, "%sCONFORM.EXE second", (LPSTR)gDir);
    nSecret = 31;
    CHECK(WinExec(cmd, SW_SHOWNOACTIVATE) > 32);
    t = GetTickCount();
    while ((h = FindWindow("ConformSecond", NULL)) == NULL && GetTickCount() - t < 5000) Pump();
    CHECK(h != NULL);
    if (!h) return;
    EQ(GetNumTasks(), n + 1);
    CHECK(GetModuleUsage(ghInst) == 2);
    CHECK((HINSTANCE)GetWindowWord(h, GWW_HINSTANCE) != ghInst);
    CHECK(GetWindowTask(h) != GetCurrentTask());
    CHECK(GetActiveWindow() != h);                           /* SW_SHOWNOACTIVATE was passed on */
    EQ(SendMessage(h, CM_PING, 0, 0x7654321L), 0x7654322L);
    EQW(SendMessage(h, CM_FACTS, 0, 0L), ghInst);            /* hPrevInstance */
    EQ(SendMessage(h, CM_FACTS, 1, 0L), 7L);
    EQ(nSecret, 31);
    EQ(SendMessage(h, CM_FACTS, 2, 0L), 1L);
    EQ(SendMessage(h, CM_FACTS, 3, 0L), 2L);
    EQW(SendMessage(h, CM_FACTS, 4, 0L), GetWindowTask(h));
    EQ(SendMessage(h, CM_FACTS, 5, 0L), 31L);                /* GetInstanceData */
    a = GlobalAddAtom("ConformShared");
    EQW(SendMessage(h, CM_FACTS, 6, 0L), a);
    GlobalDeleteAtom(a);
    g = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 100);
    p = GlobalLock(g);
    lstrcpy(p, "there");
    GlobalUnlock(g);
    EQ(SendMessage(h, CM_BLOCK, (WPARAM)g, 0L), 1L);
    p = GlobalLock(g);
    EQS(p, "there and back");
    GlobalUnlock(g);
    GlobalFree(g);
    EQ(SendMessage(h, CM_REPLY, 0, 0L), 123L);
    w = MakeLog(WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, 0);
    gSwallow = WM_USER + 5;
    gSwallowResult = 77L;
    EQ(SendMessage(h, CM_BACK, (WPARAM)w, 0L), 78L);         /* a message while this one waits */
    gSwallow = 0;

    ShowWindow(w, SW_SHOWNORMAL);
    Wait(50);
    LogClear();
    SetActiveWindow(h);                                      /* activation between programs */
    BringWindowToTop(h);
    Wait(100);
    if (GetActiveWindow() == NULL) {                         /* seen from here nobody is active then */
        CHECK(LogOrder("NCACTIVATE ACTIVATE ACTIVATEAPP") || LogOrder("ACTIVATEAPP"));
        EQW(gLastWp[WM_ACTIVATEAPP], 0);
        LogClear();
        BringWindowToTop(w);
        Wait(100);
        CHECK(LogHas("ACTIVATEAPP"));
        EQW(gLastWp[WM_ACTIVATEAPP], 1);
    }
    DestroyWindow(w);

    PostMessage(h, WM_CLOSE, 0, 0L);
    t = GetTickCount();
    while (GetNumTasks() > (UINT)n && GetTickCount() - t < 5000) Pump();
    EQ(GetNumTasks(), n);
    CHECK(!IsWindow(h));
    EQ(GetModuleUsage(ghInst), 1);
    EQ(nSecret, 31);
}

/* ---- TOOLHELP ----------------------------------------------------------------------------------------------- */
void TestToolhelp(void)
{
    GLOBALENTRY ge;
    MODULEENTRY me;
    TASKENTRY te;
    CLASSENTRY ce;
    LOCALENTRY le;
    SYSHEAPINFO si;
    MEMMANINFO mm;
    TIMERINFO ti;
    STACKTRACEENTRY st;
    HGLOBAL h;
    LPSTR p;
    int n, found;
    BOOL ok;

    h = GlobalAlloc(GMEM_MOVEABLE, 5000);
    p = GlobalLock(h);
    ge.dwSize = sizeof ge;
    CHECK(GlobalEntryHandle(&ge, h));
    CHECK(ge.hBlock == h && ge.dwBlockSize >= 5000 && ge.dwBlockSize < 5100);
    EQW(GlobalHandleToSel(h), HIWORD(p));
    for (n = found = 0, ok = GlobalFirst(&ge, GLOBAL_ALL); ok && n < 20000; ok = GlobalNext(&ge, GLOBAL_ALL), n++) found += ge.hBlock == h;
    CHECK(n > 20);
    EQ(found, 1);
    lstrcpy(p, "memory");
    EQ(MemoryRead(HIWORD(p), 2L, b, 5), 5);
    EQS(b, "mory");
    EQ(MemoryWrite(HIWORD(p), 0L, "Me", 2), 2);
    EQS(p, "Memory");
    GlobalUnlock(h);
    GlobalFree(h);

    me.dwSize = sizeof me;
    CHECK(ModuleFindName(&me, "CONFORM") != NULL);
    EQS(me.szModule, "CONFORM");
    CHECK(me.hModule == GetModuleHandle("CONFORM") && me.wcUsage == 1);
    CHECK(_fstrstr(me.szExePath, "CONFORM.EXE") != NULL);
    for (n = found = 0, ok = ModuleFirst(&me); ok && n < 200; ok = ModuleNext(&me), n++)
        found += _fstrcmp(me.szModule, "USER") == 0 || _fstrcmp(me.szModule, "KERNEL") == 0;
    EQ(found, 2);
    te.dwSize = sizeof te;
    CHECK(TaskFindHandle(&te, GetCurrentTask()));
    EQS(te.szModule, "CONFORM");
    CHECK(te.hInst == ghInst && te.hTask == GetCurrentTask());
    for (n = found = 0, ok = TaskFirst(&te); ok && n < 100; ok = TaskNext(&te), n++) found += te.hTask == GetCurrentTask();
    EQ(found, 1);
    CHECK(n >= 1 && n <= (int)GetNumTasks());
    ce.dwSize = sizeof ce;
    for (n = found = 0, ok = ClassFirst(&ce); ok && n < 500; ok = ClassNext(&ce), n++) found += lstrcmpi(ce.szClassName, "ConformLog") == 0;
    EQ(found, 1);
    le.dwSize = sizeof le;
    for (n = 0, ok = LocalFirst(&le, (HGLOBAL)HIWORD((LPVOID)gDir)); ok && n < 3000; ok = LocalNext(&le)) n++;
    CHECK(n > 1);
    si.dwSize = sizeof si;
    CHECK(SystemHeapInfo(&si));
    CHECK(si.wUserFreePercent > 0 && si.wUserFreePercent <= 100 && si.hUserSegment != NULL);
    mm.dwSize = sizeof mm;
    CHECK(MemManInfo(&mm));
    CHECK(mm.wPageSize == 4096 && mm.dwTotalLinearSpace > 0);
    ti.dwSize = sizeof ti;
    CHECK(TimerCount(&ti));
    CHECK(GetTickCount() - ti.dwmsSinceStart < 1000);
    st.dwSize = sizeof st;
    CHECK(StackTraceFirst(&st, GetCurrentTask()));
}

/* ---- SHELL, VER, LZEXPAND ------------------------------------------------------------------------------------- */
void TestShell(void)
{
    HKEY k, sub;
    LONG cb;
    DWORD size, dummy;
    HGLOBAL h;
    VS_FIXEDFILEINFO FAR *vi;
    LPSTR s;
    UINT n;
    HFILE f, g;
    OFSTRUCT of;
    LPVOID data;
    static BYTE lz[] = {'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33, 'A', 'T', 13, 0, 0, 0,       /* "abcabcabcabcX" */
                        0x17, 'a', 'b', 'c', 0xF0, 0xF6, 'X'};
    char name[160];

    EQ(RegCreateKey(HKEY_CLASSES_ROOT, "conform\\shell\\open", &k), ERROR_SUCCESS);
    EQ(RegSetValue(k, "command", REG_SZ, "conform.exe %1", 14L), ERROR_SUCCESS);
    RegCloseKey(k);
    cb = sizeof b;
    EQ(RegQueryValue(HKEY_CLASSES_ROOT, "conform\\shell\\open\\command", b, &cb), ERROR_SUCCESS);
    EQS(b, "conform.exe %1");
    EQ(cb, 15);                                              /* the zero at the end counts */
    EQ(RegOpenKey(HKEY_CLASSES_ROOT, "conform", &k), ERROR_SUCCESS);
    EQ(RegEnumKey(k, 0, b, 100L), ERROR_SUCCESS);
    EQS(b, "shell");
    CHECK(RegEnumKey(k, 1, b, 100L) != ERROR_SUCCESS);
    CHECK(RegOpenKey(k, "none", &sub) != ERROR_SUCCESS);
    RegCloseKey(k);
    EQ(RegDeleteKey(HKEY_CLASSES_ROOT, "conform"), ERROR_SUCCESS);
    CHECK(RegOpenKey(HKEY_CLASSES_ROOT, "conform", &k) != ERROR_SUCCESS);

    wsprintf(name, "%sCONFORM.EXE", (LPSTR)gDir);
    EQW(ExtractIcon(ghInst, name, (UINT)-1), 1);             /* the number of icons */
    CHECK((UINT)ExtractIcon(ghInst, name, 0) > 1);
    CHECK(ExtractIcon(ghInst, name, 5) == NULL);
    EQW(ShellExecute(NULL, NULL, "NOSUCH.EXE", "", "", SW_SHOW), 2);

    size = GetFileVersionInfoSize(name, &dummy);
    CHECK(size > 100);
    h = GlobalAlloc(GMEM_MOVEABLE, size);
    data = GlobalLock(h);
    CHECK(GetFileVersionInfo(name, dummy, size, data));
    CHECK(VerQueryValue(data, "\\", (VOID FAR * FAR *)&vi, &n));
    EQ(vi->dwSignature, 0xFEEF04BDL);
    EQ(vi->dwFileVersionMS, MAKELONG(2, 1));
    CHECK(VerQueryValue(data, "\\StringFileInfo\\040904E4\\ProductName", (VOID FAR * FAR *)&s, &n));
    EQS(s, "Conformance checks");
    CHECK(!VerQueryValue(data, "\\StringFileInfo\\040904E4\\Nothing", (VOID FAR * FAR *)&s, &n));
    GlobalUnlock(h);
    GlobalFree(h);
    CHECK(VerLanguageName(0x409, b, sizeof b) > 5);

    wsprintf(name, "%sPACKED.TX_", (LPSTR)gDir);
    f = _lcreat(name, 0);
    _lwrite(f, (LPCSTR)lz, sizeof lz);
    _lclose(f);
    EQ(GetExpandedName(name, b), 1);
    CHECK(_fstrstr(b, "PACKED.TXT") != NULL);
    f = LZOpenFile(name, &of, OF_READ);
    CHECK((int)f >= 0);
    wsprintf(name, "%sPLAIN.TXT", (LPSTR)gDir);
    g = _lcreat(name, 0);
    EQ(LZCopy(f, g), 13L);
    LZClose(f);
    _llseek(g, 0, 0);
    n = _lread(g, b, 100);
    _lclose(g);
    b[n] = 0;
    EQS(b, "abcabcabcabcX");
}

/* ---- MMSYSTEM --------------------------------------------------------------------------------------------------------- */
void TestSound(void)
{
    HMMIO m;
    MMCKINFO riff, ck;
    char name[160];
    DWORD t;
    MMTIME mt;

    CHECK(mmsystemGetVersion() >= 0x0100);
    t = timeGetTime();
    CHECK(timeGetTime() - t < 1000);
    mt.wType = TIME_MS;
    EQ(timeGetSystemTime(&mt, sizeof mt), 0);
    CHECK(mt.u.ms - t < 2000);

    wsprintf(name, "%sTEST.RIF", (LPSTR)gDir);
    m = mmioOpen(name, NULL, MMIO_CREATE | MMIO_READWRITE | MMIO_ALLOCBUF);
    CHECK(m != NULL);
    riff.fccType = mmioFOURCC('T', 'E', 'S', 'T');
    riff.cksize = 0;
    EQ(mmioCreateChunk(m, &riff, MMIO_CREATERIFF), 0);
    ck.ckid = mmioFOURCC('a', 'b', 'c', ' ');
    ck.cksize = 0;
    EQ(mmioCreateChunk(m, &ck, 0), 0);
    EQ(mmioWrite(m, "odd", 3L), 3L);
    EQ(mmioAscend(m, &ck, 0), 0);
    ck.ckid = mmioFOURCC('d', 'a', 't', 'a');
    mmioCreateChunk(m, &ck, 0);
    mmioWrite(m, "1234", 4L);
    mmioAscend(m, &ck, 0);
    EQ(mmioAscend(m, &riff, 0), 0);
    EQ(mmioClose(m, 0), 0);
    m = mmioOpen(name, NULL, MMIO_READ);
    riff.fccType = mmioFOURCC('T', 'E', 'S', 'T');
    EQ(mmioDescend(m, &riff, NULL, MMIO_FINDRIFF), 0);
    EQ(riff.cksize, 4 + 8 + 4 + 8 + 4);                      /* the odd chunk was padded */
    ck.ckid = mmioFOURCC('d', 'a', 't', 'a');
    EQ(mmioDescend(m, &ck, &riff, MMIO_FINDCHUNK), 0);
    EQ(ck.cksize, 4L);
    EQ(mmioRead(m, b, 100L), 4L);
    mmioSeek(m, 0L, SEEK_SET);
    mmioDescend(m, &riff, NULL, MMIO_FINDRIFF);
    ck.ckid = mmioFOURCC('n', 'o', 'n', 'e');
    EQ(mmioDescend(m, &ck, &riff, MMIO_FINDCHUNK), MMIOERR_CHUNKNOTFOUND);
    mmioClose(m, 0);

    CHECK(!sndPlaySound("NOSUCH.WAV", SND_SYNC | SND_NODEFAULT));
    CHECK(mciGetErrorString(mciSendString("play nothing", b, sizeof b, NULL), b, sizeof b));
    CHECK(b[0] != 0);
    EQ(mciSendString("sysinfo all quantity", b, sizeof b, NULL), 0L);
    CHECK(b[0] >= '0' && b[0] <= '9');
}

/* ---- printing ------------------------------------------------------------------------------------------------------------- */
static HDC PrinterDC(void)
{
    static char dev[120];
    LPSTR driver, port;
    GetProfileString("windows", "device", "", dev, sizeof dev);
    driver = _fstrchr(dev, ',');
    if (!driver) return NULL;
    *driver++ = 0;
    port = _fstrchr(driver, ',');
    if (!port) return NULL;
    *port++ = 0;
    return CreateDC(driver, dev, port, NULL);
}

BOOL CALLBACK _export AbortProc(HDC h, int code) { return TRUE; }

void TestPrint(void)
{
    HDC dc = PrinterDC();
    DOCINFO di;
    int esc, dpi;
    TEXTMETRIC tm;
    HFONT f, old;
    POINT pt;
    RECT r;

    CHECK(dc != NULL);
    if (!dc) return;
    EQ(GetDeviceCaps(dc, TECHNOLOGY), DT_RASPRINTER);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    CHECK(dpi >= 150 && dpi <= 1200);
    CHECK(GetDeviceCaps(dc, HORZRES) > 6 * dpi && GetDeviceCaps(dc, VERTRES) > 9 * dpi);
    esc = NEWFRAME;
    CHECK(Escape(dc, QUERYESCSUPPORT, sizeof esc, (LPCSTR)&esc, NULL) > 0);
    esc = STARTDOC;
    CHECK(Escape(dc, QUERYESCSUPPORT, sizeof esc, (LPCSTR)&esc, NULL) > 0);
    CHECK(Escape(dc, GETPHYSPAGESIZE, 0, NULL, &pt) > 0);
    CHECK(pt.x >= GetDeviceCaps(dc, HORZRES) && pt.y >= GetDeviceCaps(dc, VERTRES));
    CHECK(SetAbortProc(dc, PROC(ABORTPROC, AbortProc)) > 0);
    di.cbSize = sizeof di;
    di.lpszDocName = "Conformance";
    di.lpszOutput = NULL;
    CHECK(StartDoc(dc, &di) > 0);
    CHECK(StartPage(dc) > 0);
    f = CreateFont(-MulDiv(12, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, 0, 0, 0,
                   VARIABLE_PITCH | FF_ROMAN, "Times New Roman");
    old = SelectObject(dc, f);
    GetTextMetrics(dc, &tm);
    NEAR_(tm.tmHeight - tm.tmInternalLeading, dpi / 6, 2);   /* 12 points */
    CHECK(TextOut(dc, dpi, dpi, "Conformance", 11));
    CHECK(Rectangle(dc, dpi, 2 * dpi, 2 * dpi, 3 * dpi));
    CHECK(EndPage(dc) > 0);
    CHECK(StartPage(dc) > 0);
    CHECK(SelectObject(dc, old) != NULL);
    GetClipBox(dc, &r);
    CHECK(r.right >= GetDeviceCaps(dc, HORZRES) - 1);
    CHECK(EndPage(dc) > 0);
    CHECK(EndDoc(dc) > 0);
    CHECK(DeleteDC(dc));
    DeleteObject(f);
}
