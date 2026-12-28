/* "CONFORM input": a window that writes down what a person (or a script) does with it.
 *
 * INPUT.TXT gets one line per step: messages with their parameters in the order they arrive. F12 ends a line.
 * tests/scripts/conform_input.txt plays the person and knows what the lines have to look like.
 */
#include "conform.h"
#include <string.h>

static HFILE hOut;
static int cx;
static HWND hEdit;
static BOOL bLastMove, bQuiet;
static HMENU hPopup;

static void Put(LPSTR s)
{
    if (cx) _lwrite(hOut, " ", 1);
    _lwrite(hOut, s, lstrlen(s));
    cx = 1;
}

LRESULT CALLBACK _export InputProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    char s[100];
    BOOL move = FALSE;
    LRESULT r;

    s[0] = 0;
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_F12) { if (cx) _lwrite(hOut, "\r\n", 2); cx = 0; return 0L; }
        /* fall through */
    case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (wp == VK_F12) return 0L;
        /* repeat count, extended key, Alt, down before, going up */
        wsprintf(s, "%s(%02X,%d%s%s%s%s)", MsgName(msg), wp, LOWORD(lp), (LPSTR)(lp & 0x1000000L ? "e" : ""),
                 (LPSTR)(lp & 0x20000000L ? "a" : ""), (LPSTR)(lp & 0x40000000L ? "p" : ""), (LPSTR)(lp & 0x80000000L ? "u" : ""));
        break;
    case WM_CHAR: case WM_SYSCHAR:
        wsprintf(s, "%s(%02X)", MsgName(msg), wp);
        break;
    case WM_MOUSEMOVE:
        move = TRUE;
        if (bLastMove || (wp == 0 && GetCapture() != h)) break;
        wsprintf(s, "%s(%X)", MsgName(msg), wp);
        break;
    case WM_LBUTTONDOWN: SetCapture(h); goto button;
    case WM_LBUTTONUP: ReleaseCapture(); goto button;
    case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    button:
        wsprintf(s, "%s(%X,%d,%d)", MsgName(msg), wp, (int)LOWORD(lp), (int)HIWORD(lp));
        break;
    case WM_SETCURSOR:
        if (HIWORD(lp) == WM_MOUSEMOVE) break;
        wsprintf(s, "%s(%d,%s,%s)", MsgName(msg), (int)LOWORD(lp), (LPSTR)((HWND)wp == h ? "me" : "child"), MsgName(HIWORD(lp)));
        break;
    case WM_MOUSEACTIVATE:
        wsprintf(s, "%s(%d,%s)", MsgName(msg), (int)LOWORD(lp), MsgName(HIWORD(lp)));
        break;
    case WM_COMMAND:
        wsprintf(s, "%s(%d,%d%s)", MsgName(msg), wp, HIWORD(lp), (LPSTR)(LOWORD(lp) ? ",c" : ""));
        break;
    case WM_VSCROLL: case WM_HSCROLL:
        wsprintf(s, "%s(%d,%d)", MsgName(msg), wp, wp == SB_THUMBTRACK || wp == SB_THUMBPOSITION ? LOWORD(lp) : 0);
        if (wp == SB_LINEDOWN) SetScrollPos(h, SB_VERT, GetScrollPos(h, SB_VERT) + 1, TRUE);
        if (wp == SB_LINEUP) SetScrollPos(h, SB_VERT, GetScrollPos(h, SB_VERT) - 1, TRUE);
        if (wp == SB_PAGEDOWN) SetScrollPos(h, SB_VERT, GetScrollPos(h, SB_VERT) + 10, TRUE);
        if (wp == SB_THUMBPOSITION) SetScrollPos(h, SB_VERT, LOWORD(lp), TRUE);
        break;
    case WM_SYSCOMMAND: wsprintf(s, "%s(%04X)", MsgName(msg), wp & 0xFFF0); break;
    case WM_SIZE: wsprintf(s, "%s(%d)", MsgName(msg), wp); break;
    case WM_ACTIVATE: wsprintf(s, "%s(%d)", MsgName(msg), wp); break;
    case WM_INITMENUPOPUP: wsprintf(s, "%s(%d,%d)", MsgName(msg), LOWORD(lp), HIWORD(lp)); break;
    case WM_MENUSELECT: wsprintf(s, "%s(%s,%X)", MsgName(msg), (LPSTR)(LOWORD(lp) == 0xFFFF ? "end" : LOWORD(lp) & MF_POPUP ? "popup" : "item"),
                                 LOWORD(lp) == 0xFFFF ? 0 : LOWORD(lp) & ~MF_POPUP); break;
    case WM_CLOSE: case WM_DESTROY: case WM_NCDESTROY: case WM_SETFOCUS: case WM_KILLFOCUS: case WM_INITMENU:
    case WM_QUERYENDSESSION: case WM_CANCELMODE: case WM_GETMINMAXINFO:
        lstrcpy(s, MsgName(msg));
        break;
    }
    if (s[0] && !bQuiet) { Put(s); bLastMove = move; }

    switch (msg) {
    case WM_RBUTTONUP: {
        POINT pt;
        pt.x = LOWORD(lp);
        pt.y = HIWORD(lp);
        ClientToScreen(h, &pt);
        wsprintf(s, "track=%d", TrackPopupMenu(hPopup, 0, pt.x, pt.y, 0, h, NULL));
        Put(s);
        break;
    }
    case WM_COMMAND:
        if (wp == 40) {                                      /* the menu item "Focus": to the edit control and back */
            SetFocus(GetFocus() == hEdit ? h : hEdit);
        }
        break;
    case WM_DESTROY: PostQuitMessage(0); break;
    }
    r = DefWindowProc(h, msg, wp, lp);
    return r;
}

int InputMode(int show)
{
    WNDCLASS wc;
    HWND h;
    MSG msg;
    HMENU bar, file, edit;
    HACCEL acc = LoadAccelerators(ghInst, "KEYS");

    hOut = _lcreat("INPUT.TXT", 0);
    _fmemset(&wc, 0, sizeof wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = InputProc;
    wc.hInstance = ghInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "ConformInput";
    RegisterClass(&wc);
    bar = CreateMenu();
    file = CreatePopupMenu();
    AppendMenu(file, MF_STRING, 41, "&One");
    AppendMenu(file, MF_STRING | MF_GRAYED, 42, "&Two");
    AppendMenu(file, MF_STRING, 40, "&Focus");
    AppendMenu(bar, MF_POPUP, (UINT)file, "&File");
    edit = CreatePopupMenu();
    AppendMenu(edit, MF_STRING, 45, "&Undo");
    AppendMenu(bar, MF_POPUP, (UINT)edit, "&Edit");
    hPopup = CreatePopupMenu();
    AppendMenu(hPopup, MF_STRING, 51, "First");
    AppendMenu(hPopup, MF_STRING, 52, "Second");
    bQuiet = TRUE;
    h = CreateWindow("ConformInput", "Input", WS_OVERLAPPEDWINDOW | WS_VSCROLL, 100, 60, 420, 320, NULL, bar, ghInst, NULL);
    hEdit = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 10, 10, 120, 24, h, (HMENU)7, ghInst, NULL);
    CreateWindow("BUTTON", "&Button", WS_CHILD | WS_VISIBLE, 150, 10, 80, 24, h, (HMENU)8, ghInst, NULL);
    SetScrollRange(h, SB_VERT, 0, 100, FALSE);
    ShowWindow(h, show);
    UpdateWindow(h);
    bQuiet = FALSE;
    while (GetMessage(&msg, NULL, 0, 0)) {
        if (TranslateAccelerator(h, acc, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    _lwrite(hOut, "\r\n", 2);
    _lclose(hOut);
    DestroyMenu(hPopup);
    return msg.wParam;
}
