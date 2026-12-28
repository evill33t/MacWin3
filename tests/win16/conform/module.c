/* Resources, modules, tasks. */
#define OEMRESOURCE
#include "conform.h"
#include <string.h>

MODULE("module.c")

static char b[300];

void TestResources(void)
{
    HRSRC r;
    HGLOBAL h;
    BYTE FAR *p;
    HFILE f;

    EQ(LoadString(ghInst, 1, b, sizeof b), 9);
    EQS(b, "First one");
    EQ(LoadString(ghInst, 17, b, sizeof b), 9);              /* the second block of sixteen */
    EQS(b, "Seventeen");
    EQ(LoadString(ghInst, 1, b, 6), 5);
    EQS(b, "First");
    EQ(LoadString(ghInst, 2, b, sizeof b), 0);
    EQ(LoadString(ghInst, 999, b, sizeof b), 0);
    EQ(LoadString(ghInst, 18, b, sizeof b), 7);
    EQS(b, "Tab\ther");

    r = FindResource(ghInst, "BYTES", RT_RCDATA);
    CHECK(r != NULL);
    CHECK(FindResource(ghInst, "bytes", RT_RCDATA) == r);
    CHECK(SizeofResource(ghInst, r) >= 8);
    h = LoadResource(ghInst, r);
    CHECK(h != NULL);
    p = LockResource(h);
    CHECK(p != NULL);
    EQW(*(WORD FAR *)p, 0x1234);
    EQS(p + 2, "text");
    CHECK(LoadResource(ghInst, r) == h);                     /* loaded once, counted */
    FreeResource(h);
    UnlockResource(h);
    CHECK(!FreeResource(h));

    CHECK(FindResource(ghInst, MAKEINTRESOURCE(100), RT_RCDATA) != NULL);
    CHECK(FindResource(ghInst, "#100", RT_RCDATA) == FindResource(ghInst, MAKEINTRESOURCE(100), RT_RCDATA));
    CHECK(FindResource(ghInst, MAKEINTRESOURCE(101), RT_RCDATA) == NULL);
    CHECK(FindResource(ghInst, "BYTES", RT_MENU) == NULL);
    CHECK(FindResource(ghInst, "THING", "CUSTOM") != NULL);
    CHECK(FindResource(ghInst, "BYTES", "#10") != NULL);

    r = FindResource(ghInst, "BYTES", RT_RCDATA);
    f = AccessResource(ghInst, r);
    CHECK(f != HFILE_ERROR);
    EQ(_lread(f, b, 7), 7);
    EQW(*(WORD *)b, 0x1234);
    EQS(b + 2, "text");
    _lclose(f);

    CHECK(LoadIcon(NULL, IDI_APPLICATION) != NULL);
    CHECK(LoadIcon(ghInst, "NOICON") == NULL);
    CHECK(LoadCursor(NULL, IDC_WAIT) != NULL);
    CHECK(LoadCursor(NULL, IDC_WAIT) != LoadCursor(NULL, IDC_ARROW));
    CHECK(LoadBitmap(NULL, MAKEINTRESOURCE(OBM_CHECK)) != NULL);
    CHECK(LoadBitmap(ghInst, "NOBITMAP") == NULL);
}

static int nCatch;
static CATCHBUF cb;
static void Thrower(int depth)
{
    char filler[50];
    filler[depth] = 0;
    if (depth) Thrower(depth - 1);
    Throw(cb, 42);
}

FARPROC lpfnEnum;

void TestModules(void)
{
    HINSTANCE hLib;
    HMODULE hMod;
    int n;
    UINT mode;
    DWORD v;
    FARPROC f;
    LPSTR env;

    hMod = GetModuleHandle("KERNEL");
    CHECK(hMod != NULL);
    CHECK(GetModuleHandle("kernel") == hMod);
    CHECK(GetModuleHandle("NOSUCH") == NULL);
    CHECK(GetModuleHandle("CONFORM") != NULL);
    CHECK((HINSTANCE)GetModuleHandle("CONFORM") != ghInst);  /* the module is not the instance */
    CHECK(GetModuleUsage(GetModuleHandle("CONFORM")) == 1);
    CHECK(GetModuleUsage(ghInst) == 1);
    n = GetModuleFileName(ghInst, b, sizeof b);
    EQ(n, lstrlen(b));
    CHECK(n > 12 && lstrcmpi(b + n - 12, "\\CONFORM.EXE") == 0);
    CHECK(GetModuleFileName(hMod, b, sizeof b) > 0);

    f = GetProcAddress(hMod, "GlobalAlloc");
    CHECK(f != NULL);
    CHECK(GetProcAddress(hMod, "GLOBALALLOC") == f);
    CHECK(GetProcAddress(hMod, MAKEINTRESOURCE(15)) == f);
    CHECK(GetProcAddress(hMod, "#15") == f);
    CHECK(GetProcAddress(hMod, "NoSuchFunction") == NULL);
    CHECK((FARPROC)GlobalAlloc == f);
    CHECK(((HGLOBAL (WINAPI *)(UINT, DWORD))f)(GMEM_FIXED, 16L) != NULL);

    mode = SetErrorMode(SEM_NOOPENFILEERRORBOX | SEM_FAILCRITICALERRORS);
    EQW(SetErrorMode(SEM_NOOPENFILEERRORBOX | SEM_FAILCRITICALERRORS), SEM_NOOPENFILEERRORBOX | SEM_FAILCRITICALERRORS);
    EQW(LoadLibrary("NOSUCH.DLL"), 2);
    EQW(WinExec("NOSUCH.EXE", SW_SHOW), 2);
    SetErrorMode(mode);
    hLib = LoadLibrary("SHELL.DLL");
    CHECK(hLib >= HINSTANCE_ERROR);
    n = GetModuleUsage(hLib);
    LoadLibrary("SHELL");
    EQ(GetModuleUsage(hLib), n + 1);
    FreeLibrary(hLib);
    EQ(GetModuleUsage(hLib), n);
    CHECK(GetProcAddress(hLib, "DragAcceptFiles") != NULL);
    FreeLibrary(hLib);

    v = GetVersion();
    EQ(LOBYTE(LOWORD(v)), 3);
    EQ(HIBYTE(LOWORD(v)), 10);
    CHECK(HIBYTE(HIWORD(v)) >= 5);                           /* DOS major version in the high byte */
    CHECK(GetNumTasks() >= 1);
    CHECK(GetCurrentTask() != NULL);
    CHECK(IsTask(GetCurrentTask()));
    CHECK(!IsTask((HTASK)3));
    CHECK(GetWindowTask(ghMain) == GetCurrentTask());

    n = GetWindowsDirectory(b, sizeof b);
    EQ(n, lstrlen(b));
    CHECK(n > 3 && b[1] == ':' && b[n - 1] != '\\');
    n = GetSystemDirectory(b, sizeof b);
    CHECK(n > 3 && lstrcmpi(b + n - 7, "\\SYSTEM") == 0);

    env = GetDOSEnvironment();
    CHECK(env != NULL);
    n = 0;
    while (*env) {                                           /* windir= is there for every program */
        if (_fmemcmp(env, "windir=", 7) == 0) n = 1;
        env += lstrlen(env) + 1;
    }
    EQ(n, 1);

    nCatch = Catch(cb);
    if (nCatch == 0) { Thrower(3); CHECK(FALSE); }
    EQ(nCatch, 42);

    f = MakeProcInstance((FARPROC)TestModules, ghInst);
    CHECK(f != NULL);
    FreeProcInstance(f);
    CHECK(GetCodeHandle((FARPROC)TestModules) != NULL);
    EQW(LockSegment((UINT)-1), HIWORD((LPVOID)gDir));
    UnlockSegment((UINT)-1);
    v = GetTickCount();
    CHECK(GetTickCount() - v < 1000);
    CHECK(GetCurrentTime() - v < 1000);
    CHECK(GetSystemMetrics(SM_MOUSEPRESENT));
    CHECK(!GetSystemMetrics(SM_DEBUG));
}
