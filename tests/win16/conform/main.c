/* The frame of the program: results file, message log, order of the tests. */
#include "conform.h"
#include <string.h>

MODULE("main.c")

HINSTANCE ghInst;
HWND ghMain;
char gDir[144];

static HFILE hOut = HFILE_ERROR;
static int cChecks, cFailed;
static char szGroup[20];

/* ---- results --------------------------------------------------------------------------------- */
static void Line(LPSTR s)
{
    _lwrite(hOut, s, lstrlen(s));
    _lwrite(hOut, "\r\n", 2);
}

static void Verdict(BOOL ok, LPSTR what, LPSTR file, int line, LPSTR extra)
{
    static char buf[1024];
    cChecks++;
    if (!ok) cFailed++;
    wsprintf(buf, "%s %s %s:%d %.200s%.500s", (LPSTR)(ok ? "PASS" : "FAIL"), (LPSTR)szGroup, file, line, what, extra);
    Line(buf);
}

void Note(LPSTR text) { Line(text); }

void Check(BOOL ok, LPSTR what, LPSTR file, int line) { Verdict(ok, what, file, line, ""); }

void CheckEq(LONG got, LONG want, LPSTR what, LPSTR file, int line)
{
    char b[100];
    b[0] = 0;
    if (got != want) wsprintf(b, "  (got %ld = %lX, expected %ld = %lX)", got, got, want, want);
    Verdict(got == want, what, file, line, b);
}

void CheckNear(LONG got, LONG want, LONG d, LPSTR what, LPSTR file, int line)
{
    char b[100];
    LONG diff = got > want ? got - want : want - got;
    b[0] = 0;
    if (diff > d) wsprintf(b, "  (got %ld, expected %ld +- %ld)", got, want, d);
    Verdict(diff <= d, what, file, line, b);
}

void CheckStr(LPCSTR got, LPCSTR want, LPSTR what, LPSTR file, int line)
{
    static char b[500];
    BOOL ok = got && want && _fstrcmp(got, want) == 0;      /* lstrcmp is one of the things under test */
    b[0] = 0;
    if (!ok) wsprintf(b, "  (got \"%.220s\", expected \"%.220s\")", got ? got : (LPCSTR)"<null>", want);
    Verdict(ok, what, file, line, b);
}

void CheckRect(const RECT FAR *r, int l, int t, int ri, int b, LPSTR what, LPSTR file, int line)
{
    char s[120];
    BOOL ok = r->left == l && r->top == t && r->right == ri && r->bottom == b;
    s[0] = 0;
    if (!ok) wsprintf(s, "  (got %d,%d,%d,%d, expected %d,%d,%d,%d)", r->left, r->top, r->right, r->bottom, l, t, ri, b);
    Verdict(ok, what, file, line, s);
}

/* ---- message log ------------------------------------------------------------------------------- */
static struct { UINT msg; char *name; } aNames[] = {
    {WM_CREATE, "CREATE"}, {WM_DESTROY, "DESTROY"}, {WM_MOVE, "MOVE"}, {WM_SIZE, "SIZE"}, {WM_ACTIVATE, "ACTIVATE"},
    {WM_SETFOCUS, "SETFOCUS"}, {WM_KILLFOCUS, "KILLFOCUS"}, {WM_ENABLE, "ENABLE"}, {WM_SETREDRAW, "SETREDRAW"},
    {WM_SETTEXT, "SETTEXT"}, {WM_GETTEXT, "GETTEXT"}, {WM_GETTEXTLENGTH, "GETTEXTLENGTH"}, {WM_PAINT, "PAINT"},
    {WM_CLOSE, "CLOSE"}, {WM_QUERYENDSESSION, "QUERYENDSESSION"}, {WM_QUIT, "QUIT"}, {WM_QUERYOPEN, "QUERYOPEN"},
    {WM_ERASEBKGND, "ERASEBKGND"}, {WM_SYSCOLORCHANGE, "SYSCOLORCHANGE"}, {WM_SHOWWINDOW, "SHOWWINDOW"},
    {WM_CTLCOLOR, "CTLCOLOR"}, {WM_ACTIVATEAPP, "ACTIVATEAPP"}, {WM_CANCELMODE, "CANCELMODE"},
    {WM_SETCURSOR, "SETCURSOR"}, {WM_MOUSEACTIVATE, "MOUSEACTIVATE"}, {WM_CHILDACTIVATE, "CHILDACTIVATE"},
    {WM_GETMINMAXINFO, "GETMINMAXINFO"}, {WM_NEXTDLGCTL, "NEXTDLGCTL"}, {WM_DRAWITEM, "DRAWITEM"},
    {WM_MEASUREITEM, "MEASUREITEM"}, {WM_DELETEITEM, "DELETEITEM"}, {WM_SETFONT, "SETFONT"}, {WM_GETFONT, "GETFONT"},
    {WM_COMPAREITEM, "COMPAREITEM"}, {WM_WINDOWPOSCHANGING, "WINDOWPOSCHANGING"},
    {WM_WINDOWPOSCHANGED, "WINDOWPOSCHANGED"}, {WM_NCCREATE, "NCCREATE"}, {WM_NCDESTROY, "NCDESTROY"},
    {WM_NCCALCSIZE, "NCCALCSIZE"}, {WM_NCHITTEST, "NCHITTEST"}, {WM_NCPAINT, "NCPAINT"},
    {WM_NCACTIVATE, "NCACTIVATE"}, {WM_GETDLGCODE, "GETDLGCODE"}, {WM_KEYDOWN, "KEYDOWN"}, {WM_KEYUP, "KEYUP"},
    {WM_CHAR, "CHAR"}, {WM_DEADCHAR, "DEADCHAR"}, {WM_SYSKEYDOWN, "SYSKEYDOWN"}, {WM_SYSKEYUP, "SYSKEYUP"},
    {WM_SYSCHAR, "SYSCHAR"}, {WM_INITDIALOG, "INITDIALOG"}, {WM_COMMAND, "COMMAND"}, {WM_SYSCOMMAND, "SYSCOMMAND"},
    {WM_TIMER, "TIMER"}, {WM_HSCROLL, "HSCROLL"}, {WM_VSCROLL, "VSCROLL"}, {WM_INITMENU, "INITMENU"},
    {WM_INITMENUPOPUP, "INITMENUPOPUP"}, {WM_MENUSELECT, "MENUSELECT"}, {WM_MENUCHAR, "MENUCHAR"},
    {WM_ENTERIDLE, "ENTERIDLE"}, {WM_MOUSEMOVE, "MOUSEMOVE"}, {WM_LBUTTONDOWN, "LBUTTONDOWN"},
    {WM_LBUTTONUP, "LBUTTONUP"}, {WM_LBUTTONDBLCLK, "LBUTTONDBLCLK"}, {WM_RBUTTONDOWN, "RBUTTONDOWN"},
    {WM_RBUTTONUP, "RBUTTONUP"}, {WM_PARENTNOTIFY, "PARENTNOTIFY"}, {WM_MDICREATE, "MDICREATE"},
    {WM_MDIDESTROY, "MDIDESTROY"}, {WM_MDIACTIVATE, "MDIACTIVATE"}, {WM_CUT, "CUT"}, {WM_COPY, "COPY"},
    {WM_PASTE, "PASTE"}, {WM_CLEAR, "CLEAR"}, {WM_UNDO, "UNDO"}, {WM_RENDERFORMAT, "RENDERFORMAT"},
    {WM_RENDERALLFORMATS, "RENDERALLFORMATS"}, {WM_DESTROYCLIPBOARD, "DESTROYCLIPBOARD"},
    {WM_DRAWCLIPBOARD, "DRAWCLIPBOARD"}, {WM_CHANGECBCHAIN, "CHANGECBCHAIN"}, {WM_QUERYNEWPALETTE, "QUERYNEWPALETTE"},
    {WM_PALETTECHANGED, "PALETTECHANGED"}, {WM_ICONERASEBKGND, "ICONERASEBKGND"},
};
#define LOGSIZE 3000
static char gLog[LOGSIZE];
BOOL gLogTags;
UINT gSwallow;
LRESULT gSwallowResult;
CREATESTRUCT gCreate;
WINDOWPOS gPosIn, gPosOut;
PAINTSTRUCT gPaint;
POINT gMinTrack, gMaxTrack;
int gForceX;
WPARAM gLastWp[WM_USER];
LPARAM gLastLp[WM_USER];

LPSTR MsgName(UINT msg)
{
    static char other[12];
    int i;
    for (i = 0; i < sizeof aNames / sizeof aNames[0]; i++) if (aNames[i].msg == msg) return aNames[i].name;
    wsprintf(other, "%04X", msg);
    return other;
}

void LogClear(void) { gLog[0] = 0; }
LPSTR LogText(void) { return gLog; }
void LogAdd(LPCSTR name)
{
    int n = lstrlen(gLog);
    if (n + lstrlen(name) + 2 > LOGSIZE) return;
    if (n) gLog[n++] = ' ';
    lstrcpy(gLog + n, name);
}

/* The next word of a list; returns what follows it. */
static LPSTR Word(LPSTR s, LPSTR word)
{
    int n = 0;
    while (*s == ' ') s++;
    while (*s && *s != ' ' && n < 39) word[n++] = *s++;
    word[n] = 0;
    return s;
}

static LPSTR Find(LPSTR log, LPSTR name)
{
    char w[40];
    while (*log) {
        log = Word(log, w);
        if (_fstrcmp(w, name) == 0) return log;
        while (*log == ' ') log++;
    }
    return NULL;
}

BOOL LogHas(LPSTR name) { return Find(gLog, name) != NULL; }

int LogCount(LPSTR name)
{
    int n = 0;
    LPSTR p = gLog;
    while ((p = Find(p, name)) != NULL) n++;
    return n;
}

static void ShowLog(void)
{
    static char head[] = "  log: ";
    _lwrite(hOut, head, sizeof head - 1);
    Line(gLog);
}

BOOL LogOrder(LPSTR names)
{
    char w[40];
    LPSTR p = gLog;
    while (names = Word(names, w), w[0]) {
        p = Find(p, w);
        if (!p) { ShowLog(); return FALSE; }
    }
    return TRUE;
}

BOOL LogIs(LPSTR names)
{
    if (_fstrcmp(gLog, names) == 0) return TRUE;
    ShowLog();
    return FALSE;
}

LRESULT CALLBACK _export LogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg < WM_USER) { gLastWp[msg] = wp; gLastLp[msg] = lp; }
    if (gLogTags && (GetWindowLong(hwnd, GWL_STYLE) & WS_CHILD)) {
        char s[40];
        wsprintf(s, "%d:%s", GetWindowWord(hwnd, GWW_ID), MsgName(msg));
        LogAdd(s);
    } else {
        LogAdd(MsgName(msg));
    }
    if (msg == WM_CREATE) gCreate = *(CREATESTRUCT FAR *)lp;
    if (msg == WM_WINDOWPOSCHANGING) gPosIn = *(WINDOWPOS FAR *)lp;
    if (msg == WM_WINDOWPOSCHANGED) gPosOut = *(WINDOWPOS FAR *)lp;
    if (gSwallow && msg == gSwallow) return gSwallowResult;
    if (msg == WM_GETMINMAXINFO && gMinTrack.x) {
        ((MINMAXINFO FAR *)lp)->ptMinTrackSize = gMinTrack;
        ((MINMAXINFO FAR *)lp)->ptMaxTrackSize = gMaxTrack;
        return 0L;
    }
    if (msg == WM_WINDOWPOSCHANGING && gForceX) ((WINDOWPOS FAR *)lp)->x = gForceX;
    if (msg == WM_PAINT) {
        BeginPaint(hwnd, &gPaint);
        EndPaint(hwnd, &gPaint);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

HWND MakeLog(DWORD style, int x, int y, int cx, int cy, HWND parent, int id)
{
    return CreateWindow("ConformLog", "Log window", style, x, y, cx, cy, parent, (HMENU)id, ghInst, NULL);
}

void Pump(void)
{
    MSG msg;
    int n = 0;
    while (n++ < 2000 && PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

LRESULT CALLBACK _export MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProc(hwnd, msg, wp, lp);
}

/* ---- the program ------------------------------------------------------------------------------- */
static struct { char *name; void (*fn)(void); } aTests[] = {
    {"strings", TestStrings}, {"wsprintf", TestWsprintf}, {"atoms", TestAtoms}, {"profile", TestProfile},
    {"global", TestGlobal}, {"local", TestLocal}, {"resources", TestResources}, {"modules", TestModules},
    {"files", TestFiles}, {"dos", TestDos}, {"float", TestFloat},
    {"create", TestCreate}, {"tree", TestTree}, {"windowpos", TestWindowPos}, {"show", TestShow},
    {"focus", TestFocus}, {"paint", TestPaint}, {"getdc", TestGetDC}, {"queue", TestQueue}, {"timers", TestTimers},
    {"hooks", TestHooks}, {"menus", TestMenus}, {"dialogs", TestDialogs}, {"clipboard", TestClipboard}, {"misc", TestMisc},
    {"button", TestButton}, {"listbox", TestListBox}, {"combobox", TestComboBox}, {"edit", TestEdit},
    {"ownerdraw", TestOwnerDraw}, {"mdi", TestMdi}, {"dcstate", TestDcState}, {"mapping", TestMapping},
    {"rops", TestRops}, {"shapes", TestShapes}, {"regions", TestRegions}, {"objects", TestObjects},
    {"bitmaps", TestBitmaps}, {"dibs", TestDibs}, {"palette", TestPalette}, {"text", TestText}, {"metafile", TestMetafile},
    {"dll", TestDll}, {"tasks", TestTasks}, {"toolhelp", TestToolhelp}, {"shell", TestShell}, {"sound", TestSound},
    {"print", TestPrint}, {"subclass", TestSubclass}, {"logical", TestLogical}, {"library", TestLibrary},
    {"ex", TestEx}, {"windows2", TestWindows2}, {"dialogkeys", TestDialogKeys}, {"system2", TestSystem2},
};

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    WNDCLASS wc;
    OFSTRUCT of;
    char b[160];
    int i;

    ghInst = hInst;
    if (_fstrcmp(cmd, "second") == 0) return SecondInstance(hPrev, show);
    if (_fstrcmp(cmd, "input") == 0) return InputMode(show);
    if (hPrev) return 3;
    _fmemset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "ConformMain";
    if (!RegisterClass(&wc)) return 4;
    wc.lpfnWndProc = LogProc;
    wc.lpszClassName = "ConformLog";
    if (!RegisterClass(&wc)) return 4;

    hOut = OpenFile("CONFORM.TXT", &of, OF_CREATE | OF_READWRITE);
    if (hOut == HFILE_ERROR) return 5;
    lstrcpy(gDir, of.szPathName);
    for (i = lstrlen(gDir); i > 0 && gDir[i - 1] != '\\'; i--) ;
    gDir[i] = 0;

    ghMain = CreateWindow("ConformMain", "Conformance", WS_OVERLAPPEDWINDOW, 60, 60, 480, 400, NULL, NULL, hInst, NULL);
    ShowWindow(ghMain, show);
    UpdateWindow(ghMain);
    Pump();
    for (i = 0; i < sizeof aTests / sizeof aTests[0]; i++) {
        if (*cmd && !_fstrstr(cmd, aTests[i].name)) continue;
        lstrcpy(szGroup, aTests[i].name);
        SetWindowText(ghMain, szGroup);
        LogClear();
        aTests[i].fn();
        Pump();
        /* A crash loses nothing that was written before it. */
        _lclose(hOut);
        hOut = _lopen(of.szPathName, READ_WRITE);
        _llseek(hOut, 0, 2);
    }
    wsprintf(b, "%d checks, %d failed", cChecks, cFailed);
    Line(b);
    _lclose(hOut);
    DestroyWindow(ghMain);
    return cFailed ? 1 : 0;
}
