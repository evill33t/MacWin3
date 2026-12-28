/* conform - checks documented Windows 3.1 behaviour from inside a Win16 program.
 *
 * Every check writes one line to CONFORM.TXT in the current directory:
 *     PASS group file:line expression
 *     FAIL group file:line expression (got ..., expected ...)
 * and the last line is "N checks, M failed". The exit code is 0 when nothing failed.
 *
 * Checks state what the SDK documents, or what programs of the time rely on. Where Windows 3.1 is not known
 * for certain, a comment says so and nothing is asserted.
 */
#define STRICT
#include <windows.h>
#include <windowsx.h>

/* The expression texts live in the code segment of their module: DGROUP would be too small for them. */
#define INCODE _based(_segname("_CODE"))

#define CHECK(c) \
    do { static char INCODE t_[] = #c; Check((c) != 0, (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
/* Compares numbers as LONG. Mind the sign: EQ(int, WORD) with the top bit set differs. */
#define EQ(a, b) \
    do { static char INCODE t_[] = #a " == " #b; CheckEq((LONG)(a), (LONG)(b), (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
/* The same after cutting both sides to 16 bits. */
#define EQW(a, b) \
    do { static char INCODE t_[] = #a " == " #b; CheckEq((LONG)(WORD)(a), (LONG)(WORD)(b), (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
#define EQS(a, b) \
    do { static char INCODE t_[] = #a; CheckStr((LPCSTR)(a), (LPCSTR)(b), (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
/* A rectangle as four numbers. */
#define EQR(r, l, t, ri, b) \
    do { static char INCODE t_[] = #r; CheckRect(&(r), l, t, ri, b, (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
/* |a - b| <= d */
#define NEAR_(a, b, d) \
    do { static char INCODE t_[] = #a " ~ " #b; CheckNear((LONG)(a), (LONG)(b), (LONG)(d), (LPSTR)t_, (LPSTR)f_, __LINE__); } while (0)
/* Each module names itself once. */
#define MODULE(name) static char INCODE f_[] = name;

/* Callbacks of a program need a procedure instance, or they would run with the wrong data segment. Window
 * procedures of its own classes do not: there USER passes the data segment. */
#define PROC(type, f) ((type)MakeProcInstance((FARPROC)(f), ghInst))

void Check(BOOL ok, LPSTR what, LPSTR file, int line);
void CheckEq(LONG got, LONG want, LPSTR what, LPSTR file, int line);
void CheckNear(LONG got, LONG want, LONG d, LPSTR what, LPSTR file, int line);
void CheckStr(LPCSTR got, LPCSTR want, LPSTR what, LPSTR file, int line);
void CheckRect(const RECT FAR *got, int l, int t, int r, int b, LPSTR what, LPSTR file, int line);
void Note(LPSTR text);                  /* a line without a verdict */

extern HINSTANCE ghInst;
extern HWND ghMain;                     /* a visible overlapped window, client area at least 400 x 300 */
extern char gDir[];                     /* current directory with a backslash at the end */

/* Message log. Windows of the class "ConformLog" write the names of the messages they get. */
void LogClear(void);
LPSTR LogText(void);                        /* "NCCREATE NCCALCSIZE CREATE" */
void LogAdd(LPCSTR name);
BOOL LogHas(LPSTR name);
int LogCount(LPSTR name);
BOOL LogOrder(LPSTR names);             /* names occur in this order, others may be between them */
BOOL LogIs(LPSTR names);                /* exactly these; when not, the log is written to the results */
LPSTR MsgName(UINT msg);
extern BOOL gLogTags;                   /* child windows write "id:NAME" */
extern UINT gSwallow;                   /* the log window answers this message with gSwallowResult by itself */
extern LRESULT gSwallowResult;
extern CREATESTRUCT gCreate;            /* from the last WM_CREATE */
extern WINDOWPOS gPosIn, gPosOut;       /* from the last WM_WINDOWPOSCHANGING and WM_WINDOWPOSCHANGED */
extern POINT gMinTrack, gMaxTrack;      /* put into WM_GETMINMAXINFO unless x is 0 */
extern int gForceX;                     /* put into WM_WINDOWPOSCHANGING unless 0 */
extern PAINTSTRUCT gPaint;              /* from the last WM_PAINT */
extern WPARAM gLastWp[];                /* by message number below WM_USER */
extern LPARAM gLastLp[];
LRESULT CALLBACK _export LogProc(HWND, UINT, WPARAM, LPARAM);
HWND MakeLog(DWORD style, int x, int y, int cx, int cy, HWND parent, int id);
void Pump(void);                        /* dispatches everything that waits */

void TestStrings(void);
void TestWsprintf(void);
void TestAtoms(void);
void TestProfile(void);
void TestGlobal(void);
void TestLocal(void);
void TestResources(void);
void TestModules(void);
void TestFiles(void);
void TestDos(void);
void TestFloat(void);
void TestCreate(void);
void TestTree(void);
void TestWindowPos(void);
void TestShow(void);
void TestFocus(void);
void TestPaint(void);
void TestGetDC(void);
void TestQueue(void);
void TestTimers(void);
void TestHooks(void);
void TestMenus(void);
void TestDialogs(void);
void TestClipboard(void);
void TestMisc(void);
void TestButton(void);
void TestListBox(void);
void TestComboBox(void);
void TestEdit(void);
void TestOwnerDraw(void);
void TestMdi(void);
void TestDcState(void);
void TestMapping(void);
void TestRops(void);
void TestShapes(void);
void TestRegions(void);
void TestObjects(void);
void TestBitmaps(void);
void TestDibs(void);
void TestPalette(void);
void TestText(void);
void TestMetafile(void);
void TestDll(void);
void TestTasks(void);
void TestToolhelp(void);
void TestShell(void);
void TestSound(void);
void TestPrint(void);
void TestSubclass(void);
void TestLogical(void);
void TestLibrary(void);
void TestEx(void);
void TestWindows2(void);
void TestDialogKeys(void);
void TestSystem2(void);
int InputMode(int show);
int SecondInstance(HINSTANCE hPrev, int show);
