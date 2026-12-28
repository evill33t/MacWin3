/* Menus, accelerators, dialogs. */
#include "conform.h"
#include <string.h>

MODULE("menu.c")

static char b[300];

void TestMenus(void)
{
    HMENU m, sub, sub2, bar;
    HACCEL acc;
    HWND h;
    MSG msg;
    HBITMAP bmp;

    m = CreatePopupMenu();
    CHECK(m != NULL && IsMenu(m));
    EQ(GetMenuItemCount(m), 0);
    CHECK(AppendMenu(m, MF_STRING, 101, "&One\tCtrl+O"));
    CHECK(AppendMenu(m, MF_STRING | MF_GRAYED, 102, "Two"));
    CHECK(AppendMenu(m, MF_SEPARATOR, 0, NULL));
    CHECK(AppendMenu(m, MF_STRING | MF_CHECKED, 103, "Three"));
    EQ(GetMenuItemCount(m), 4);
    EQW(GetMenuItemID(m, 0), 101);
    EQW(GetMenuItemID(m, 2), 0);
    EQW(GetMenuItemID(m, 9), -1);
    EQ(GetMenuString(m, 101, b, sizeof b, MF_BYCOMMAND), 11);
    EQS(b, "&One\tCtrl+O");
    EQ(GetMenuString(m, 0, b, 5, MF_BYPOSITION), 4);
    EQS(b, "&One");
    EQ(GetMenuString(m, 999, b, sizeof b, MF_BYCOMMAND), 0);

    EQW(GetMenuState(m, 101, MF_BYCOMMAND), 0);
    EQW(GetMenuState(m, 102, MF_BYCOMMAND), MF_GRAYED);
    EQW(GetMenuState(m, 103, MF_BYCOMMAND), MF_CHECKED);
    EQW(GetMenuState(m, 2, MF_BYPOSITION) & MF_SEPARATOR, MF_SEPARATOR);
    EQW(GetMenuState(m, 999, MF_BYCOMMAND), -1);
    EQ(CheckMenuItem(m, 101, MF_BYCOMMAND | MF_CHECKED), MF_UNCHECKED);
    EQ(CheckMenuItem(m, 101, MF_BYCOMMAND | MF_UNCHECKED), MF_CHECKED);
    EQ(CheckMenuItem(m, 999, MF_BYCOMMAND), -1);
    EQ(EnableMenuItem(m, 102, MF_BYCOMMAND | MF_ENABLED), MF_GRAYED);
    EQ(EnableMenuItem(m, 102, MF_BYCOMMAND | MF_DISABLED), MF_ENABLED);
    EQ(EnableMenuItem(m, 102, MF_BYCOMMAND | MF_ENABLED), MF_DISABLED);
    EQ(EnableMenuItem(m, 999, MF_BYCOMMAND | MF_ENABLED), -1);

    CHECK(InsertMenu(m, 103, MF_BYCOMMAND | MF_STRING, 104, "Before three"));
    EQW(GetMenuItemID(m, 3), 104);
    CHECK(InsertMenu(m, 0, MF_BYPOSITION | MF_STRING, 105, "First"));
    EQW(GetMenuItemID(m, 0), 105);
    CHECK(InsertMenu(m, (UINT)-1, MF_BYPOSITION | MF_STRING, 106, "Last"));
    EQW(GetMenuItemID(m, 6), 106);
    CHECK(ModifyMenu(m, 106, MF_BYCOMMAND | MF_STRING, 107, "Changed"));
    GetMenuString(m, 107, b, sizeof b, MF_BYCOMMAND);
    EQS(b, "Changed");
    CHECK(!ModifyMenu(m, 106, MF_BYCOMMAND | MF_STRING, 107, "Changed"));
    CHECK(DeleteMenu(m, 107, MF_BYCOMMAND));
    CHECK(!DeleteMenu(m, 107, MF_BYCOMMAND));
    EQ(GetMenuItemCount(m), 6);

    sub = CreatePopupMenu();
    AppendMenu(sub, MF_STRING, 201, "Deep");
    AppendMenu(sub, MF_STRING, 202, "Deeper");
    CHECK(AppendMenu(m, MF_POPUP, (UINT)sub, "Sub"));
    CHECK(GetSubMenu(m, 6) == sub);
    CHECK(GetSubMenu(m, 0) == NULL);
    EQW(GetMenuItemID(m, 6), -1);                            /* a popup has no identifier */
    EQ(HIBYTE(GetMenuState(m, 6, MF_BYPOSITION)), 2);        /* but its state tells the number of its items */
    CHECK(GetMenuState(m, 6, MF_BYPOSITION) & MF_POPUP);
    GetMenuString(m, 202, b, sizeof b, MF_BYCOMMAND);        /* by command searches the whole tree */
    EQS(b, "Deeper");
    CheckMenuItem(m, 201, MF_BYCOMMAND | MF_CHECKED);
    EQW(GetMenuState(sub, 0, MF_BYPOSITION), MF_CHECKED);
    CHECK(RemoveMenu(m, 6, MF_BYPOSITION));
    CHECK(IsMenu(sub));                                      /* removed, not destroyed */
    AppendMenu(m, MF_POPUP, (UINT)sub, "Sub");
    CHECK(DeleteMenu(m, 6, MF_BYPOSITION));
    CHECK(!IsMenu(sub));
    bmp = CreateBitmap(20, 20, 1, 1, NULL);
    CHECK(AppendMenu(m, MF_BITMAP, 108, (LPCSTR)(DWORD)(UINT)bmp));
    CHECK(GetMenuState(m, 108, MF_BYCOMMAND) & MF_BITMAP);
    CHECK(AppendMenu(m, MF_OWNERDRAW, 109, (LPCSTR)0x12345678L));
    CHECK(GetMenuState(m, 109, MF_BYCOMMAND) & MF_OWNERDRAW);
    CHECK(LOWORD(GetMenuCheckMarkDimensions()) > 0 && HIWORD(GetMenuCheckMarkDimensions()) > 0);
    CHECK(DestroyMenu(m));
    CHECK(!IsMenu(m));
    CHECK(!DestroyMenu(m));
    DeleteObject(bmp);

    /* A menu from the resources. */
    bar = LoadMenu(ghInst, "MAINMENU");
    CHECK(bar != NULL);
    EQ(GetMenuItemCount(bar), 3);
    sub = GetSubMenu(bar, 0);
    EQ(GetMenuItemCount(sub), 5);
    GetMenuString(bar, 0, b, sizeof b, MF_BYPOSITION);
    EQS(b, "&File");
    EQW(GetMenuItemID(bar, 2), 330);
    GetMenuString(sub, 1, b, sizeof b, MF_BYPOSITION);
    EQS(b, "&Save\tCtrl+S");
    CHECK(GetMenuState(sub, 302, MF_BYCOMMAND) & MF_GRAYED);
    CHECK(GetMenuState(sub, 303, MF_BYCOMMAND) & MF_CHECKED);
    sub2 = GetSubMenu(bar, 1);
    CHECK(GetSubMenu(sub2, 1) != NULL);
    EQW(GetMenuItemID(GetSubMenu(sub2, 1), 0), 322);
    CHECK(LoadMenu(ghInst, "NOMENU") == NULL);

    h = CreateWindow("ConformLog", "menu", WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL, bar, ghInst, NULL);
    CHECK(GetMenu(h) == bar);
    ShowWindow(h, SW_SHOWNORMAL);
    Pump();
    CHECK(SetMenu(h, NULL));
    CHECK(GetMenu(h) == NULL);
    CHECK(IsMenu(bar));                                      /* the program keeps it */
    CHECK(SetMenu(h, bar));

    /* Accelerators. */
    acc = LoadAccelerators(ghInst, "KEYS");
    CHECK(acc != NULL);
    msg.hwnd = h;
    msg.message = WM_KEYDOWN;
    msg.wParam = VK_F5;
    msg.lParam = 0x003F0001L;
    LogClear();
    CHECK(TranslateAccelerator(h, acc, &msg));
    CHECK(LogHas("COMMAND"));
    EQW(gLastWp[WM_COMMAND], 305);
    EQ(gLastLp[WM_COMMAND], 0x10000L);                       /* 1 in the high word: not from the menu */
    LogClear();
    msg.wParam = VK_F6;                                      /* belongs to a grayed item */
    CHECK(TranslateAccelerator(h, acc, &msg));
    CHECK(!LogHas("COMMAND"));
    msg.wParam = VK_F7;                                      /* in no table */
    CHECK(!TranslateAccelerator(h, acc, &msg));
    msg.message = WM_CHAR;
    msg.wParam = '?';
    LogClear();
    CHECK(TranslateAccelerator(h, acc, &msg));               /* an ASCII entry */
    EQW(gLastWp[WM_COMMAND], 330);
    msg.message = WM_KEYDOWN;
    msg.wParam = 'S';                                        /* needs Ctrl */
    CHECK(!TranslateAccelerator(h, acc, &msg));

    m = GetSystemMenu(h, FALSE);
    CHECK(m != NULL);
    CHECK(GetMenuState(m, SC_CLOSE, MF_BYCOMMAND) != (UINT)-1);
    CHECK(GetMenuState(m, SC_MINIMIZE, MF_BYCOMMAND) != (UINT)-1);
    AppendMenu(m, MF_STRING, 0x10, "Extra");
    GetSystemMenu(h, TRUE);                                  /* back to the standard one */
    EQW(GetMenuState(GetSystemMenu(h, FALSE), 0x10, MF_BYCOMMAND), -1);
    DestroyWindow(h);
    CHECK(!IsMenu(bar));                                     /* destroyed with its window */
}

/* ---- dialogs --------------------------------------------------------------------------------------------- */
static int nInit, nCmd, idCmd;
static LPARAM lInit;
static HWND hInitFocus, hFocusBefore;
static BOOL bFocusResult = TRUE;

BOOL CALLBACK _export DlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg < WM_USER) LogAdd(MsgName(msg));
    switch (msg) {
    case WM_INITDIALOG:
        nInit++;
        lInit = lp;
        hInitFocus = (HWND)wp;
        if (lp == 5L) EndDialog(h, 55);                      /* ends before it was ever seen */
        if (!bFocusResult) SetFocus(GetDlgItem(h, 12));
        return bFocusResult;
    case WM_COMMAND:
        if (HIWORD(lp)) break;                               /* focus notifications of the edit control */
        nCmd++;
        idCmd = wp;
        if (wp == IDOK || wp == IDCANCEL) { EndDialog(h, wp + 100); return TRUE; }
        break;
    }
    return FALSE;
}

BOOL CALLBACK _export ModalProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) { PostMessage(h, WM_COMMAND, (WPARAM)lp, 0L); return TRUE; }
    if (msg == WM_COMMAND && lp == 0L) {
        CHECK(!IsWindowEnabled(ghMain));                     /* the owner cannot be used meanwhile */
        EndDialog(h, wp);
        CHECK(IsWindow(h));                                  /* it is still there until the loop ends */
        return TRUE;
    }
    return FALSE;
}

static void PressKey(HWND dlg, HWND target, WPARAM vk)
{
    MSG msg;
    msg.hwnd = target;
    msg.message = WM_KEYDOWN;
    msg.wParam = vk;
    msg.lParam = 1L;
    msg.time = GetTickCount();
    IsDialogMessage(dlg, &msg);
}

void TestDialogs(void)
{
    HWND d, e;
    RECT r, c;
    BOOL ok;
    int bx, by;
    LONG u;
    HFONT f;
    DLGPROC dlg = PROC(DLGPROC, DlgProc);

    u = GetDialogBaseUnits();
    bx = LOWORD(u);
    by = HIWORD(u);
    CHECK(bx >= 6 && bx <= 10 && by >= 12 && by <= 20);

    LogClear();
    d = CreateDialogParam(ghInst, "SYSFONT", ghMain, dlg, 7L);
    CHECK(d != NULL);
    EQ(nInit, 1);
    EQ(lInit, 7L);
    CHECK(LogOrder("SETFONT INITDIALOG") || !LogHas("SETFONT"));
    SetRect(&r, 4, 8, 8, 16);
    MapDialogRect(d, &r);
    EQR(r, bx, by, 2 * bx, 2 * by);
    GetClientRect(d, &c);
    EQ(c.right, 120 * bx / 4);                               /* the template says 120 x 60 */
    EQ(c.bottom, 60 * by / 8);
    GetWindowRect(GetDlgItem(d, 11), &r);
    ScreenToClient(d, (POINT FAR *)&r.left);
    EQ(r.left, 10 * bx / 4);
    EQ(r.top, 20 * by / 8);
    EQ(GetWindowLong(d, DWL_MSGRESULT), 0L);
    EQ(SetWindowLong(d, DWL_USER, 99L), 0L);
    EQ(GetWindowLong(d, DWL_USER), 99L);
    EQ(GetClassName(d, b, sizeof b), 6);
    EQS(b, "#32770");
    CHECK(DestroyWindow(d));

    /* With a font of its own the units come from that font. */
    d = CreateDialog(ghInst, "FONTED", ghMain, dlg);
    CHECK(d != NULL);
    f = (HFONT)SendMessage(d, WM_GETFONT, 0, 0L);
    CHECK(f != NULL);
    CHECK((HFONT)SendMessage(GetDlgItem(d, 11), WM_GETFONT, 0, 0L) == f);
    SetRect(&r, 0, 0, 40, 80);
    MapDialogRect(d, &r);
    CHECK(r.right > 40 && r.right < 10 * bx + 1 && r.bottom > 80 && r.bottom <= 10 * by);
    GetClientRect(d, &c);
    SetRect(&r, 0, 0, 120, 60);
    MapDialogRect(d, &r);
    CHECK(EqualRect(&c, &r));
    CHECK(hInitFocus == GetDlgItem(d, 11));                  /* the first control with WS_TABSTOP */

    /* Text and numbers. */
    SetDlgItemText(d, 11, "42 units");
    EQ(GetDlgItemText(d, 11, b, sizeof b), 8);
    EQS(b, "42 units");
    GetDlgItemInt(d, 11, &ok, FALSE);                        /* what it returns then is not known */
    CHECK(!ok);                                              /* documented: nothing but digits */
    SetDlgItemInt(d, 11, (UINT)-17, TRUE);
    GetDlgItemText(d, 11, b, sizeof b);
    EQS(b, "-17");
    EQ((int)GetDlgItemInt(d, 11, &ok, TRUE), -17);
    CHECK(ok);
    SetDlgItemInt(d, 11, 60000U, FALSE);
    EQW(GetDlgItemInt(d, 11, &ok, FALSE), 60000U);
    CHECK(ok);
    SetDlgItemText(d, 11, "abc");
    EQ(GetDlgItemInt(d, 11, &ok, TRUE), 0);
    CHECK(!ok);
    SetDlgItemText(d, 11, "70000");
    GetDlgItemInt(d, 11, &ok, FALSE);
    CHECK(!ok);                                              /* does not fit */

    CheckDlgButton(d, 13, 1);
    EQ(IsDlgButtonChecked(d, 13), 1);
    CheckDlgButton(d, 13, 0);
    EQ(IsDlgButtonChecked(d, 13), 0);
    CheckRadioButton(d, 21, 23, 22);
    CHECK(!IsDlgButtonChecked(d, 21) && IsDlgButtonChecked(d, 22) && !IsDlgButtonChecked(d, 23));
    CheckRadioButton(d, 21, 23, 23);
    CHECK(!IsDlgButtonChecked(d, 22) && IsDlgButtonChecked(d, 23));

    /* The keyboard: groups and tab stops. */
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, 11), FALSE) == GetDlgItem(d, 12));
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, 12), TRUE) == GetDlgItem(d, 11));
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, IDCANCEL), FALSE) == GetDlgItem(d, 11));     /* round trip */
    CHECK(GetNextDlgTabItem(d, GetDlgItem(d, 13), FALSE) == GetDlgItem(d, 23));           /* the checked radio button */
    CHECK(GetNextDlgGroupItem(d, GetDlgItem(d, 21), FALSE) == GetDlgItem(d, 22));
    CHECK(GetNextDlgGroupItem(d, GetDlgItem(d, 23), FALSE) == GetDlgItem(d, 21));
    CHECK(GetNextDlgGroupItem(d, GetDlgItem(d, 21), TRUE) == GetDlgItem(d, 23));

    ShowWindow(d, SW_SHOW);
    SetFocus(GetDlgItem(d, 11));
    PressKey(d, GetDlgItem(d, 11), VK_TAB);
    CHECK(GetFocus() == GetDlgItem(d, 12));
    SendMessage(d, WM_NEXTDLGCTL, 1, 0L);
    CHECK(GetFocus() == GetDlgItem(d, 11));
    SendMessage(d, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(d, 13), 1L);
    CHECK(GetFocus() == GetDlgItem(d, 13));
    SetFocus(GetDlgItem(d, 23));
    PressKey(d, GetDlgItem(d, 23), VK_DOWN);
    CHECK(GetFocus() == GetDlgItem(d, 21));
    CHECK(IsDlgButtonChecked(d, 21) && !IsDlgButtonChecked(d, 23));      /* arrows check automatic radio buttons */

    /* The default button. */
    EQ(SendMessage(d, DM_GETDEFID, 0, 0L), MAKELONG(IDOK, DC_HASDEFID));
    SendMessage(d, DM_SETDEFID, IDCANCEL, 0L);
    EQ(SendMessage(d, DM_GETDEFID, 0, 0L), MAKELONG(IDCANCEL, DC_HASDEFID));
    SendMessage(d, DM_SETDEFID, IDOK, 0L);
    SetFocus(GetDlgItem(d, 11));
    nCmd = 0;
    LogClear();
    PressKey(d, GetDlgItem(d, 11), VK_RETURN);
    Pump();
    EQ(nCmd, 1);
    EQ(idCmd, IDOK);
    DestroyWindow(d);

    /* WM_GETDLGCODE of the controls. */
    d = CreateDialog(ghInst, "FONTED", ghMain, dlg);
    e = GetDlgItem(d, 11);
    EQ(SendMessage(e, WM_GETDLGCODE, 0, 0L), DLGC_WANTCHARS | DLGC_HASSETSEL | DLGC_WANTARROWS);
    EQ(SendMessage(GetDlgItem(d, IDOK), WM_GETDLGCODE, 0, 0L), DLGC_BUTTON | DLGC_DEFPUSHBUTTON);
    EQ(SendMessage(GetDlgItem(d, IDCANCEL), WM_GETDLGCODE, 0, 0L), DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON);
    EQ(SendMessage(GetDlgItem(d, 13), WM_GETDLGCODE, 0, 0L), DLGC_BUTTON);
    EQ(SendMessage(GetDlgItem(d, 21), WM_GETDLGCODE, 0, 0L), DLGC_BUTTON | DLGC_RADIOBUTTON);
    EQ(SendMessage(GetDlgItem(d, 14), WM_GETDLGCODE, 0, 0L), DLGC_STATIC);
    CHECK(SendMessage(GetDlgItem(d, 12), WM_GETDLGCODE, 0, 0L) & DLGC_WANTARROWS);
    DestroyWindow(d);

    /* A procedure that sets the focus itself returns FALSE. */
    bFocusResult = FALSE;
    d = CreateDialog(ghInst, "FONTED", ghMain, dlg);
    CHECK(GetFocus() == GetDlgItem(d, 12));
    bFocusResult = TRUE;
    DestroyWindow(d);

    /* Modal ones. */
    EQ(DialogBoxParam(ghInst, "FONTED", ghMain, PROC(DLGPROC, ModalProc), 321L), 321);
    CHECK(IsWindowEnabled(ghMain));
    CHECK(GetActiveWindow() == ghMain);
    EQ(DialogBoxParam(ghInst, "FONTED", ghMain, dlg, 5L), 55);
    EQ(DialogBox(ghInst, "NODIALOG", ghMain, dlg), -1);
    CHECK(CreateDialog(ghInst, "NODIALOG", ghMain, dlg) == NULL);

    /* DlgDirList: files and drives. */
    d = CreateDialog(ghInst, "FONTED", ghMain, dlg);
    lstrcpy(b, "*.EXE");
    CHECK(DlgDirList(d, b, 12, 14, 0));
    EQS(b, "*.EXE");
    CHECK(SendDlgItemMessage(d, 12, LB_GETCOUNT, 0, 0L) >= 1);
    CHECK(SendDlgItemMessage(d, 12, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)(LPSTR)"conform.exe") >= 0);
    CHECK(GetDlgItemText(d, 14, b, sizeof b) >= 2);          /* the directory without a backslash at the end */
    DestroyWindow(d);
}
