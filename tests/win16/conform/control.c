/* The built-in controls: messages, return values, notifications. */
#include "conform.h"
#include <string.h>

MODULE("control.c")

static char b[600];
static char szNote[400];                    /* notifications of the control under test: "1 5 " */
static HWND hPar, hCtl;
static WNDPROC lpfnOld;
static DRAWITEMSTRUCT diLast;
static int nDraw, nMeasure, nDelete, nCompare;
static DWORD dwDeleted;
static MEASUREITEMSTRUCT miLast;

LRESULT CALLBACK _export ParentProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if ((HWND)LOWORD(lp) == hCtl || !hCtl) {
            if (lstrlen(szNote) < 380) wsprintf(szNote + lstrlen(szNote), "%d ", HIWORD(lp));
        }
        return 0;
    case WM_MEASUREITEM:
        nMeasure++;
        miLast = *(MEASUREITEMSTRUCT FAR *)lp;
        ((MEASUREITEMSTRUCT FAR *)lp)->itemHeight = 20 + ((MEASUREITEMSTRUCT FAR *)lp)->itemID % 5;
        return TRUE;
    case WM_DRAWITEM:
        nDraw++;
        diLast = *(DRAWITEMSTRUCT FAR *)lp;
        return TRUE;
    case WM_DELETEITEM:
        nDelete++;
        dwDeleted = ((DELETEITEMSTRUCT FAR *)lp)->itemData;
        return TRUE;
    case WM_COMPAREITEM: {
        COMPAREITEMSTRUCT FAR *c = (COMPAREITEMSTRUCT FAR *)lp;
        nCompare++;
        return c->itemData1 < c->itemData2 ? -1L : c->itemData1 > c->itemData2 ? 1L : 0L;
    }
    }
    return DefWindowProc(h, msg, wp, lp);
}

static HWND Parent(void)
{
    static BOOL done;
    if (!done) {
        WNDCLASS wc;
        _fmemset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = ParentProc;
        wc.hInstance = ghInst;
        wc.hbrBackground = GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = "ConformParent";
        done = RegisterClass(&wc) != 0;
    }
    hPar = CreateWindow("ConformParent", "Parent", WS_OVERLAPPEDWINDOW, 80, 80, 420, 320, NULL, NULL, ghInst, NULL);
    ShowWindow(hPar, SW_SHOWNORMAL);
    UpdateWindow(hPar);
    Pump();
    return hPar;
}

static HWND Ctl(LPCSTR cls, LPCSTR text, DWORD style, int cx, int cy)
{
    HWND h;
    hCtl = NULL;
    h = CreateWindow(cls, text, WS_CHILD | WS_VISIBLE | style, 10, 10, cx, cy, hPar, (HMENU)100, ghInst, NULL);
    hCtl = h;
    UpdateWindow(h);
    Pump();
    szNote[0] = 0;
    return h;
}

static LRESULT S(HWND h, UINT msg, WPARAM wp, LPARAM lp) { return SendMessage(h, msg, wp, lp); }
static LRESULT ST(HWND h, UINT msg, WPARAM wp, LPSTR s) { return SendMessage(h, msg, wp, (LPARAM)s); }
static LPSTR Notes(void)                    /* what came since the last call */
{
    static char copy[400];
    lstrcpy(copy, szNote);
    szNote[0] = 0;
    return copy;
}
static void Key(HWND h, WPARAM vk) { S(h, WM_KEYDOWN, vk, 1L); S(h, WM_KEYUP, vk, 0xC0000001L); }
static void Char(HWND h, WPARAM c) { S(h, WM_CHAR, c, 1L); }
static void Click(HWND h, int x, int y)
{
    S(h, WM_LBUTTONDOWN, MK_LBUTTON, MAKELONG(x, y));
    S(h, WM_LBUTTONUP, 0, MAKELONG(x, y));
}

/* ---- buttons ------------------------------------------------------------------------------------- */
void TestButton(void)
{
    HWND h, r1, r2;

    Parent();
    h = Ctl("BUTTON", "&Push", BS_PUSHBUTTON, 80, 25);
    Click(h, 5, 5);
    EQS(Notes(), "0 ");                                      /* BN_CLICKED */
    S(h, WM_LBUTTONDOWN, MK_LBUTTON, MAKELONG(5, 5));
    CHECK(S(h, BM_GETSTATE, 0, 0L) & 4);                     /* pressed */
    CHECK(S(h, BM_GETSTATE, 0, 0L) & 8);                     /* has the focus */
    CHECK(GetCapture() == h);
    S(h, WM_MOUSEMOVE, MK_LBUTTON, MAKELONG(200, 5));
    CHECK(!(S(h, BM_GETSTATE, 0, 0L) & 4));
    S(h, WM_LBUTTONUP, 0, MAKELONG(200, 5));                 /* released outside */
    CHECK(_fstrstr(Notes(), "0 ") == NULL);
    CHECK(GetCapture() == NULL);
    Key(h, VK_SPACE);
    CHECK(_fstrstr(Notes(), "0 ") != NULL);
    EQ(S(h, BM_GETCHECK, 0, 0L), 0);
    S(h, BM_SETCHECK, 1, 0L);
    EQ(S(h, BM_GETCHECK, 0, 0L), 0);                         /* push buttons have no check */
    S(h, BM_SETSTATE, 1, 0L);
    CHECK(S(h, BM_GETSTATE, 0, 0L) & 4);
    S(h, BM_SETSTATE, 0, 0L);
    S(h, BM_SETSTYLE, (WPARAM)BS_DEFPUSHBUTTON, 1L);
    EQ(GetWindowLong(h, GWL_STYLE) & 0x0FL, BS_DEFPUSHBUTTON);
    DestroyWindow(h);

    h = Ctl("BUTTON", "Check", BS_CHECKBOX, 80, 25);
    Click(h, 5, 5);
    EQ(S(h, BM_GETCHECK, 0, 0L), 0);                         /* the program has to do it */
    EQS(Notes(), "0 ");
    S(h, BM_SETCHECK, 1, 0L);
    EQ(S(h, BM_GETCHECK, 0, 0L), 1);
    EQ(S(h, BM_GETSTATE, 0, 0L) & 3, 1);
    EQS(Notes(), "");
    DestroyWindow(h);

    h = Ctl("BUTTON", "Auto", BS_AUTOCHECKBOX, 80, 25);
    Click(h, 5, 5);
    EQ(S(h, BM_GETCHECK, 0, 0L), 1);
    Click(h, 5, 5);
    EQ(S(h, BM_GETCHECK, 0, 0L), 0);
    DestroyWindow(h);
    h = Ctl("BUTTON", "Three", BS_AUTO3STATE, 80, 25);
    Click(h, 5, 5);
    Click(h, 5, 5);
    EQ(S(h, BM_GETCHECK, 0, 0L), 2);
    Click(h, 5, 5);
    EQ(S(h, BM_GETCHECK, 0, 0L), 0);
    DestroyWindow(h);

    r1 = CreateWindow("BUTTON", "1", WS_CHILD | WS_VISIBLE | WS_GROUP | BS_AUTORADIOBUTTON, 0, 0, 50, 20, hPar, (HMENU)1, ghInst, NULL);
    r2 = CreateWindow("BUTTON", "2", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 0, 30, 50, 20, hPar, (HMENU)2, ghInst, NULL);
    Click(r1, 5, 5);
    CHECK(S(r1, BM_GETCHECK, 0, 0L) == 1 && S(r2, BM_GETCHECK, 0, 0L) == 0);
    Click(r2, 5, 5);
    CHECK(S(r1, BM_GETCHECK, 0, 0L) == 0 && S(r2, BM_GETCHECK, 0, 0L) == 1);
    /* Only the checked one is a tab stop. */
    CHECK(!(GetWindowLong(r1, GWL_STYLE) & WS_TABSTOP) && (GetWindowLong(r2, GWL_STYLE) & WS_TABSTOP));
    DestroyWindow(r1);
    DestroyWindow(r2);

    h = Ctl("BUTTON", "Group", BS_GROUPBOX, 80, 40);
    CHECK(S(h, WM_NCHITTEST, 0, 0L) == HTTRANSPARENT);
    DestroyWindow(h);
    h = Ctl("BUTTON", "Disabled", BS_PUSHBUTTON | WS_DISABLED, 80, 25);
    EQ(GetWindowText(h, b, sizeof b), 8);
    EQS(b, "Disabled");
    DestroyWindow(h);

    h = Ctl("STATIC", "Text", SS_LEFT, 80, 20);
    EQ(GetWindowText(h, b, sizeof b), 4);
    SetWindowText(h, "Other");
    EQ(GetWindowTextLength(h), 5);
    CHECK(S(h, WM_NCHITTEST, 0, 0L) == HTTRANSPARENT);
    DestroyWindow(h);
    h = Ctl("STATIC", "", SS_ICON, 32, 32);
    CHECK(S(h, STM_GETICON, 0, 0L) == 0L);
    S(h, STM_SETICON, (WPARAM)LoadIcon(NULL, IDI_HAND), 0L);
    CHECK((HICON)S(h, STM_GETICON, 0, 0L) == LoadIcon(NULL, IDI_HAND));
    DestroyWindow(h);

    h = Ctl("SCROLLBAR", "", SBS_HORZ, 120, 17);
    SetScrollRange(h, SB_CTL, 0, 100, FALSE);
    SetScrollPos(h, SB_CTL, 40, TRUE);
    EQ(GetScrollPos(h, SB_CTL), 40);
    DestroyWindow(h);
    DestroyWindow(hPar);
}

/* ---- list boxes ------------------------------------------------------------------------------------- */
void TestListBox(void)
{
    HWND h;
    RECT r;
    int sel[5], i;
    LONG l;

    Parent();
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_SORT | WS_VSCROLL | WS_BORDER, 120, 100);
    EQ(S(h, LB_GETCOUNT, 0, 0L), 0);
    EQ(S(h, LB_GETCURSEL, 0, 0L), LB_ERR);
    EQ(ST(h, LB_ADDSTRING, 0, "pear"), 0);
    EQ(ST(h, LB_ADDSTRING, 0, "apple"), 0);                  /* sorted */
    EQ(ST(h, LB_ADDSTRING, 0, "Orange"), 1);
    EQ(ST(h, LB_ADDSTRING, 0, "Banana"), 1);
    l = ST(h, LB_ADDSTRING, 0, "apple");                     /* before or behind its equal: not known */
    CHECK(l == 0L || l == 1L);
    EQ(ST(h, LB_INSERTSTRING, 0, "zz first"), 0);            /* never sorts */
    EQ(ST(h, LB_INSERTSTRING, (WPARAM)-1, "last"), 6);
    EQ(S(h, LB_GETCOUNT, 0, 0L), 7);                         /* zz first, apple, apple, Banana, Orange, pear, last */
    EQ(ST(h, LB_GETTEXT, 3, b), 6);
    EQS(b, "Banana");
    EQ(S(h, LB_GETTEXTLEN, 4, 0L), 6);
    EQ(ST(h, LB_GETTEXT, 7, b), LB_ERR);
    EQ(ST(h, LB_FINDSTRING, (WPARAM)-1, "OR"), 4);           /* beginning, any case */
    EQ(ST(h, LB_FINDSTRING, 1, "app"), 2);                   /* starts behind the index */
    EQ(ST(h, LB_FINDSTRING, 2, "app"), 1);                   /* and goes round */
    EQ(ST(h, LB_FINDSTRING, (WPARAM)-1, "range"), LB_ERR);
    EQ(ST(h, LB_FINDSTRINGEXACT, (WPARAM)-1, "pea"), LB_ERR);
    EQ(ST(h, LB_FINDSTRINGEXACT, (WPARAM)-1, "PEAR"), 5);
    EQ(S(h, LB_SETCURSEL, 3, 0L), 3);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 3);
    EQ(S(h, LB_GETSEL, 3, 0L), 1);
    EQ(S(h, LB_GETSEL, 2, 0L), 0);
    EQ(S(h, LB_SETCURSEL, 70, 0L), LB_ERR);
    EQ(S(h, LB_SETCURSEL, (WPARAM)-1, 0L), LB_ERR);
    EQ(S(h, LB_GETCURSEL, 0, 0L), LB_ERR);
    EQ(ST(h, LB_SELECTSTRING, (WPARAM)-1, "pe"), 5);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 5);
    EQS(Notes(), "");                                        /* messages of the program do not notify it */
    EQ(S(h, LB_SETITEMDATA, 2, 0x11223344L), 0);
    EQ(S(h, LB_GETITEMDATA, 2, 0L), 0x11223344L);
    EQ(S(h, LB_GETITEMDATA, 1, 0L), 0L);
    EQ(S(h, LB_DELETESTRING, 0, 0L), 6);                     /* the number that is left */
    EQ(S(h, LB_GETITEMDATA, 1, 0L), 0x11223344L);            /* data moves with its item */
    EQ(S(h, LB_DELETESTRING, 40, 0L), LB_ERR);

    S(h, LB_SETCURSEL, 0, 0L);
    SetFocus(h);
    CHECK(_fstrstr(Notes(), "4 ") != NULL);                  /* LBN_SETFOCUS */
    Key(h, VK_DOWN);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 1);
    EQS(Notes(), "1 ");                                      /* LBN_SELCHANGE */
    Key(h, VK_END);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 5);
    Key(h, VK_HOME);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 0);
    Notes();
    Char(h, 'o');                                            /* typing a letter finds the item */
    EQ(S(h, LB_GETCURSEL, 0, 0L), 3);
    EQS(Notes(), "1 ");
    S(h, LB_GETITEMRECT, 1, (LPARAM)(LPRECT)&r);
    CHECK(r.left == 0 && r.bottom - r.top == (int)S(h, LB_GETITEMHEIGHT, 0, 0L));
    Click(h, 5, r.top + 3);
    EQ(S(h, LB_GETCURSEL, 0, 0L), 1);
    EQS(Notes(), "1 ");
    S(h, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELONG(5, r.top + 3));
    S(h, WM_LBUTTONUP, 0, MAKELONG(5, r.top + 3));
    CHECK(_fstrstr(Notes(), "2 ") != NULL);                  /* LBN_DBLCLK */
    SetFocus(hPar);
    CHECK(_fstrstr(Notes(), "5 ") != NULL);                  /* LBN_KILLFOCUS */

    for (i = 0; i < 30; i++) { wsprintf(b, "item %02d", i); ST(h, LB_ADDSTRING, 0, b); }
    EQ(S(h, LB_GETTOPINDEX, 0, 0L), 0);
    S(h, LB_SETTOPINDEX, 10, 0L);
    EQ(S(h, LB_GETTOPINDEX, 0, 0L), 10);
    S(h, LB_GETITEMRECT, 10, (LPARAM)(LPRECT)&r);
    EQ(r.top, 0);
    S(h, LB_SETCURSEL, 0, 0L);                               /* scrolls into view */
    EQ(S(h, LB_GETTOPINDEX, 0, 0L), 0);
    S(h, WM_VSCROLL, SB_LINEDOWN, 0L);
    EQ(S(h, LB_GETTOPINDEX, 0, 0L), 1);
    S(h, LB_RESETCONTENT, 0, 0L);
    EQ(S(h, LB_GETCOUNT, 0, 0L), 0);
    EQ(S(h, LB_GETCURSEL, 0, 0L), LB_ERR);
    lstrcpy(b, gDir);
    lstrcat(b, "*.EXE");
    CHECK(ST(h, LB_DIR, 0, b) >= 0);
    CHECK(ST(h, LB_FINDSTRINGEXACT, (WPARAM)-1, "conform.exe") >= 0);
    S(h, LB_RESETCONTENT, 0, 0L);
    ST(h, LB_DIR, 0x4000 | 0x8000, "*.*");                   /* only the drives */
    CHECK(ST(h, LB_FINDSTRINGEXACT, (WPARAM)-1, "[-c-]") >= 0);
    S(h, LB_SETHORIZONTALEXTENT, 300, 0L);
    EQ(S(h, LB_GETHORIZONTALEXTENT, 0, 0L), 300);
    DestroyWindow(h);

    /* The height is cut to whole lines, unless LBS_NOINTEGRALHEIGHT is set. */
    h = Ctl("LISTBOX", "", LBS_NOTIFY, 120, 101);
    GetClientRect(h, &r);
    EQ(r.bottom % (int)S(h, LB_GETITEMHEIGHT, 0, 0L), 0);
    DestroyWindow(h);
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 120, 101);
    GetClientRect(h, &r);
    EQ(r.bottom, 101);
    DestroyWindow(h);

    /* Several selected at once. */
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_MULTIPLESEL, 120, 100);
    for (i = 0; i < 5; i++) { wsprintf(b, "%d", i); ST(h, LB_ADDSTRING, 0, b); }
    CHECK(S(h, LB_SETSEL, TRUE, 1L) != LB_ERR);
    S(h, LB_SETSEL, TRUE, 3L);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 2);
    EQ(S(h, LB_GETSELITEMS, 5, (LPARAM)(LPINT)sel), 2);
    CHECK(sel[0] == 1 && sel[1] == 3);
    CHECK(S(h, LB_SELITEMRANGE, TRUE, MAKELONG(2, 4)) != LB_ERR);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 4);
    S(h, LB_SETSEL, FALSE, -1L);                             /* all */
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 0);
    S(h, LB_SETSEL, TRUE, -1L);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 5);
    S(h, LB_SETSEL, FALSE, -1L);
    S(h, LB_GETITEMRECT, 2, (LPARAM)(LPRECT)&r);
    Click(h, 5, r.top + 3);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 1);
    S(h, LB_GETITEMRECT, 0, (LPARAM)(LPRECT)&r);
    Click(h, 5, r.top + 3);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 2);                      /* clicks add up here */
    Click(h, 5, r.top + 3);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 1);
    S(h, LB_SETCARETINDEX, 4, 0L);
    EQ(S(h, LB_GETCARETINDEX, 0, 0L), 4);
    DestroyWindow(h);
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_EXTENDEDSEL, 120, 100);
    for (i = 0; i < 5; i++) { wsprintf(b, "%d", i); ST(h, LB_ADDSTRING, 0, b); }
    S(h, LB_GETITEMRECT, 2, (LPARAM)(LPRECT)&r);
    Click(h, 5, r.top + 3);
    S(h, LB_GETITEMRECT, 0, (LPARAM)(LPRECT)&r);
    Click(h, 5, r.top + 3);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), 1);                      /* here a click starts anew */
    DestroyWindow(h);
    h = Ctl("LISTBOX", "", LBS_NOTIFY, 120, 100);
    EQ(S(h, LB_GETSELCOUNT, 0, 0L), LB_ERR);                 /* only for several */
    DestroyWindow(h);

    /* Without a string, only data. */
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_OWNERDRAWFIXED, 120, 100);
    S(h, LB_ADDSTRING, 0, 55L);
    EQ(S(h, LB_GETITEMDATA, 0, 0L), 55L);
    *(DWORD *)b = 0;
    EQ(ST(h, LB_GETTEXT, 0, b), 4);
    EQ(*(DWORD *)b, 55L);
    DestroyWindow(h);
    DestroyWindow(hPar);
}

/* ---- combo boxes --------------------------------------------------------------------------------------- */
void TestComboBox(void)
{
    HWND h;
    RECT r;
    int i;
    LONG l;

    Parent();
    h = Ctl("COMBOBOX", "", CBS_DROPDOWNLIST | CBS_SORT | WS_VSCROLL, 120, 120);
    EQ(ST(h, CB_ADDSTRING, 0, "two"), 0);
    EQ(ST(h, CB_ADDSTRING, 0, "one"), 0);
    EQ(ST(h, CB_INSERTSTRING, (WPARAM)-1, "three"), 2);
    EQ(S(h, CB_GETCOUNT, 0, 0L), 3);
    EQ(S(h, CB_GETCURSEL, 0, 0L), CB_ERR);
    EQ(S(h, CB_SETCURSEL, 1, 0L), 1);
    EQ(S(h, CB_GETCURSEL, 0, 0L), 1);
    EQ(GetWindowText(h, b, sizeof b), 3);
    EQS(b, "two");
    EQS(Notes(), "");
    EQ(ST(h, CB_GETLBTEXT, 2, b), 5);
    EQS(b, "three");
    EQ(S(h, CB_GETLBTEXTLEN, 0, 0L), 3);
    EQ(ST(h, CB_GETLBTEXT, 9, b), CB_ERR);
    EQ(ST(h, CB_FINDSTRING, (WPARAM)-1, "TH"), 2);
    EQ(ST(h, CB_SELECTSTRING, (WPARAM)-1, "on"), 0);
    EQ(ST(h, CB_FINDSTRINGEXACT, (WPARAM)-1, "tw"), CB_ERR);
    S(h, CB_SETITEMDATA, 1, 123456L);
    EQ(S(h, CB_GETITEMDATA, 1, 0L), 123456L);
    EQ(S(h, CB_DELETESTRING, 0, 0L), 2);
    EQ(S(h, CB_GETCURSEL, 0, 0L), CB_ERR);                   /* the selected one is gone */
    EQ(S(h, CB_GETDROPPEDSTATE, 0, 0L), 0);
    GetWindowRect(h, &r);
    i = r.bottom - r.top;                                    /* closed: only the field */
    CHECK(i > 10 && i < 40);
    S(h, CB_SHOWDROPDOWN, TRUE, 0L);
    CHECK(S(h, CB_GETDROPPEDSTATE, 0, 0L));
    CHECK(_fstrstr(Notes(), "7 ") != NULL);                  /* CBN_DROPDOWN */
    S(h, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)(LPRECT)&r);
    EQ(r.bottom - r.top > 40, 1);
    S(h, CB_SHOWDROPDOWN, FALSE, 0L);
    CHECK(!S(h, CB_GETDROPPEDSTATE, 0, 0L));
    CHECK(_fstrstr(Notes(), "8 ") != NULL);                  /* CBN_CLOSEUP */
    SetFocus(h);
    CHECK(_fstrstr(Notes(), "3 ") != NULL);                  /* CBN_SETFOCUS */
    S(h, CB_SETCURSEL, 0, 0L);
    Key(h, VK_DOWN);
    EQ(S(h, CB_GETCURSEL, 0, 0L), 1);
    CHECK(_fstrstr(Notes(), "1 ") != NULL);                  /* CBN_SELCHANGE */
    EQ(S(h, CB_SETEXTENDEDUI, TRUE, 0L), 0);
    EQ(S(h, CB_GETEXTENDEDUI, 0, 0L), 1);
    EQ(S(h, CB_GETEDITSEL, 0, 0L), CB_ERR);                  /* it has no edit field */
    CHECK(S(h, CB_GETITEMHEIGHT, 0, 0L) > 5);
    S(h, CB_RESETCONTENT, 0, 0L);
    EQ(S(h, CB_GETCOUNT, 0, 0L), 0);
    DestroyWindow(h);

    h = Ctl("COMBOBOX", "", CBS_DROPDOWN, 120, 120);
    for (i = 0; i < 4; i++) { wsprintf(b, "value %d", i); ST(h, CB_ADDSTRING, 0, b); }
    SetWindowText(h, "free text");
    GetWindowText(h, b, sizeof b);
    EQS(b, "free text");
    EQ(S(h, CB_GETCURSEL, 0, 0L), CB_ERR);
    S(h, CB_SETEDITSEL, 0, MAKELONG(2, 4));
    l = S(h, CB_GETEDITSEL, 0, 0L);
    EQ(l, MAKELONG(2, 4));
    S(h, CB_LIMITTEXT, 5, 0L);
    S(h, CB_SETCURSEL, 2, 0L);
    GetWindowText(h, b, sizeof b);
    EQS(b, "value 2");
    CHECK(GetWindow(h, GW_CHILD) != NULL);
    GetClassName(GetWindow(h, GW_CHILD), b, sizeof b);
    EQ(lstrcmpi(b, "edit"), 0);
    Notes();
    S(h, CB_LIMITTEXT, 0, 0L);
    SetWindowText(h, "");
    Notes();
    SetFocus(h);
    CHECK(GetFocus() == GetWindow(h, GW_CHILD));             /* the edit control gets it */
    Notes();
    Char(GetFocus(), 'q');
    EQS(Notes(), "6 5 ");                                    /* CBN_EDITUPDATE, CBN_EDITCHANGE */
    DestroyWindow(h);

    h = Ctl("COMBOBOX", "", CBS_SIMPLE, 120, 120);
    GetWindowRect(h, &r);
    CHECK(r.bottom - r.top > 90);                            /* the list is always open */
    DestroyWindow(h);
    DestroyWindow(hPar);
}

/* ---- edit controls ---------------------------------------------------------------------------------------- */
void TestEdit(void)
{
    HWND h;
    LONG l;
    RECT r;
    HLOCAL hl;

    Parent();
    h = Ctl("EDIT", "Hello", WS_BORDER | ES_AUTOHSCROLL, 120, 24);
    EQ(GetWindowTextLength(h), 5);
    EQ(S(h, EM_GETSEL, 0, 0L), 0L);
    S(h, EM_SETSEL, 0, MAKELONG(1, 3));
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(1, 3));
    ST(h, EM_REPLACESEL, 0, "XYZ");
    GetWindowText(h, b, sizeof b);
    EQS(b, "HXYZlo");
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(4, 4));              /* the caret is behind the new text */
    S(h, EM_SETSEL, 0, MAKELONG(0, -1));                     /* everything */
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(0, 6));
    S(h, EM_SETSEL, 0, MAKELONG(3, 100));
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(3, 6));
    Notes();
    SetWindowText(h, "new");
    CHECK(_fstrstr(Notes(), "768 ") != NULL);                /* EN_CHANGE, for the program's text as well */
    EQ(S(h, EM_GETMODIFY, 0, 0L), 0L);
    SetFocus(h);
    CHECK(_fstrstr(Notes(), "256 ") != NULL);                /* EN_SETFOCUS */
    S(h, EM_SETSEL, 0, MAKELONG(3, 3));
    Char(h, '!');
    EQS(Notes(), "1024 768 ");                               /* EN_UPDATE, then EN_CHANGE */
    CHECK(S(h, EM_GETMODIFY, 0, 0L));
    GetWindowText(h, b, sizeof b);
    EQS(b, "new!");
    CHECK(S(h, EM_CANUNDO, 0, 0L));
    CHECK(S(h, EM_UNDO, 0, 0L));
    GetWindowText(h, b, sizeof b);
    EQS(b, "new");
    S(h, EM_EMPTYUNDOBUFFER, 0, 0L);
    CHECK(!S(h, EM_CANUNDO, 0, 0L));
    S(h, EM_SETMODIFY, 0, 0L);
    CHECK(!S(h, EM_GETMODIFY, 0, 0L));

    /* Keys. */
    Key(h, VK_HOME);
    EQ(S(h, EM_GETSEL, 0, 0L), 0L);
    Key(h, VK_RIGHT);
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(1, 1));
    Key(h, VK_DELETE);
    GetWindowText(h, b, sizeof b);
    EQS(b, "nw");
    Char(h, VK_BACK);
    GetWindowText(h, b, sizeof b);
    EQS(b, "w");
    Key(h, VK_END);
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(1, 1));

    S(h, EM_LIMITTEXT, 4, 0L);
    Notes();
    Char(h, 'a'); Char(h, 'b'); Char(h, 'c'); Char(h, 'd');
    GetWindowText(h, b, sizeof b);
    EQS(b, "wabc");
    CHECK(_fstrstr(Notes(), "1281 ") != NULL);               /* EN_MAXTEXT */
    SetWindowText(h, "longer than four");                    /* the limit is for the user only */
    EQ(GetWindowTextLength(h), 16);
    S(h, EM_LIMITTEXT, 0, 0L);

    /* Clipboard. */
    S(h, EM_SETSEL, 0, MAKELONG(0, 6));
    S(h, WM_CUT, 0, 0L);
    GetWindowText(h, b, sizeof b);
    EQS(b, " than four");
    S(h, EM_SETSEL, 0, MAKELONG(10, 10));
    S(h, WM_PASTE, 0, 0L);
    GetWindowText(h, b, sizeof b);
    EQS(b, " than fourlonger");
    S(h, EM_SETSEL, 0, MAKELONG(0, 5));
    S(h, WM_COPY, 0, 0L);
    S(h, WM_CLEAR, 0, 0L);
    GetWindowText(h, b, sizeof b);
    EQS(b, " fourlonger");
    CHECK(S(h, WM_UNDO, 0, 0L));
    GetWindowText(h, b, sizeof b);
    EQS(b, " than fourlonger");
    CHECK(S(h, EM_SETREADONLY, TRUE, 0L));
    Char(h, 'x');
    EQ(GetWindowTextLength(h), 16);
    CHECK(GetWindowLong(h, GWL_STYLE) & ES_READONLY);
    EQ(S(h, EM_GETLINECOUNT, 0, 0L), 1L);
    DestroyWindow(h);

    h = Ctl("EDIT", "", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 100, 24);
    EQW(S(h, EM_GETPASSWORDCHAR, 0, 0L), '*');
    SetWindowText(h, "secret");
    GetWindowText(h, b, sizeof b);
    EQS(b, "secret");
    S(h, EM_SETPASSWORDCHAR, '#', 0L);
    EQW(S(h, EM_GETPASSWORDCHAR, 0, 0L), '#');
    DestroyWindow(h);
    h = Ctl("EDIT", "", ES_UPPERCASE | ES_AUTOHSCROLL, 100, 24);
    Char(h, 'a');
    Char(h, 0xE4);
    GetWindowText(h, b, sizeof b);
    EQS(b, "A\xC4");
    DestroyWindow(h);

    /* Several lines. */
    h = Ctl("EDIT", "one\r\ntwo two\r\n\r\nfour", ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL, 200, 100);
    EQ(S(h, EM_GETLINECOUNT, 0, 0L), 4L);
    EQ(S(h, EM_LINEINDEX, 0, 0L), 0L);
    EQ(S(h, EM_LINEINDEX, 1, 0L), 5L);
    EQ(S(h, EM_LINEINDEX, 2, 0L), 14L);
    EQ(S(h, EM_LINEINDEX, 3, 0L), 16L);
    EQ(S(h, EM_LINEINDEX, 4, 0L), -1L);
    EQ(S(h, EM_LINELENGTH, 0, 0L), 3L);
    EQ(S(h, EM_LINELENGTH, 6, 0L), 7L);                      /* asked by position */
    EQ(S(h, EM_LINELENGTH, 14, 0L), 0L);
    EQ(S(h, EM_LINEFROMCHAR, 0, 0L), 0L);
    EQ(S(h, EM_LINEFROMCHAR, 7, 0L), 1L);
    EQ(S(h, EM_LINEFROMCHAR, 17, 0L), 3L);
    *(WORD *)b = 100;
    l = ST(h, EM_GETLINE, 1, b);
    EQ(l, 7L);
    b[7] = 0;                                                /* it does not end the string itself */
    EQS(b, "two two");
    *(WORD *)b = 100;
    EQ(ST(h, EM_GETLINE, 9, b), 0L);
    S(h, EM_SETSEL, 0, MAKELONG(16, 16));
    EQ(S(h, EM_LINEINDEX, (WPARAM)-1, 0L), 16L);             /* the line of the caret */
    EQ(S(h, EM_LINEFROMCHAR, (WPARAM)-1, 0L), 3L);
    Key(h, VK_UP);
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(14, 14));
    Key(h, VK_UP);
    EQ(S(h, EM_GETSEL, 0, 0L), MAKELONG(5, 5));
    Char(h, '\r');
    EQ(S(h, EM_GETLINECOUNT, 0, 0L), 5L);
    EQ(GetWindowTextLength(h), 22);
    S(h, EM_UNDO, 0, 0L);
    EQ(S(h, EM_GETFIRSTVISIBLELINE, 0, 0L), 0L);
    SetWindowText(h, "1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9\r\n10\r\n11\r\n12\r\n13\r\n14\r\n15\r\n16\r\n17\r\n18\r\n19\r\n20");
    S(h, EM_LINESCROLL, 0, MAKELONG(3, 0));
    EQ(S(h, EM_GETFIRSTVISIBLELINE, 0, 0L), 3L);
    S(h, WM_VSCROLL, SB_LINEUP, 0L);
    EQ(S(h, EM_GETFIRSTVISIBLELINE, 0, 0L), 2L);
    hl = (HLOCAL)S(h, EM_GETHANDLE, 0, 0L);
    CHECK(hl != NULL);
    CHECK(LocalSize(hl) >= (UINT)GetWindowTextLength(h));
    CHECK(_fmemcmp((LPSTR)LocalLock(hl), "1\r\n2\r", 5) == 0);
    LocalUnlock(hl);
    S(h, EM_GETRECT, 0, (LPARAM)(LPRECT)&r);
    CHECK(r.right > 150 && r.left < 10);
    SetRect(&r, 10, 10, 110, 90);
    S(h, EM_SETRECT, 0, (LPARAM)(LPRECT)&r);
    S(h, EM_GETRECT, 0, (LPARAM)(LPRECT)&r);
    CHECK(r.left == 10 && r.top == 10 && r.right == 110);
    DestroyWindow(h);

    /* Wrapping without ES_AUTOHSCROLL. */
    h = Ctl("EDIT", "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj", ES_MULTILINE, 80, 100);
    CHECK(S(h, EM_GETLINECOUNT, 0, 0L) > 3L);
    EQ(GetWindowTextLength(h), 49);                          /* soft breaks are not part of the text */
    CHECK(S(h, EM_LINEINDEX, 1, 0L) % 5 == 0);               /* lines break between words */
    S(h, EM_FMTLINES, TRUE, 0L);
    CHECK(GetWindowTextLength(h) > 49);                      /* now with CR CR LF */
    S(h, EM_FMTLINES, FALSE, 0L);
    EQ(GetWindowTextLength(h), 49);
    DestroyWindow(h);
    DestroyWindow(hPar);
}

/* ---- owner-drawn controls ------------------------------------------------------------------------------------ */
void TestOwnerDraw(void)
{
    HWND h;

    Parent();
    nMeasure = nDraw = nDelete = nCompare = 0;
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_SORT, 120, 100);
    EQ(nMeasure, 1);                                         /* once, while it is created */
    CHECK(miLast.CtlType == ODT_LISTBOX && miLast.CtlID == 100);
    EQ(S(h, LB_GETITEMHEIGHT, 0, 0L), 20 + miLast.itemID % 5);
    S(h, LB_ADDSTRING, 0, 30L);
    EQ(S(h, LB_ADDSTRING, 0, 10L), 0);
    EQ(S(h, LB_ADDSTRING, 0, 20L), 1);
    CHECK(nCompare >= 2);
    EQ(S(h, LB_GETITEMDATA, 1, 0L), 20L);
    nDraw = 0;
    InvalidateRect(h, NULL, TRUE);
    UpdateWindow(h);
    EQ(nDraw, 3);
    CHECK(diLast.CtlType == ODT_LISTBOX && diLast.hwndItem == h && diLast.CtlID == 100 && diLast.itemID == 2);
    CHECK(diLast.itemData == 30L && diLast.itemAction == ODA_DRAWENTIRE && diLast.itemState == 0);
    CHECK(diLast.hDC != NULL && diLast.rcItem.top == 2 * (int)S(h, LB_GETITEMHEIGHT, 0, 0L));
    nDraw = 0;
    S(h, LB_SETCURSEL, 1, 0L);
    CHECK(nDraw >= 1);
    CHECK((diLast.itemAction & ODA_SELECT) && (diLast.itemState & ODS_SELECTED) && diLast.itemID == 1);
    S(h, LB_DELETESTRING, 0, 0L);
    CHECK(nDelete == 1 && dwDeleted == 10L);
    DestroyWindow(h);
    EQ(nDelete, 3);

    nMeasure = 0;
    h = Ctl("LISTBOX", "", LBS_NOTIFY | LBS_OWNERDRAWVARIABLE, 120, 100);
    EQ(nMeasure, 0);                                         /* here for every item when it is added */
    S(h, LB_ADDSTRING, 0, 1L);
    S(h, LB_ADDSTRING, 0, 2L);
    S(h, LB_ADDSTRING, 0, 3L);
    EQ(nMeasure, 3);
    EQ(S(h, LB_GETITEMHEIGHT, 1, 0L), 21);
    CHECK(S(h, LB_SETITEMHEIGHT, 1, 33L) != LB_ERR);
    EQ(S(h, LB_GETITEMHEIGHT, 1, 0L), 33);
    DestroyWindow(h);

    nDraw = nMeasure = 0;
    h = Ctl("BUTTON", "x", BS_OWNERDRAW, 60, 20);
    CHECK(nDraw >= 1);                                       /* whether buttons ask for a size is not known */
    CHECK(diLast.CtlType == ODT_BUTTON && diLast.CtlID == 100 && diLast.hwndItem == h);
    EQR(diLast.rcItem, 0, 0, 60, 20);
    nDraw = 0;
    S(h, BM_SETSTATE, 1, 0L);
    CHECK(nDraw >= 1 && (diLast.itemState & ODS_SELECTED));
    EnableWindow(h, FALSE);
    UpdateWindow(h);
    CHECK(diLast.itemState & ODS_DISABLED);
    DestroyWindow(h);
    DestroyWindow(hPar);
}

/* ---- MDI ----------------------------------------------------------------------------------------------------------- */
static HWND hClient;
static char szMdi[600];
LRESULT CALLBACK _export FrameProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefFrameProc(h, hClient, msg, wp, lp);
}
LRESULT CALLBACK _export ChildProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_MDIACTIVATE && lstrlen(szMdi) < 500)
        wsprintf(szMdi + lstrlen(szMdi), "%d%c ", GetWindowWord(h, GWW_ID) - 1000, wp ? '+' : '-');
    return DefMDIChildProc(h, msg, wp, lp);
}

static HWND NewChild(char *title, DWORD style)
{
    MDICREATESTRUCT m;
    m.szClass = "ConformChild";
    m.szTitle = title;
    m.hOwner = ghInst;
    m.x = m.y = m.cx = m.cy = CW_USEDEFAULT;
    m.style = style;
    m.lParam = 0L;
    return (HWND)LOWORD(SendMessage(hClient, WM_MDICREATE, 0, (LPARAM)(LPMDICREATESTRUCT)&m));
}

void TestMdi(void)
{
    WNDCLASS wc;
    CLIENTCREATESTRUCT cc;
    HWND f, a, c, d;
    HMENU bar, win;
    RECT r, r2;
    LONG l;

    _fmemset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = FrameProc;
    wc.hInstance = ghInst;
    wc.lpszClassName = "ConformFrame";
    RegisterClass(&wc);
    wc.lpfnWndProc = ChildProc;
    wc.lpszClassName = "ConformChild";
    RegisterClass(&wc);
    bar = CreateMenu();
    win = CreatePopupMenu();
    AppendMenu(win, MF_STRING, 10, "&Tile");
    AppendMenu(bar, MF_POPUP, (UINT)win, "&Window");
    hClient = NULL;
    f = CreateWindow("ConformFrame", "Frame", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 60, 60, 500, 400, NULL, bar, ghInst, NULL);
    cc.hWindowMenu = win;
    cc.idFirstChild = 1000;
    hClient = CreateWindow("MDICLIENT", NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, f, (HMENU)1, ghInst, (LPVOID)&cc);
    CHECK(hClient != NULL);
    ShowWindow(f, SW_SHOWNORMAL);
    Pump();
    GetClientRect(f, &r);
    GetWindowRect(hClient, &r2);
    EQ(r2.right - r2.left, r.right);                         /* DefFrameProc sizes it with the frame */
    EQ(SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L), 0L);

    szMdi[0] = 0;
    a = NewChild("Alpha", 0L);
    CHECK(a != NULL);
    EQS(szMdi, "0+ ");
    EQ(GetWindowWord(a, GWW_ID), 1000);
    EQW(LOWORD(SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L)), a);
    CHECK((GetWindowLong(a, GWL_STYLE) & (WS_CHILD | WS_CAPTION | WS_VISIBLE)) == (WS_CHILD | WS_CAPTION | WS_VISIBLE));
    szMdi[0] = 0;
    c = NewChild("Beta", 0L);
    EQS(szMdi, "0- 1+ ");
    d = NewChild("Gamma", 0L);
    CHECK(GetTopWindow(hClient) == d);
    CHECK(GetParent(d) == hClient);

    /* The window menu lists them behind a separator. */
    EQ(GetMenuItemCount(win), 5);
    GetMenuString(win, 1002, b, sizeof b, MF_BYCOMMAND);
    EQS(b, "&3 Gamma");
    CHECK(GetMenuState(win, 1002, MF_BYCOMMAND) & MF_CHECKED);
    SetWindowText(d, "Delta");
    /* When the menu learns the new title is not known (at the latest when it opens). */

    szMdi[0] = 0;
    SendMessage(hClient, WM_MDIACTIVATE, (WPARAM)a, 0L);
    EQS(szMdi, "2- 0+ ");
    CHECK(GetTopWindow(hClient) == a);
    CHECK(GetFocus() == a);
    SendMessage(f, WM_COMMAND, 1001, 0L);                    /* the menu item activates the child */
    EQW(LOWORD(SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L)), c);
    SendMessage(hClient, WM_MDINEXT, 0, 0L);
    CHECK((HWND)LOWORD(SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L)) != c);

    SendMessage(hClient, WM_MDICASCADE, 0, 0L);
    GetWindowRect(a, &r);
    GetWindowRect(c, &r2);
    CHECK(r.left != r2.left && r.top != r2.top && r.right - r.left == r2.right - r2.left);
    SendMessage(hClient, WM_MDITILE, 0, 0L);
    GetWindowRect(a, &r);
    GetWindowRect(c, &r2);
    CHECK(!IntersectRect(&r, &r, &r2));

    SendMessage(hClient, WM_MDIACTIVATE, (WPARAM)a, 0L);
    SendMessage(hClient, WM_MDIMAXIMIZE, (WPARAM)a, 0L);
    CHECK(IsZoomed(a));
    l = SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L);
    CHECK((HWND)LOWORD(l) == a && HIWORD(l) == 1);
    GetWindowText(f, b, sizeof b);
    EQS(b, "Frame - [Alpha]");
    SendMessage(hClient, WM_MDIRESTORE, (WPARAM)a, 0L);
    CHECK(!IsZoomed(a));
    GetWindowText(f, b, sizeof b);
    EQS(b, "Frame");
    ShowWindow(a, SW_MINIMIZE);
    CHECK(IsIconic(a));
    SendMessage(hClient, WM_MDIRESTORE, (WPARAM)a, 0L);
    CHECK(!IsIconic(a));

    szMdi[0] = 0;
    SendMessage(hClient, WM_MDIDESTROY, (WPARAM)a, 0L);
    CHECK(!IsWindow(a));
    CHECK(_fstrstr(szMdi, "+ ") != NULL);                    /* another one takes over */
    EQ(GetMenuItemCount(win), 4);
    SendMessage(c, WM_CLOSE, 0, 0L);
    CHECK(!IsWindow(c));
    SendMessage(hClient, WM_MDIDESTROY, (WPARAM)d, 0L);
    EQ(GetMenuItemCount(win), 1);                            /* the separator went, too */
    EQ(SendMessage(hClient, WM_MDIGETACTIVE, 0, 0L), 0L);
    DestroyWindow(f);
}
