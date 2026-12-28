// MacWin3 - Win16 interface constants as typed C++ values.
//
// Generated table: names and values of the public 16-bit Windows 3.1 interface. Everything is a
// constexpr in namespace win16, so it can be included next to Cocoa without macro clashes.
//
//  * uint16_t is used for whatever travels in a WORD, UINT, int or handle; uint32_t for styles,
//    raster operations, DWORD flags and 32-bit message results.
//  * Negative 16-bit values are stored as their bit pattern (GWL_WNDPROC is 0xFFFC). Compare them
//    with a uint16_t, or cast to int16_t first.
//  * Integer resource names (IDC_, IDI_, RT_) are the plain ordinal, not a far pointer.
//  * "undocumented" marks values that are not part of the public SDK.
//  * TRUE, FALSE, NULL and SEEK_SET/CUR/END are left out: the host headers define them as macros,
//    with the same values.
//  * Structure layouts and message packings are described in docs/STRUCTS.md.
#pragma once
#include <cstdint>

namespace win16 {

// ========================================================================================
// Messages
// ========================================================================================

// Window messages, general and undocumented. wParam is 16 bits, lParam 32; packings that differ
// from Win32 are in docs/STRUCTS.md.
constexpr uint16_t WM_NULL                    = 0x0000;
constexpr uint16_t WM_CREATE                  = 0x0001;
constexpr uint16_t WM_DESTROY                 = 0x0002;
constexpr uint16_t WM_MOVE                    = 0x0003;
constexpr uint16_t WM_SIZEWAIT                = 0x0004;  // undocumented
constexpr uint16_t WM_SIZE                    = 0x0005;
constexpr uint16_t WM_ACTIVATE                = 0x0006;
constexpr uint16_t WM_SETFOCUS                = 0x0007;
constexpr uint16_t WM_KILLFOCUS               = 0x0008;
constexpr uint16_t WM_SETVISIBLE              = 0x0009;  // undocumented
constexpr uint16_t WM_ENABLE                  = 0x000A;
constexpr uint16_t WM_SETREDRAW               = 0x000B;
constexpr uint16_t WM_SETTEXT                 = 0x000C;
constexpr uint16_t WM_GETTEXT                 = 0x000D;
constexpr uint16_t WM_GETTEXTLENGTH           = 0x000E;
constexpr uint16_t WM_PAINT                   = 0x000F;
constexpr uint16_t WM_CLOSE                   = 0x0010;
constexpr uint16_t WM_QUERYENDSESSION         = 0x0011;
constexpr uint16_t WM_QUIT                    = 0x0012;
constexpr uint16_t WM_QUERYOPEN               = 0x0013;
constexpr uint16_t WM_ERASEBKGND              = 0x0014;
constexpr uint16_t WM_SYSCOLORCHANGE          = 0x0015;
constexpr uint16_t WM_ENDSESSION              = 0x0016;
constexpr uint16_t WM_SYSTEMERROR             = 0x0017;
constexpr uint16_t WM_SHOWWINDOW              = 0x0018;
constexpr uint16_t WM_CTLCOLOR                = 0x0019;
constexpr uint16_t WM_WININICHANGE            = 0x001A;
constexpr uint16_t WM_DEVMODECHANGE           = 0x001B;
constexpr uint16_t WM_ACTIVATEAPP             = 0x001C;
constexpr uint16_t WM_FONTCHANGE              = 0x001D;
constexpr uint16_t WM_TIMECHANGE              = 0x001E;
constexpr uint16_t WM_CANCELMODE              = 0x001F;
constexpr uint16_t WM_SETCURSOR               = 0x0020;
constexpr uint16_t WM_MOUSEACTIVATE           = 0x0021;
constexpr uint16_t WM_CHILDACTIVATE           = 0x0022;
constexpr uint16_t WM_QUEUESYNC               = 0x0023;
constexpr uint16_t WM_GETMINMAXINFO           = 0x0024;
constexpr uint16_t WM_PAINTICON               = 0x0026;  // undocumented
constexpr uint16_t WM_ICONERASEBKGND          = 0x0027;
constexpr uint16_t WM_NEXTDLGCTL              = 0x0028;
constexpr uint16_t WM_ALTTABACTIVE            = 0x0029;  // undocumented
constexpr uint16_t WM_SPOOLERSTATUS           = 0x002A;
constexpr uint16_t WM_DRAWITEM                = 0x002B;
constexpr uint16_t WM_MEASUREITEM             = 0x002C;
constexpr uint16_t WM_DELETEITEM              = 0x002D;
constexpr uint16_t WM_VKEYTOITEM              = 0x002E;
constexpr uint16_t WM_CHARTOITEM              = 0x002F;
constexpr uint16_t WM_SETFONT                 = 0x0030;
constexpr uint16_t WM_GETFONT                 = 0x0031;
constexpr uint16_t WM_SETHOTKEY               = 0x0032;  // undocumented
constexpr uint16_t WM_GETHOTKEY               = 0x0033;  // undocumented
constexpr uint16_t WM_FILESYSCHANGE           = 0x0034;  // undocumented
constexpr uint16_t WM_ISACTIVEICON            = 0x0035;  // undocumented
constexpr uint16_t WM_UNUSED0036              = 0x0036;  // undocumented
constexpr uint16_t WM_QUERYDRAGICON           = 0x0037;
constexpr uint16_t WM_COMPAREITEM             = 0x0039;
constexpr uint16_t WM_TESTING                 = 0x0040;  // undocumented
constexpr uint16_t WM_COMPACTING              = 0x0041;
constexpr uint16_t WM_COMMNOTIFY              = 0x0044;
constexpr uint16_t WM_WINDOWPOSCHANGING       = 0x0046;
constexpr uint16_t WM_WINDOWPOSCHANGED        = 0x0047;
constexpr uint16_t WM_POWER                   = 0x0048;
constexpr uint16_t WM_NCCREATE                = 0x0081;
constexpr uint16_t WM_NCDESTROY               = 0x0082;
constexpr uint16_t WM_NCCALCSIZE              = 0x0083;
constexpr uint16_t WM_NCHITTEST               = 0x0084;
constexpr uint16_t WM_NCPAINT                 = 0x0085;
constexpr uint16_t WM_NCACTIVATE              = 0x0086;
constexpr uint16_t WM_GETDLGCODE              = 0x0087;
constexpr uint16_t WM_SYNCPAINT               = 0x0088;  // undocumented
constexpr uint16_t WM_SYNCTASK                = 0x0089;  // undocumented
constexpr uint16_t WM_NCMOUSEMOVE             = 0x00A0;
constexpr uint16_t WM_NCLBUTTONDOWN           = 0x00A1;
constexpr uint16_t WM_NCLBUTTONUP             = 0x00A2;
constexpr uint16_t WM_NCLBUTTONDBLCLK         = 0x00A3;
constexpr uint16_t WM_NCRBUTTONDOWN           = 0x00A4;
constexpr uint16_t WM_NCRBUTTONUP             = 0x00A5;
constexpr uint16_t WM_NCRBUTTONDBLCLK         = 0x00A6;
constexpr uint16_t WM_NCMBUTTONDOWN           = 0x00A7;
constexpr uint16_t WM_NCMBUTTONUP             = 0x00A8;
constexpr uint16_t WM_NCMBUTTONDBLCLK         = 0x00A9;
constexpr uint16_t WM_KEYDOWN                 = 0x0100;
constexpr uint16_t WM_KEYFIRST                = 0x0100;
constexpr uint16_t WM_KEYUP                   = 0x0101;
constexpr uint16_t WM_CHAR                    = 0x0102;
constexpr uint16_t WM_DEADCHAR                = 0x0103;
constexpr uint16_t WM_SYSKEYDOWN              = 0x0104;
constexpr uint16_t WM_SYSKEYUP                = 0x0105;
constexpr uint16_t WM_SYSCHAR                 = 0x0106;
constexpr uint16_t WM_SYSDEADCHAR             = 0x0107;
constexpr uint16_t WM_YOMICHAR                = 0x0108;  // undocumented
constexpr uint16_t WM_KEYLAST                 = 0x0108;
constexpr uint16_t WM_CONVERTREQUEST          = 0x010A;  // undocumented
constexpr uint16_t WM_CONVERTRESULT           = 0x010B;  // undocumented
constexpr uint16_t WM_INTERIM                 = 0x010C;  // undocumented
constexpr uint16_t WM_INITDIALOG              = 0x0110;
constexpr uint16_t WM_COMMAND                 = 0x0111;
constexpr uint16_t WM_SYSCOMMAND              = 0x0112;
constexpr uint16_t WM_TIMER                   = 0x0113;
constexpr uint16_t WM_HSCROLL                 = 0x0114;
constexpr uint16_t WM_VSCROLL                 = 0x0115;
constexpr uint16_t WM_INITMENU                = 0x0116;
constexpr uint16_t WM_INITMENUPOPUP           = 0x0117;
constexpr uint16_t WM_SYSTIMER                = 0x0118;  // undocumented
constexpr uint16_t WM_MENUSELECT              = 0x011F;
constexpr uint16_t WM_MENUCHAR                = 0x0120;
constexpr uint16_t WM_ENTERIDLE               = 0x0121;
constexpr uint16_t WM_LBTRACKPOINT            = 0x0131;  // undocumented
constexpr uint16_t WM_MOUSEMOVE               = 0x0200;
constexpr uint16_t WM_MOUSEFIRST              = 0x0200;
constexpr uint16_t WM_LBUTTONDOWN             = 0x0201;
constexpr uint16_t WM_LBUTTONUP               = 0x0202;
constexpr uint16_t WM_LBUTTONDBLCLK           = 0x0203;
constexpr uint16_t WM_RBUTTONDOWN             = 0x0204;
constexpr uint16_t WM_RBUTTONUP               = 0x0205;
constexpr uint16_t WM_RBUTTONDBLCLK           = 0x0206;
constexpr uint16_t WM_MBUTTONDOWN             = 0x0207;
constexpr uint16_t WM_MBUTTONUP               = 0x0208;
constexpr uint16_t WM_MBUTTONDBLCLK           = 0x0209;
constexpr uint16_t WM_MOUSELAST               = 0x0209;
constexpr uint16_t WM_PARENTNOTIFY            = 0x0210;
constexpr uint16_t WM_ENTERMENULOOP           = 0x0211;  // undocumented
constexpr uint16_t WM_EXITMENULOOP            = 0x0212;  // undocumented
constexpr uint16_t WM_NEXTMENU                = 0x0213;  // undocumented
constexpr uint16_t WM_MDICREATE               = 0x0220;
constexpr uint16_t WM_MDIDESTROY              = 0x0221;
constexpr uint16_t WM_MDIACTIVATE             = 0x0222;
constexpr uint16_t WM_MDIRESTORE              = 0x0223;
constexpr uint16_t WM_MDINEXT                 = 0x0224;
constexpr uint16_t WM_MDIMAXIMIZE             = 0x0225;
constexpr uint16_t WM_MDITILE                 = 0x0226;
constexpr uint16_t WM_MDICASCADE              = 0x0227;
constexpr uint16_t WM_MDIICONARRANGE          = 0x0228;
constexpr uint16_t WM_MDIGETACTIVE            = 0x0229;
constexpr uint16_t WM_DROPOBJECT              = 0x022A;  // undocumented
constexpr uint16_t WM_QUERYDROPOBJECT         = 0x022B;  // undocumented
constexpr uint16_t WM_BEGINDRAG               = 0x022C;  // undocumented
constexpr uint16_t WM_DRAGLOOP                = 0x022D;  // undocumented
constexpr uint16_t WM_DRAGSELECT              = 0x022E;  // undocumented
constexpr uint16_t WM_DRAGMOVE                = 0x022F;  // undocumented
constexpr uint16_t WM_MDISETMENU              = 0x0230;
constexpr uint16_t WM_ENTERSIZEMOVE           = 0x0231;  // undocumented
constexpr uint16_t WM_EXITSIZEMOVE            = 0x0232;  // undocumented
constexpr uint16_t WM_DROPFILES               = 0x0233;
constexpr uint16_t WM_KANJIFIRST              = 0x0280;  // undocumented
constexpr uint16_t WM_HANGEULFIRST            = 0x0280;  // undocumented
constexpr uint16_t WM_KANJILAST               = 0x029F;  // undocumented
constexpr uint16_t WM_HANGEULLAST             = 0x029F;  // undocumented
constexpr uint16_t WM_CUT                     = 0x0300;
constexpr uint16_t WM_COPY                    = 0x0301;
constexpr uint16_t WM_PASTE                   = 0x0302;
constexpr uint16_t WM_CLEAR                   = 0x0303;
constexpr uint16_t WM_UNDO                    = 0x0304;
constexpr uint16_t WM_RENDERFORMAT            = 0x0305;
constexpr uint16_t WM_RENDERALLFORMATS        = 0x0306;
constexpr uint16_t WM_DESTROYCLIPBOARD        = 0x0307;
constexpr uint16_t WM_DRAWCLIPBOARD           = 0x0308;
constexpr uint16_t WM_PAINTCLIPBOARD          = 0x0309;
constexpr uint16_t WM_VSCROLLCLIPBOARD        = 0x030A;
constexpr uint16_t WM_SIZECLIPBOARD           = 0x030B;
constexpr uint16_t WM_ASKCBFORMATNAME         = 0x030C;
constexpr uint16_t WM_CHANGECBCHAIN           = 0x030D;
constexpr uint16_t WM_HSCROLLCLIPBOARD        = 0x030E;
constexpr uint16_t WM_QUERYNEWPALETTE         = 0x030F;
constexpr uint16_t WM_PALETTEISCHANGING       = 0x0310;
constexpr uint16_t WM_PALETTEGONNACHANGE      = 0x0310;  // undocumented
constexpr uint16_t WM_PALETTECHANGED          = 0x0311;
constexpr uint16_t WM_CHANGEPALETTE           = 0x0311;  // undocumented
constexpr uint16_t WM_PENWINFIRST             = 0x0380;
constexpr uint16_t WM_PENWINLAST              = 0x038F;
constexpr uint16_t WM_COALESCE_FIRST          = 0x0390;
constexpr uint16_t WM_INTERNAL_COALESCE_FIRST = 0x0390;  // undocumented
constexpr uint16_t WM_COALESCE_LAST           = 0x039F;
constexpr uint16_t WM_MM_RESERVED_FIRST       = 0x03A0;  // undocumented
constexpr uint16_t WM_INTERNAL_COALESCE_LAST  = 0x03B0;  // undocumented
constexpr uint16_t WM_MM_RESERVED_LAST        = 0x03DF;  // undocumented
constexpr uint16_t WM_INTERNAL_DDE_FIRST      = 0x03E0;  // undocumented
constexpr uint16_t WM_INTERNAL_DDE_LAST       = 0x03EF;  // undocumented
constexpr uint16_t WM_CBT_RESERVED_FIRST      = 0x03F0;  // undocumented
constexpr uint16_t WM_CBT_RESERVED_LAST       = 0x03FF;  // undocumented
constexpr uint16_t WM_USER                    = 0x0400;

// DDE messages
constexpr uint16_t WM_DDE_FIRST     = 0x03E0;
constexpr uint16_t WM_DDE_INITIATE  = 0x03E0;
constexpr uint16_t WM_DDE_TERMINATE = 0x03E1;
constexpr uint16_t WM_DDE_ADVISE    = 0x03E2;
constexpr uint16_t WM_DDE_UNADVISE  = 0x03E3;
constexpr uint16_t WM_DDE_ACK       = 0x03E4;
constexpr uint16_t WM_DDE_DATA      = 0x03E5;
constexpr uint16_t WM_DDE_REQUEST   = 0x03E6;
constexpr uint16_t WM_DDE_POKE      = 0x03E7;
constexpr uint16_t WM_DDE_EXECUTE   = 0x03E8;
constexpr uint16_t WM_DDE_LAST      = 0x03E8;

// Multimedia window messages
constexpr uint16_t MM_JOY1MOVE         = 0x03A0;
constexpr uint16_t MM_JOY2MOVE         = 0x03A1;
constexpr uint16_t MM_JOY1ZMOVE        = 0x03A2;
constexpr uint16_t MM_JOY2ZMOVE        = 0x03A3;
constexpr uint16_t MM_JOY1BUTTONDOWN   = 0x03B5;
constexpr uint16_t MM_JOY2BUTTONDOWN   = 0x03B6;
constexpr uint16_t MM_JOY1BUTTONUP     = 0x03B7;
constexpr uint16_t MM_JOY2BUTTONUP     = 0x03B8;
constexpr uint16_t MM_MCINOTIFY        = 0x03B9;
constexpr uint16_t MM_WOM_OPEN         = 0x03BB;
constexpr uint16_t MM_WOM_CLOSE        = 0x03BC;
constexpr uint16_t MM_WOM_DONE         = 0x03BD;
constexpr uint16_t MM_WIM_OPEN         = 0x03BE;
constexpr uint16_t MM_WIM_CLOSE        = 0x03BF;
constexpr uint16_t MM_WIM_DATA         = 0x03C0;
constexpr uint16_t MM_MIM_OPEN         = 0x03C1;
constexpr uint16_t MM_MIM_CLOSE        = 0x03C2;
constexpr uint16_t MM_MIM_DATA         = 0x03C3;
constexpr uint16_t MM_MIM_LONGDATA     = 0x03C4;
constexpr uint16_t MM_MIM_ERROR        = 0x03C5;
constexpr uint16_t MM_MIM_LONGERROR    = 0x03C6;
constexpr uint16_t MM_MOM_OPEN         = 0x03C7;
constexpr uint16_t MM_MOM_CLOSE        = 0x03C8;
constexpr uint16_t MM_MOM_DONE         = 0x03C9;
constexpr uint16_t MM_MCISYSTEM_STRING = 0x03CA;  // undocumented

// Other message numbers
constexpr uint16_t WM_CHOOSEFONT_GETLOGFONT = 0x0401;
constexpr uint16_t WM_CPL_LAUNCH            = 0x07E8;
constexpr uint16_t WM_CPL_LAUNCHED          = 0x07E9;

// WM_ACTIVATE state (wParam)
constexpr uint16_t WA_INACTIVE    = 0x0000;
constexpr uint16_t WA_ACTIVE      = 0x0001;
constexpr uint16_t WA_CLICKACTIVE = 0x0002;

// WM_MOUSEACTIVATE results
constexpr uint16_t MA_ACTIVATE         = 0x0001;
constexpr uint16_t MA_ACTIVATEANDEAT   = 0x0002;
constexpr uint16_t MA_NOACTIVATE       = 0x0003;
constexpr uint16_t MA_NOACTIVATEANDEAT = 0x0004;

// WM_SIZE type (wParam)
constexpr uint16_t SIZE_RESTORED  = 0x0000;
constexpr uint16_t SIZENORMAL     = 0x0000;
constexpr uint16_t SIZE_MINIMIZED = 0x0001;
constexpr uint16_t SIZEICONIC     = 0x0001;
constexpr uint16_t SIZE_MAXIMIZED = 0x0002;
constexpr uint16_t SIZEFULLSCREEN = 0x0002;
constexpr uint16_t SIZE_MAXSHOW   = 0x0003;
constexpr uint16_t SIZEZOOMSHOW   = 0x0003;
constexpr uint16_t SIZE_MAXHIDE   = 0x0004;
constexpr uint16_t SIZEZOOMHIDE   = 0x0004;
constexpr uint16_t SIZEPALETTE    = 0x0068;

// WM_SHOWWINDOW status (LOWORD lParam)
constexpr uint16_t SW_PARENTCLOSING  = 0x0001;
constexpr uint16_t SW_OTHERMAXIMIZED = 0x0002;
constexpr uint16_t SW_OTHERZOOM      = 0x0002;
constexpr uint16_t SW_PARENTOPENING  = 0x0003;
constexpr uint16_t SW_OTHERRESTORED  = 0x0004;
constexpr uint16_t SW_OTHERUNZOOM    = 0x0004;

// WM_POWER events and result. PWR_FAIL is a message result, so it is kept as a 32-bit -1.
constexpr uint16_t PWR_OK             = 0x0001;
constexpr uint16_t PWR_SUSPENDREQUEST = 0x0001;
constexpr uint16_t PWR_SUSPENDRESUME  = 0x0002;
constexpr uint16_t PWR_CRITICALRESUME = 0x0003;
constexpr uint32_t PWR_FAIL           = 0xFFFFFFFF;

// WM_NCHITTEST codes. 16-bit patterns: HTERROR is -2, HTTRANSPARENT is -1. A window procedure
// returns them sign-extended in DX:AX.
constexpr uint16_t HTNOWHERE     = 0x0000;
constexpr uint16_t HTCLIENT      = 0x0001;
constexpr uint16_t HTCAPTION     = 0x0002;
constexpr uint16_t HTSYSMENU     = 0x0003;
constexpr uint16_t HTSIZE        = 0x0004;
constexpr uint16_t HTGROWBOX     = 0x0004;
constexpr uint16_t HTMENU        = 0x0005;
constexpr uint16_t HTHSCROLL     = 0x0006;
constexpr uint16_t HTVSCROLL     = 0x0007;
constexpr uint16_t HTMINBUTTON   = 0x0008;
constexpr uint16_t HTREDUCE      = 0x0008;
constexpr uint16_t HTMAXBUTTON   = 0x0009;
constexpr uint16_t HTZOOM        = 0x0009;
constexpr uint16_t HTLEFT        = 0x000A;
constexpr uint16_t HTSIZEFIRST   = 0x000A;  // undocumented
constexpr uint16_t HTRIGHT       = 0x000B;
constexpr uint16_t HTTOP         = 0x000C;
constexpr uint16_t HTTOPLEFT     = 0x000D;
constexpr uint16_t HTTOPRIGHT    = 0x000E;
constexpr uint16_t HTBOTTOM      = 0x000F;
constexpr uint16_t HTBOTTOMLEFT  = 0x0010;
constexpr uint16_t HTBOTTOMRIGHT = 0x0011;
constexpr uint16_t HTSIZELAST    = 0x0011;  // undocumented
constexpr uint16_t HTBORDER      = 0x0012;
constexpr uint16_t HTERROR       = 0xFFFE;
constexpr uint16_t HTTRANSPARENT = 0xFFFF;

// WM_NCCALCSIZE results
constexpr uint16_t WVR_ALIGNTOP    = 0x0010;
constexpr uint16_t WVR_MINVALID    = 0x0010;  // undocumented
constexpr uint16_t WVR_ALIGNLEFT   = 0x0020;
constexpr uint16_t WVR_ALIGNBOTTOM = 0x0040;
constexpr uint16_t WVR_ALIGNRIGHT  = 0x0080;
constexpr uint16_t WVR_HREDRAW     = 0x0100;
constexpr uint16_t WVR_VREDRAW     = 0x0200;
constexpr uint16_t WVR_REDRAW      = 0x0300;
constexpr uint16_t WVR_VALIDRECTS  = 0x0400;
constexpr uint16_t WVR_MAXVALID    = 0x0400;  // undocumented

// WM_CTLCOLOR control type (HIWORD lParam)
constexpr uint16_t CTLCOLOR_MSGBOX    = 0x0000;
constexpr uint16_t CTLCOLOR_EDIT      = 0x0001;
constexpr uint16_t CTLCOLOR_LISTBOX   = 0x0002;
constexpr uint16_t CTLCOLOR_BTN       = 0x0003;
constexpr uint16_t CTLCOLOR_DLG       = 0x0004;
constexpr uint16_t CTLCOLOR_SCROLLBAR = 0x0005;
constexpr uint16_t CTLCOLOR_STATIC    = 0x0006;
constexpr uint16_t CTLCOLOR_MAX       = 0x0008;  // undocumented

// WM_GETDLGCODE results
constexpr uint16_t DLGC_WANTARROWS      = 0x0001;
constexpr uint16_t DLGC_WANTTAB         = 0x0002;
constexpr uint16_t DLGC_WANTALLKEYS     = 0x0004;
constexpr uint16_t DLGC_WANTMESSAGE     = 0x0004;
constexpr uint16_t DLGC_HASSETSEL       = 0x0008;
constexpr uint16_t DLGC_DEFPUSHBUTTON   = 0x0010;
constexpr uint16_t DLGC_UNDEFPUSHBUTTON = 0x0020;
constexpr uint16_t DLGC_RADIOBUTTON     = 0x0040;
constexpr uint16_t DLGC_WANTCHARS       = 0x0080;
constexpr uint16_t DLGC_STATIC          = 0x0100;
constexpr uint16_t DLGC_BUTTON          = 0x2000;

// Mouse key state (wParam)
constexpr uint16_t MK_LBUTTON = 0x0001;
constexpr uint16_t MK_RBUTTON = 0x0002;
constexpr uint16_t MK_SHIFT   = 0x0004;
constexpr uint16_t MK_CONTROL = 0x0008;
constexpr uint16_t MK_MBUTTON = 0x0010;

// Keystroke flags (HIWORD lParam)
constexpr uint16_t KF_EXTENDED = 0x0100;
constexpr uint16_t KF_DLGMODE  = 0x0800;
constexpr uint16_t KF_MENUMODE = 0x1000;
constexpr uint16_t KF_ALTDOWN  = 0x2000;
constexpr uint16_t KF_REPEAT   = 0x4000;
constexpr uint16_t KF_UP       = 0x8000;

// WM_MDITILE flags and MDI client styles
constexpr uint16_t MDITILE_VERTICAL     = 0x0000;
constexpr uint16_t MDIS_ALLCHILDSTYLES  = 0x0001;
constexpr uint16_t MDITILE_HORIZONTAL   = 0x0001;
constexpr uint16_t MDITILE_SKIPDISABLED = 0x0002;

// PeekMessage and queue status
constexpr uint16_t PM_NOREMOVE    = 0x0000;
constexpr uint16_t PM_REMOVE      = 0x0001;
constexpr uint16_t QS_KEY         = 0x0001;
constexpr uint16_t PM_NOYIELD     = 0x0002;
constexpr uint16_t QS_MOUSEMOVE   = 0x0002;
constexpr uint16_t PM_VALID       = 0x0003;  // undocumented
constexpr uint16_t QS_MOUSEBUTTON = 0x0004;
constexpr uint16_t QS_MOUSE       = 0x0006;
constexpr uint16_t QS_POSTMESSAGE = 0x0008;
constexpr uint16_t QS_TIMER       = 0x0010;
constexpr uint16_t QS_PAINT       = 0x0020;
constexpr uint16_t QS_SENDMESSAGE = 0x0040;
constexpr uint16_t QS_ALLINPUT    = 0x007F;
constexpr uint16_t QS_VALID       = 0x007F;  // undocumented

// ========================================================================================
// Windows
// ========================================================================================

// Special window handles
constexpr uint16_t HWND_DESKTOP    = 0x0000;
constexpr uint16_t HWND_TOP        = 0x0000;
constexpr uint16_t HWND_BOTTOM     = 0x0001;
constexpr uint16_t HWND_NOTOPMOST  = 0xFFFE;
constexpr uint16_t HWND_BROADCAST  = 0xFFFF;
constexpr uint16_t HWND_TOPMOST    = 0xFFFF;
constexpr uint16_t HWND_GROUPTOTOP = 0xFFFF;  // undocumented

// Window styles
constexpr uint32_t WS_OVERLAPPED       = 0x00000000;
constexpr uint32_t WS_TILED            = 0x00000000;
constexpr uint32_t WS_MAXIMIZEBOX      = 0x00010000;
constexpr uint32_t WS_TABSTOP          = 0x00010000;
constexpr uint32_t WS_MINIMIZEBOX      = 0x00020000;
constexpr uint32_t WS_GROUP            = 0x00020000;
constexpr uint32_t WS_THICKFRAME       = 0x00040000;
constexpr uint32_t WS_SIZEBOX          = 0x00040000;
constexpr uint32_t WS_SYSMENU          = 0x00080000;
constexpr uint32_t WS_HSCROLL          = 0x00100000;
constexpr uint32_t WS_VSCROLL          = 0x00200000;
constexpr uint32_t WS_DLGFRAME         = 0x00400000;
constexpr uint32_t WS_BORDER           = 0x00800000;
constexpr uint32_t WS_CAPTION          = 0x00C00000;
constexpr uint32_t WS_OVERLAPPEDWINDOW = 0x00CF0000;
constexpr uint32_t WS_TILEDWINDOW      = 0x00CF0000;
constexpr uint32_t WS_MAXIMIZE         = 0x01000000;
constexpr uint32_t WS_CLIPCHILDREN     = 0x02000000;
constexpr uint32_t WS_CLIPSIBLINGS     = 0x04000000;
constexpr uint32_t WS_DISABLED         = 0x08000000;
constexpr uint32_t WS_VISIBLE          = 0x10000000;
constexpr uint32_t WS_MINIMIZE         = 0x20000000;
constexpr uint32_t WS_ICONIC           = 0x20000000;
constexpr uint32_t WS_CHILD            = 0x40000000;
constexpr uint32_t WS_CHILDWINDOW      = 0x40000000;
constexpr uint32_t WS_POPUP            = 0x80000000;
constexpr uint32_t WS_POPUPWINDOW      = 0x80880000;
constexpr uint32_t WS_VALID            = 0xFFFF0000;  // undocumented

// Extended window styles
constexpr uint32_t WS_EX_DLGMODALFRAME  = 0x00000001;
constexpr uint32_t WS_EX_DRAGOBJECT     = 0x00000002;  // undocumented
constexpr uint32_t WS_EX_NOPARENTNOTIFY = 0x00000004;
constexpr uint32_t WS_EX_TOPMOST        = 0x00000008;
constexpr uint32_t WS_EX_ACCEPTFILES    = 0x00000010;
constexpr uint32_t WS_EX_TRANSPARENT    = 0x00000020;
constexpr uint32_t WS_EX_VALID          = 0x0000003F;  // undocumented

// Window classes. WC_DIALOG is the atom of the dialog class.
constexpr uint16_t CS_VREDRAW         = 0x0001;
constexpr uint16_t CS_HREDRAW         = 0x0002;
constexpr uint16_t CS_KEYCVTWINDOW    = 0x0004;
constexpr uint16_t CS_DBLCLKS         = 0x0008;
constexpr uint16_t DLGWINDOWEXTRA     = 0x001E;
constexpr uint16_t CS_OWNDC           = 0x0020;
constexpr uint16_t CS_CLASSDC         = 0x0040;
constexpr uint16_t CS_PARENTDC        = 0x0080;
constexpr uint16_t CS_NOKEYCVT        = 0x0100;
constexpr uint16_t CS_NOCLOSE         = 0x0200;
constexpr uint16_t CS_SAVEBITS        = 0x0800;
constexpr uint16_t CS_BYTEALIGNCLIENT = 0x1000;
constexpr uint16_t CS_BYTEALIGNWINDOW = 0x2000;
constexpr uint16_t CS_GLOBALCLASS     = 0x4000;
constexpr uint16_t CS_VALID           = 0x7FEF;  // undocumented
constexpr uint16_t WC_DIALOG          = 0x8002;

// CreateWindow default position
constexpr uint16_t CW_USEDEFAULT = 0x8000;

// GetWindowLong / GetWindowWord offsets. Negative offsets as 16-bit patterns; cast to int16_t
// before comparing.
constexpr uint16_t GWL_EXSTYLE    = 0xFFEC;
constexpr uint16_t GWL_STYLE      = 0xFFF0;
constexpr uint16_t GWW_ID         = 0xFFF4;
constexpr uint16_t GWW_HWNDPARENT = 0xFFF8;
constexpr uint16_t GWW_HINSTANCE  = 0xFFFA;
constexpr uint16_t GWL_WNDPROC    = 0xFFFC;

// GetClassLong / GetClassWord offsets. Negative offsets as 16-bit patterns.
constexpr uint16_t GCW_ATOM          = 0xFFE0;
constexpr uint16_t GCW_STYLE         = 0xFFE6;
constexpr uint16_t GCL_WNDPROC       = 0xFFE8;
constexpr uint16_t GCW_CBCLSEXTRA    = 0xFFEC;
constexpr uint16_t GCW_CBWNDEXTRA    = 0xFFEE;
constexpr uint16_t GCW_HMODULE       = 0xFFF0;
constexpr uint16_t GCW_HICON         = 0xFFF2;
constexpr uint16_t GCW_HCURSOR       = 0xFFF4;
constexpr uint16_t GCW_HBRBACKGROUND = 0xFFF6;
constexpr uint16_t GCL_MENUNAME      = 0xFFF8;

// Dialog window extra bytes
constexpr uint16_t DWL_MSGRESULT = 0x0000;
constexpr uint16_t DWL_DLGPROC   = 0x0004;
constexpr uint16_t DWL_USER      = 0x0008;

// GetWindow relations
constexpr uint16_t GW_HWNDFIRST = 0x0000;
constexpr uint16_t GW_HWNDLAST  = 0x0001;
constexpr uint16_t GW_HWNDNEXT  = 0x0002;
constexpr uint16_t GW_HWNDPREV  = 0x0003;
constexpr uint16_t GW_OWNER     = 0x0004;
constexpr uint16_t GW_CHILD     = 0x0005;
constexpr uint16_t GW_MAX       = 0x0005;  // undocumented

// ShowWindow commands
constexpr uint16_t SW_HIDE             = 0x0000;
constexpr uint16_t HIDE_WINDOW         = 0x0000;
constexpr uint16_t SW_SHOWNORMAL       = 0x0001;
constexpr uint16_t SW_NORMAL           = 0x0001;
constexpr uint16_t SHOW_OPENWINDOW     = 0x0001;
constexpr uint16_t SW_SHOWMINIMIZED    = 0x0002;
constexpr uint16_t SHOW_ICONWINDOW     = 0x0002;
constexpr uint16_t SW_SHOWMAXIMIZED    = 0x0003;
constexpr uint16_t SW_MAXIMIZE         = 0x0003;
constexpr uint16_t SHOW_FULLSCREEN     = 0x0003;
constexpr uint16_t SW_SHOWNOACTIVATE   = 0x0004;
constexpr uint16_t SHOW_OPENNOACTIVATE = 0x0004;
constexpr uint16_t SW_SHOW             = 0x0005;
constexpr uint16_t SW_MINIMIZE         = 0x0006;
constexpr uint16_t SW_SHOWMINNOACTIVE  = 0x0007;
constexpr uint16_t SW_SHOWNA           = 0x0008;
constexpr uint16_t SW_RESTORE          = 0x0009;
constexpr uint16_t SW_MAX              = 0x0009;  // undocumented

// ScrollWindowEx flags
constexpr uint16_t SW_SCROLLCHILDREN = 0x0001;
constexpr uint16_t SW_INVALIDATE     = 0x0002;
constexpr uint16_t SW_ERASE          = 0x0004;
constexpr uint16_t SW_SCROLLWINDOW   = 0x8000;  // undocumented
constexpr uint16_t SW_VALID          = 0x8007;  // undocumented

// SetWindowPos flags
constexpr uint16_t SWP_NOSIZE         = 0x0001;
constexpr uint16_t SWP_NOMOVE         = 0x0002;
constexpr uint16_t SWP_NOZORDER       = 0x0004;
constexpr uint16_t SWP_NOREDRAW       = 0x0008;
constexpr uint16_t SWP_NOACTIVATE     = 0x0010;
constexpr uint16_t SWP_FRAMECHANGED   = 0x0020;
constexpr uint16_t SWP_DRAWFRAME      = 0x0020;
constexpr uint16_t SWP_SHOWWINDOW     = 0x0040;
constexpr uint16_t SWP_HIDEWINDOW     = 0x0080;
constexpr uint16_t SWP_NOCOPYBITS     = 0x0100;
constexpr uint16_t SWP_NOOWNERZORDER  = 0x0200;
constexpr uint16_t SWP_NOREPOSITION   = 0x0200;
constexpr uint16_t SWP_NOSENDCHANGING = 0x0400;
constexpr uint16_t SWP_NOCLIENTSIZE   = 0x0800;  // undocumented
constexpr uint16_t SWP_NOCLIENTMOVE   = 0x1000;  // undocumented
constexpr uint16_t SWP_NOCHANGE       = 0x1807;  // undocumented
constexpr uint16_t SWP_CHANGEMASK     = 0x18E7;  // undocumented
constexpr uint16_t SWP_DEFERERASE     = 0x2000;
constexpr uint16_t SWP_DEFERDRAWING   = 0x2000;  // undocumented
constexpr uint16_t SWP_VALID          = 0x27FF;  // undocumented

// WINDOWPLACEMENT flags
constexpr uint16_t WPF_SETMINPOSITION     = 0x0001;
constexpr uint16_t WPF_RESTORETOMAXIMIZED = 0x0002;
constexpr uint16_t WPF_VALID              = 0x0003;  // undocumented

// RedrawWindow flags
constexpr uint16_t RDW_INVALIDATE      = 0x0001;
constexpr uint16_t RDW_INTERNALPAINT   = 0x0002;
constexpr uint16_t RDW_ERASE           = 0x0004;
constexpr uint16_t RDW_VALIDATE        = 0x0008;
constexpr uint16_t RDW_NOINTERNALPAINT = 0x0010;
constexpr uint16_t RDW_NOERASE         = 0x0020;
constexpr uint16_t RDW_NOCHILDREN      = 0x0040;
constexpr uint16_t RDW_ALLCHILDREN     = 0x0080;
constexpr uint16_t RDW_UPDATENOW       = 0x0100;
constexpr uint16_t RDW_ERASENOW        = 0x0200;
constexpr uint16_t RDW_FRAME           = 0x0400;
constexpr uint16_t RDW_NOFRAME         = 0x0800;
constexpr uint16_t RDW_VALID           = 0x0FFF;  // undocumented
constexpr uint16_t RDW_REDRAWWINDOW    = 0x1000;  // undocumented
constexpr uint16_t RDW_SUBTRACTSELF    = 0x2000;  // undocumented
constexpr uint16_t RDW_COPYRGN         = 0x4000;  // undocumented

// GetDCEx flags
constexpr uint32_t DCX_WINDOW           = 0x00000001;
constexpr uint32_t DCX_CACHE            = 0x00000002;
constexpr uint32_t DCX_NORESETATTRS     = 0x00000004;  // undocumented
constexpr uint32_t DCX_CLIPCHILDREN     = 0x00000008;
constexpr uint32_t DCX_CLIPSIBLINGS     = 0x00000010;
constexpr uint32_t DCX_PARENTCLIP       = 0x00000020;
constexpr uint32_t DCX_EXCLUDERGN       = 0x00000040;
constexpr uint32_t DCX_INTERSECTRGN     = 0x00000080;
constexpr uint32_t DCX_EXCLUDEUPDATE    = 0x00000100;  // undocumented
constexpr uint32_t DCX_INTERSECTUPDATE  = 0x00000200;  // undocumented
constexpr uint32_t DCX_LOCKWINDOWUPDATE = 0x00000400;
constexpr uint32_t DCX_MATCHMASK        = 0x0000041B;  // undocumented
constexpr uint32_t DCX_INVALID          = 0x00000800;  // undocumented
constexpr uint32_t DCX_INUSE            = 0x00001000;  // undocumented
constexpr uint32_t DCX_SAVEDRGNINVALID  = 0x00002000;  // undocumented
constexpr uint32_t DCX_USESTYLE         = 0x00010000;
constexpr uint32_t DCX_VALID            = 0x000104FB;  // undocumented
constexpr uint32_t DCX_NEEDFONT         = 0x00020000;  // undocumented
constexpr uint32_t DCX_NODELETERGN      = 0x00040000;  // undocumented
constexpr uint32_t DCX_NOCLIPCHILDREN   = 0x00080000;  // undocumented
constexpr uint32_t DCX_NORECOMPUTE      = 0x00100000;  // undocumented
constexpr uint32_t DCX_VALIDATE         = 0x00200000;  // undocumented

// System commands (WM_SYSCOMMAND wParam). The low four bits are used by the system: mask with
// 0xFFF0.
constexpr uint16_t SC_SIZE       = 0xF000;
constexpr uint16_t SC_MOVE       = 0xF010;
constexpr uint16_t SC_MINIMIZE   = 0xF020;
constexpr uint16_t SC_ICON       = 0xF020;
constexpr uint16_t SC_MAXIMIZE   = 0xF030;
constexpr uint16_t SC_ZOOM       = 0xF030;
constexpr uint16_t SC_NEXTWINDOW = 0xF040;
constexpr uint16_t SC_PREVWINDOW = 0xF050;
constexpr uint16_t SC_CLOSE      = 0xF060;
constexpr uint16_t SC_VSCROLL    = 0xF070;
constexpr uint16_t SC_HSCROLL    = 0xF080;
constexpr uint16_t SC_MOUSEMENU  = 0xF090;
constexpr uint16_t SC_KEYMENU    = 0xF100;
constexpr uint16_t SC_ARRANGE    = 0xF110;
constexpr uint16_t SC_RESTORE    = 0xF120;
constexpr uint16_t SC_TASKLIST   = 0xF130;
constexpr uint16_t SC_SCREENSAVE = 0xF140;
constexpr uint16_t SC_HOTKEY     = 0xF150;

// System metrics
constexpr uint16_t SM_CXSCREEN          = 0x0000;
constexpr uint16_t SM_CYSCREEN          = 0x0001;
constexpr uint16_t SM_CXVSCROLL         = 0x0002;
constexpr uint16_t SM_CYHSCROLL         = 0x0003;
constexpr uint16_t SM_CYCAPTION         = 0x0004;
constexpr uint16_t SM_CXBORDER          = 0x0005;
constexpr uint16_t SM_CYBORDER          = 0x0006;
constexpr uint16_t SM_CXDLGFRAME        = 0x0007;
constexpr uint16_t SM_CYDLGFRAME        = 0x0008;
constexpr uint16_t SM_CYVTHUMB          = 0x0009;
constexpr uint16_t SM_CXHTHUMB          = 0x000A;
constexpr uint16_t SM_CXICON            = 0x000B;
constexpr uint16_t SM_CYICON            = 0x000C;
constexpr uint16_t SM_CXCURSOR          = 0x000D;
constexpr uint16_t SM_CYCURSOR          = 0x000E;
constexpr uint16_t SM_CYMENU            = 0x000F;
constexpr uint16_t SM_CXFULLSCREEN      = 0x0010;
constexpr uint16_t SM_CYFULLSCREEN      = 0x0011;
constexpr uint16_t SM_CYKANJIWINDOW     = 0x0012;
constexpr uint16_t SM_MOUSEPRESENT      = 0x0013;
constexpr uint16_t SM_CYVSCROLL         = 0x0014;
constexpr uint16_t SM_CXHSCROLL         = 0x0015;
constexpr uint16_t SM_DEBUG             = 0x0016;
constexpr uint16_t SM_SWAPBUTTON        = 0x0017;
constexpr uint16_t SM_RESERVED1         = 0x0018;
constexpr uint16_t SM_RESERVED2         = 0x0019;
constexpr uint16_t SM_RESERVED3         = 0x001A;
constexpr uint16_t SM_RESERVED4         = 0x001B;
constexpr uint16_t SM_CXMIN             = 0x001C;
constexpr uint16_t SM_CYMIN             = 0x001D;
constexpr uint16_t SM_CXSIZE            = 0x001E;
constexpr uint16_t SM_CYSIZE            = 0x001F;
constexpr uint16_t SM_CXFRAME           = 0x0020;
constexpr uint16_t SM_CYFRAME           = 0x0021;
constexpr uint16_t SM_CXMINTRACK        = 0x0022;
constexpr uint16_t SM_CYMINTRACK        = 0x0023;
constexpr uint16_t SM_CXDOUBLECLK       = 0x0024;
constexpr uint16_t SM_CYDOUBLECLK       = 0x0025;
constexpr uint16_t SM_CXICONSPACING     = 0x0026;
constexpr uint16_t SM_CYICONSPACING     = 0x0027;
constexpr uint16_t SM_MENUDROPALIGNMENT = 0x0028;
constexpr uint16_t SM_PENWINDOWS        = 0x0029;
constexpr uint16_t SM_DBCSENABLED       = 0x002A;
constexpr uint16_t SM_MAX               = 0x002A;  // undocumented
constexpr uint16_t SM_CMETRICS          = 0x002B;

// System colours
constexpr uint16_t COLOR_SCROLLBAR           = 0x0000;
constexpr uint16_t COLOR_BACKGROUND          = 0x0001;
constexpr uint16_t COLOR_ACTIVECAPTION       = 0x0002;
constexpr uint16_t COLOR_INACTIVECAPTION     = 0x0003;
constexpr uint16_t COLOR_MENU                = 0x0004;
constexpr uint16_t COLOR_WINDOW              = 0x0005;
constexpr uint16_t COLOR_WINDOWFRAME         = 0x0006;
constexpr uint16_t COLOR_MENUTEXT            = 0x0007;
constexpr uint16_t COLOR_WINDOWTEXT          = 0x0008;
constexpr uint16_t COLOR_CAPTIONTEXT         = 0x0009;
constexpr uint16_t COLOR_ACTIVEBORDER        = 0x000A;
constexpr uint16_t COLOR_INACTIVEBORDER      = 0x000B;
constexpr uint16_t COLOR_APPWORKSPACE        = 0x000C;
constexpr uint16_t COLOR_HIGHLIGHT           = 0x000D;
constexpr uint16_t COLOR_HIGHLIGHTTEXT       = 0x000E;
constexpr uint16_t COLOR_BTNFACE             = 0x000F;
constexpr uint16_t COLOR_BTNSHADOW           = 0x0010;
constexpr uint16_t COLOR_GRAYTEXT            = 0x0011;
constexpr uint16_t COLOR_BTNTEXT             = 0x0012;
constexpr uint16_t COLOR_INACTIVECAPTIONTEXT = 0x0013;
constexpr uint16_t COLOR_BTNHIGHLIGHT        = 0x0014;
constexpr uint16_t COLOR_MAX                 = 0x0014;  // undocumented
constexpr uint16_t COLOR_ENDCOLORS           = 0x0014;  // undocumented

// SystemParametersInfo
constexpr uint16_t SPI_GETBEEP               = 0x0001;
constexpr uint16_t SPIF_UPDATEINIFILE        = 0x0001;
constexpr uint16_t SPI_SETBEEP               = 0x0002;
constexpr uint16_t SPIF_SENDWININICHANGE     = 0x0002;
constexpr uint16_t SPI_GETMOUSE              = 0x0003;
constexpr uint16_t SPIF_VALID                = 0x0003;  // undocumented
constexpr uint16_t SPI_SETMOUSE              = 0x0004;
constexpr uint16_t SPI_GETBORDER             = 0x0005;
constexpr uint16_t SPI_SETBORDER             = 0x0006;
constexpr uint16_t SPI_TIMEOUTS              = 0x0007;  // undocumented
constexpr uint16_t SPI_KANJIMENU             = 0x0008;  // undocumented
constexpr uint16_t SPI_GETKEYBOARDSPEED      = 0x000A;
constexpr uint16_t SPI_SETKEYBOARDSPEED      = 0x000B;
constexpr uint16_t SPI_LANGDRIVER            = 0x000C;
constexpr uint16_t SPI_ICONHORIZONTALSPACING = 0x000D;
constexpr uint16_t SPI_GETSCREENSAVETIMEOUT  = 0x000E;
constexpr uint16_t SPI_SETSCREENSAVETIMEOUT  = 0x000F;
constexpr uint16_t SPI_GETSCREENSAVEACTIVE   = 0x0010;
constexpr uint16_t SPI_SETSCREENSAVEACTIVE   = 0x0011;
constexpr uint16_t SPI_GETGRIDGRANULARITY    = 0x0012;
constexpr uint16_t SPI_SETGRIDGRANULARITY    = 0x0013;
constexpr uint16_t SPI_SETDESKWALLPAPER      = 0x0014;
constexpr uint16_t SPI_SETDESKPATTERN        = 0x0015;
constexpr uint16_t SPI_GETKEYBOARDDELAY      = 0x0016;
constexpr uint16_t SPI_SETKEYBOARDDELAY      = 0x0017;
constexpr uint16_t SPI_ICONVERTICALSPACING   = 0x0018;
constexpr uint16_t SPI_GETICONTITLEWRAP      = 0x0019;
constexpr uint16_t SPI_SETICONTITLEWRAP      = 0x001A;
constexpr uint16_t SPI_GETMENUDROPALIGNMENT  = 0x001B;
constexpr uint16_t SPI_SETMENUDROPALIGNMENT  = 0x001C;
constexpr uint16_t SPI_SETDOUBLECLKWIDTH     = 0x001D;
constexpr uint16_t SPI_SETDOUBLECLKHEIGHT    = 0x001E;
constexpr uint16_t SPI_GETICONTITLELOGFONT   = 0x001F;
constexpr uint16_t SPI_SETDOUBLECLICKTIME    = 0x0020;
constexpr uint16_t SPI_SETMOUSEBUTTONSWAP    = 0x0021;
constexpr uint16_t SPI_SETICONTITLELOGFONT   = 0x0022;
constexpr uint16_t SPI_GETFASTTASKSWITCH     = 0x0023;
constexpr uint16_t SPI_SETFASTTASKSWITCH     = 0x0024;
constexpr uint16_t SPI_MAX                   = 0x0024;  // undocumented

// Virtual keys. Letters and digits use their ASCII codes.
constexpr uint16_t VK_LBUTTON   = 0x0001;
constexpr uint16_t VK_RBUTTON   = 0x0002;
constexpr uint16_t VK_CANCEL    = 0x0003;
constexpr uint16_t VK_MBUTTON   = 0x0004;
constexpr uint16_t VK_BACK      = 0x0008;
constexpr uint16_t VK_TAB       = 0x0009;
constexpr uint16_t VK_CLEAR     = 0x000C;
constexpr uint16_t VK_RETURN    = 0x000D;
constexpr uint16_t VK_SHIFT     = 0x0010;
constexpr uint16_t VK_CONTROL   = 0x0011;
constexpr uint16_t VK_MENU      = 0x0012;
constexpr uint16_t VK_PAUSE     = 0x0013;
constexpr uint16_t VK_CAPITAL   = 0x0014;
constexpr uint16_t VK_KANA      = 0x0015;  // undocumented
constexpr uint16_t VK_HANGEUL   = 0x0015;  // undocumented
constexpr uint16_t VK_JUNJA     = 0x0017;  // undocumented
constexpr uint16_t VK_KANJI     = 0x0019;  // undocumented
constexpr uint16_t VK_HANJA     = 0x0019;  // undocumented
constexpr uint16_t VK_ESCAPE    = 0x001B;
constexpr uint16_t VK_SPACE     = 0x0020;
constexpr uint16_t VK_PRIOR     = 0x0021;
constexpr uint16_t VK_NEXT      = 0x0022;
constexpr uint16_t VK_END       = 0x0023;
constexpr uint16_t VK_HOME      = 0x0024;
constexpr uint16_t VK_LEFT      = 0x0025;
constexpr uint16_t VK_UP        = 0x0026;
constexpr uint16_t VK_RIGHT     = 0x0027;
constexpr uint16_t VK_DOWN      = 0x0028;
constexpr uint16_t VK_SELECT    = 0x0029;
constexpr uint16_t VK_PRINT     = 0x002A;
constexpr uint16_t VK_EXECUTE   = 0x002B;
constexpr uint16_t VK_SNAPSHOT  = 0x002C;
constexpr uint16_t VK_INSERT    = 0x002D;
constexpr uint16_t VK_DELETE    = 0x002E;
constexpr uint16_t VK_HELP      = 0x002F;
constexpr uint16_t VK_NUMPAD0   = 0x0060;
constexpr uint16_t VK_NUMPAD1   = 0x0061;
constexpr uint16_t VK_NUMPAD2   = 0x0062;
constexpr uint16_t VK_NUMPAD3   = 0x0063;
constexpr uint16_t VK_NUMPAD4   = 0x0064;
constexpr uint16_t VK_NUMPAD5   = 0x0065;
constexpr uint16_t VK_NUMPAD6   = 0x0066;
constexpr uint16_t VK_NUMPAD7   = 0x0067;
constexpr uint16_t VK_NUMPAD8   = 0x0068;
constexpr uint16_t VK_NUMPAD9   = 0x0069;
constexpr uint16_t VK_MULTIPLY  = 0x006A;
constexpr uint16_t VK_ADD       = 0x006B;
constexpr uint16_t VK_SEPARATOR = 0x006C;
constexpr uint16_t VK_SUBTRACT  = 0x006D;
constexpr uint16_t VK_DECIMAL   = 0x006E;
constexpr uint16_t VK_DIVIDE    = 0x006F;
constexpr uint16_t VK_F1        = 0x0070;
constexpr uint16_t VK_F2        = 0x0071;
constexpr uint16_t VK_F3        = 0x0072;
constexpr uint16_t VK_F4        = 0x0073;
constexpr uint16_t VK_F5        = 0x0074;
constexpr uint16_t VK_F6        = 0x0075;
constexpr uint16_t VK_F7        = 0x0076;
constexpr uint16_t VK_F8        = 0x0077;
constexpr uint16_t VK_F9        = 0x0078;
constexpr uint16_t VK_F10       = 0x0079;
constexpr uint16_t VK_F11       = 0x007A;
constexpr uint16_t VK_F12       = 0x007B;
constexpr uint16_t VK_F13       = 0x007C;
constexpr uint16_t VK_F14       = 0x007D;
constexpr uint16_t VK_F15       = 0x007E;
constexpr uint16_t VK_F16       = 0x007F;
constexpr uint16_t VK_F17       = 0x0080;
constexpr uint16_t VK_F18       = 0x0081;
constexpr uint16_t VK_F19       = 0x0082;
constexpr uint16_t VK_F20       = 0x0083;
constexpr uint16_t VK_F21       = 0x0084;
constexpr uint16_t VK_F22       = 0x0085;
constexpr uint16_t VK_F23       = 0x0086;
constexpr uint16_t VK_F24       = 0x0087;
constexpr uint16_t VK_NUMLOCK   = 0x0090;
constexpr uint16_t VK_SCROLL    = 0x0091;

// Menu flags. MF_END only appears in menu resources.
constexpr uint16_t MF_INSERT          = 0x0000;
constexpr uint16_t MF_BYCOMMAND       = 0x0000;
constexpr uint16_t MF_ENABLED         = 0x0000;
constexpr uint16_t MF_UNCHECKED       = 0x0000;
constexpr uint16_t MF_STRING          = 0x0000;
constexpr uint16_t MF_UNHILITE        = 0x0000;
constexpr uint16_t MF_GRAYED          = 0x0001;
constexpr uint16_t MF_DISABLED        = 0x0002;
constexpr uint16_t MF_BITMAP          = 0x0004;
constexpr uint16_t MF_CHECKED         = 0x0008;
constexpr uint16_t MF_POPUP           = 0x0010;
constexpr uint16_t MF_MENUBARBREAK    = 0x0020;
constexpr uint16_t MF_MENUBREAK       = 0x0040;
constexpr uint16_t MF_CHANGE          = 0x0080;
constexpr uint16_t MF_HILITE          = 0x0080;
constexpr uint16_t MF_END             = 0x0080;
constexpr uint16_t MF_APPEND          = 0x0100;
constexpr uint16_t MF_OWNERDRAW       = 0x0100;
constexpr uint16_t MF_DELETE          = 0x0200;
constexpr uint16_t MF_USECHECKBITMAPS = 0x0200;
constexpr uint16_t MF_BYPOSITION      = 0x0400;
constexpr uint16_t MF_SEPARATOR       = 0x0800;
constexpr uint16_t MF_REMOVE          = 0x1000;
constexpr uint16_t MF_SYSMENU         = 0x2000;
constexpr uint16_t MF_HELP            = 0x4000;
constexpr uint16_t MF_VALID           = 0x4FFF;  // undocumented
constexpr uint16_t MF_CHANGE_VALID    = 0x5FFF;  // undocumented
constexpr uint16_t MF_MOUSESELECT     = 0x8000;

// TrackPopupMenu flags
constexpr uint16_t TPM_LEFTBUTTON  = 0x0000;
constexpr uint16_t TPM_LEFTALIGN   = 0x0000;
constexpr uint16_t TPM_RIGHTBUTTON = 0x0002;
constexpr uint16_t TPM_CENTERALIGN = 0x0004;
constexpr uint16_t TPM_RIGHTALIGN  = 0x0008;
constexpr uint16_t TPM_VALID       = 0x000F;  // undocumented

// Scroll bar codes and selectors
constexpr uint16_t SB_LINEUP        = 0x0000;
constexpr uint16_t SB_LINELEFT      = 0x0000;
constexpr uint16_t SB_HORZ          = 0x0000;
constexpr uint16_t SB_LINEDOWN      = 0x0001;
constexpr uint16_t SB_LINERIGHT     = 0x0001;
constexpr uint16_t SB_VERT          = 0x0001;
constexpr uint16_t SB_PAGEUP        = 0x0002;
constexpr uint16_t SB_PAGELEFT      = 0x0002;
constexpr uint16_t SB_CTL           = 0x0002;
constexpr uint16_t SB_PAGEDOWN      = 0x0003;
constexpr uint16_t SB_PAGERIGHT     = 0x0003;
constexpr uint16_t SB_BOTH          = 0x0003;
constexpr uint16_t SB_MAX           = 0x0003;  // undocumented
constexpr uint16_t SB_DISABLE_MASK  = 0x0003;  // undocumented
constexpr uint16_t SB_THUMBPOSITION = 0x0004;
constexpr uint16_t SB_THUMBTRACK    = 0x0005;
constexpr uint16_t SB_TOP           = 0x0006;
constexpr uint16_t SB_LEFT          = 0x0006;
constexpr uint16_t SB_BOTTOM        = 0x0007;
constexpr uint16_t SB_RIGHT         = 0x0007;
constexpr uint16_t SB_ENDSCROLL     = 0x0008;
constexpr uint16_t SB_MSGCMD_MAX    = 0x0008;  // undocumented

// EnableScrollBar flags
constexpr uint16_t ESB_ENABLE_BOTH   = 0x0000;
constexpr uint16_t ESB_DISABLE_LEFT  = 0x0001;
constexpr uint16_t ESB_DISABLE_UP    = 0x0001;
constexpr uint16_t ESB_DISABLE_LTUP  = 0x0001;
constexpr uint16_t ESB_DISABLE_RIGHT = 0x0002;
constexpr uint16_t ESB_DISABLE_DOWN  = 0x0002;
constexpr uint16_t ESB_DISABLE_RTDN  = 0x0002;
constexpr uint16_t ESB_DISABLE_BOTH  = 0x0003;
constexpr uint16_t ESB_MAX           = 0x0003;  // undocumented

// MessageBox
constexpr uint16_t MB_OK               = 0x0000;
constexpr uint16_t MB_DEFBUTTON1       = 0x0000;
constexpr uint16_t MB_APPLMODAL        = 0x0000;
constexpr uint16_t MB_OKCANCEL         = 0x0001;
constexpr uint16_t MB_ABORTRETRYIGNORE = 0x0002;
constexpr uint16_t MB_YESNOCANCEL      = 0x0003;
constexpr uint16_t MB_YESNO            = 0x0004;
constexpr uint16_t MB_RETRYCANCEL      = 0x0005;
constexpr uint16_t MB_TYPEMASK         = 0x000F;
constexpr uint16_t MB_ICONHAND         = 0x0010;
constexpr uint16_t MB_ICONSTOP         = 0x0010;
constexpr uint16_t MB_ICONQUESTION     = 0x0020;
constexpr uint16_t MB_ICONEXCLAMATION  = 0x0030;
constexpr uint16_t MB_ICONASTERISK     = 0x0040;
constexpr uint16_t MB_ICONINFORMATION  = 0x0040;
constexpr uint16_t MB_ICONMASK         = 0x00F0;
constexpr uint16_t MB_DEFBUTTON2       = 0x0100;
constexpr uint16_t MB_DEFBUTTON3       = 0x0200;
constexpr uint16_t MB_DEFMASK          = 0x0F00;
constexpr uint16_t MB_SYSTEMMODAL      = 0x1000;
constexpr uint16_t MB_TASKMODAL        = 0x2000;
constexpr uint16_t MB_MODEMASK         = 0x3000;  // undocumented
constexpr uint16_t MB_NOFOCUS          = 0x8000;
constexpr uint16_t MB_VALID            = 0xB377;  // undocumented
constexpr uint16_t MB_MISCMASK         = 0xC000;  // undocumented

// Standard dialog button ids
constexpr uint16_t IDOK     = 0x0001;
constexpr uint16_t IDCANCEL = 0x0002;
constexpr uint16_t IDABORT  = 0x0003;
constexpr uint16_t IDRETRY  = 0x0004;
constexpr uint16_t IDIGNORE = 0x0005;
constexpr uint16_t IDYES    = 0x0006;
constexpr uint16_t IDNO     = 0x0007;

// Predefined cursors (integer resource names in USER)
constexpr uint16_t IDC_ARROW    = 0x7F00;
constexpr uint16_t IDC_IBEAM    = 0x7F01;
constexpr uint16_t IDC_WAIT     = 0x7F02;
constexpr uint16_t IDC_CROSS    = 0x7F03;
constexpr uint16_t IDC_UPARROW  = 0x7F04;
constexpr uint16_t IDC_SIZE     = 0x7F80;
constexpr uint16_t IDC_ICON     = 0x7F81;
constexpr uint16_t IDC_SIZENWSE = 0x7F82;
constexpr uint16_t IDC_SIZENESW = 0x7F83;
constexpr uint16_t IDC_SIZEWE   = 0x7F84;
constexpr uint16_t IDC_SIZENS   = 0x7F85;

// Predefined icons (integer resource names in USER)
constexpr uint16_t IDI_APPLICATION = 0x7F00;
constexpr uint16_t IDI_HAND        = 0x7F01;
constexpr uint16_t IDI_QUESTION    = 0x7F02;
constexpr uint16_t IDI_EXCLAMATION = 0x7F03;
constexpr uint16_t IDI_ASTERISK    = 0x7F04;

// OEM bitmap, cursor and icon ids
constexpr uint16_t OCR_NORMAL      = 0x7F00;
constexpr uint16_t OIC_SAMPLE      = 0x7F00;
constexpr uint16_t OCR_IBEAM       = 0x7F01;
constexpr uint16_t OIC_HAND        = 0x7F01;
constexpr uint16_t OCR_WAIT        = 0x7F02;
constexpr uint16_t OIC_QUES        = 0x7F02;
constexpr uint16_t OCR_CROSS       = 0x7F03;
constexpr uint16_t OIC_BANG        = 0x7F03;
constexpr uint16_t OCR_UP          = 0x7F04;
constexpr uint16_t OIC_NOTE        = 0x7F04;
constexpr uint16_t OCR_SIZE        = 0x7F80;
constexpr uint16_t OCR_ICON        = 0x7F81;
constexpr uint16_t OCR_SIZENWSE    = 0x7F82;
constexpr uint16_t OCR_SIZENESW    = 0x7F83;
constexpr uint16_t OCR_SIZEWE      = 0x7F84;
constexpr uint16_t OCR_SIZENS      = 0x7F85;
constexpr uint16_t OCR_SIZEALL     = 0x7F86;
constexpr uint16_t OCR_ICOCUR      = 0x7F87;
constexpr uint16_t OBM_LFARROWI    = 0x7FDE;
constexpr uint16_t OBM_RGARROWI    = 0x7FDF;
constexpr uint16_t OBM_DNARROWI    = 0x7FE0;
constexpr uint16_t OBM_UPARROWI    = 0x7FE1;
constexpr uint16_t OBM_COMBO       = 0x7FE2;
constexpr uint16_t OBM_MNARROW     = 0x7FE3;
constexpr uint16_t OBM_LFARROWD    = 0x7FE4;
constexpr uint16_t OBM_RGARROWD    = 0x7FE5;
constexpr uint16_t OBM_DNARROWD    = 0x7FE6;
constexpr uint16_t OBM_UPARROWD    = 0x7FE7;
constexpr uint16_t OBM_RESTORED    = 0x7FE8;
constexpr uint16_t OBM_ZOOMD       = 0x7FE9;
constexpr uint16_t OBM_REDUCED     = 0x7FEA;
constexpr uint16_t OBM_RESTORE     = 0x7FEB;
constexpr uint16_t OBM_ZOOM        = 0x7FEC;
constexpr uint16_t OBM_REDUCE      = 0x7FED;
constexpr uint16_t OBM_LFARROW     = 0x7FEE;
constexpr uint16_t OBM_RGARROW     = 0x7FEF;
constexpr uint16_t OBM_DNARROW     = 0x7FF0;
constexpr uint16_t OBM_UPARROW     = 0x7FF1;
constexpr uint16_t OBM_CLOSE       = 0x7FF2;
constexpr uint16_t OBM_OLD_RESTORE = 0x7FF3;
constexpr uint16_t OBM_OLD_ZOOM    = 0x7FF4;
constexpr uint16_t OBM_OLD_REDUCE  = 0x7FF5;
constexpr uint16_t OBM_BTNCORNERS  = 0x7FF6;
constexpr uint16_t OBM_CHECKBOXES  = 0x7FF7;
constexpr uint16_t OBM_CHECK       = 0x7FF8;
constexpr uint16_t OBM_BTSIZE      = 0x7FF9;
constexpr uint16_t OBM_OLD_LFARROW = 0x7FFA;
constexpr uint16_t OBM_OLD_RGARROW = 0x7FFB;
constexpr uint16_t OBM_OLD_DNARROW = 0x7FFC;
constexpr uint16_t OBM_OLD_UPARROW = 0x7FFD;
constexpr uint16_t OBM_SIZE        = 0x7FFE;
constexpr uint16_t OBM_OLD_CLOSE   = 0x7FFF;

// Clipboard formats
constexpr uint16_t CF_TEXT            = 0x0001;
constexpr uint16_t CF_BITMAP          = 0x0002;
constexpr uint16_t CF_METAFILEPICT    = 0x0003;
constexpr uint16_t CF_SYLK            = 0x0004;
constexpr uint16_t CF_DIF             = 0x0005;
constexpr uint16_t CF_TIFF            = 0x0006;
constexpr uint16_t CF_OEMTEXT         = 0x0007;
constexpr uint16_t CF_DIB             = 0x0008;
constexpr uint16_t CF_PALETTE         = 0x0009;
constexpr uint16_t CF_PENDATA         = 0x000A;
constexpr uint16_t CF_RIFF            = 0x000B;
constexpr uint16_t CF_WAVE            = 0x000C;
constexpr uint16_t CF_OWNERDISPLAY    = 0x0080;
constexpr uint16_t CF_DSPTEXT         = 0x0081;
constexpr uint16_t CF_DSPBITMAP       = 0x0082;
constexpr uint16_t CF_DSPMETAFILEPICT = 0x0083;
constexpr uint16_t CF_PRIVATEFIRST    = 0x0200;
constexpr uint16_t CF_PRIVATELAST     = 0x02FF;
constexpr uint16_t CF_GDIOBJFIRST     = 0x0300;
constexpr uint16_t CF_GDIOBJLAST      = 0x03FF;

// WinHelp commands
constexpr uint16_t HELP_CONTEXT      = 0x0001;
constexpr uint16_t HELP_QUIT         = 0x0002;
constexpr uint16_t HELP_INDEX        = 0x0003;
constexpr uint16_t HELP_CONTENTS     = 0x0003;
constexpr uint16_t HELP_HELPONHELP   = 0x0004;
constexpr uint16_t HELP_SETINDEX     = 0x0005;
constexpr uint16_t HELP_SETCONTENTS  = 0x0005;
constexpr uint16_t HELP_CONTEXTPOPUP = 0x0008;
constexpr uint16_t HELP_FORCEFILE    = 0x0009;
constexpr uint16_t HELP_KEY          = 0x0101;
constexpr uint16_t HELP_COMMAND      = 0x0102;
constexpr uint16_t HELP_PARTIALKEY   = 0x0105;
constexpr uint16_t HELP_MULTIKEY     = 0x0201;
constexpr uint16_t HELP_SETWINPOS    = 0x0203;

// ExitWindows
constexpr uint16_t EW_RESTARTWINDOWS = 0x0042;
constexpr uint16_t EW_REBOOTSYSTEM   = 0x0043;
constexpr uint16_t EW_EXITANDEXECAPP = 0x0044;  // undocumented

// ========================================================================================
// Hooks
// ========================================================================================

// Hook types. WH_MSGFILTER is -1 as a 16-bit pattern.
constexpr uint16_t WH_JOURNALRECORD   = 0x0000;
constexpr uint16_t WH_JOURNALPLAYBACK = 0x0001;
constexpr uint16_t WH_KEYBOARD        = 0x0002;
constexpr uint16_t WH_GETMESSAGE      = 0x0003;
constexpr uint16_t WH_CALLWNDPROC     = 0x0004;
constexpr uint16_t WH_CBT             = 0x0005;
constexpr uint16_t WH_SYSMSGFILTER    = 0x0006;
constexpr uint16_t WH_MOUSE           = 0x0007;
constexpr uint16_t WH_HARDWARE        = 0x0008;
constexpr uint16_t WH_DEBUG           = 0x0009;
constexpr uint16_t WH_MAX             = 0x000A;  // undocumented
constexpr uint16_t WH_MAXHOOK         = 0x000A;  // undocumented
constexpr uint16_t WH_SHELL           = 0x000A;
constexpr uint16_t WH_CHOOKS          = 0x000C;  // undocumented
constexpr uint16_t WH_MSGFILTER       = 0xFFFF;
constexpr uint16_t WH_MIN             = 0xFFFF;  // undocumented
constexpr uint16_t WH_MINHOOK         = 0xFFFF;  // undocumented

// Hook procedure codes
constexpr uint16_t MSGF_DIALOGBOX             = 0x0000;
constexpr uint16_t HC_ACTION                  = 0x0000;
constexpr uint16_t HCBT_MOVESIZE              = 0x0000;
constexpr uint16_t MSGF_MESSAGEBOX            = 0x0001;  // undocumented
constexpr uint16_t HCBT_MINMAX                = 0x0001;
constexpr uint16_t HSHELL_WINDOWCREATED       = 0x0001;
constexpr uint16_t HC_GETNEXT                 = 0x0001;
constexpr uint16_t MSGF_MENU                  = 0x0002;
constexpr uint16_t HCBT_QS                    = 0x0002;
constexpr uint16_t HSHELL_WINDOWDESTROYED     = 0x0002;
constexpr uint16_t HC_SKIP                    = 0x0002;
constexpr uint16_t MSGF_MOVE                  = 0x0003;
constexpr uint16_t HCBT_CREATEWND             = 0x0003;
constexpr uint16_t HSHELL_ACTIVATESHELLWINDOW = 0x0003;
constexpr uint16_t HC_NOREMOVE                = 0x0003;
constexpr uint16_t HC_NOREM                   = 0x0003;
constexpr uint16_t MSGF_SIZE                  = 0x0004;
constexpr uint16_t HCBT_DESTROYWND            = 0x0004;
constexpr uint16_t HC_SYSMODALON              = 0x0004;
constexpr uint16_t MSGF_SCROLLBAR             = 0x0005;
constexpr uint16_t HCBT_ACTIVATE              = 0x0005;
constexpr uint16_t HC_SYSMODALOFF             = 0x0005;
constexpr uint16_t MSGF_NEXTWINDOW            = 0x0006;
constexpr uint16_t HCBT_CLICKSKIPPED          = 0x0006;
constexpr uint16_t MSGF_CBTHOSEBAGSUSEDTHIS   = 0x0007;  // undocumented
constexpr uint16_t HCBT_KEYSKIPPED            = 0x0007;
constexpr uint16_t MSGF_MAINLOOP              = 0x0008;
constexpr uint16_t HCBT_SYSCOMMAND            = 0x0008;
constexpr uint16_t HCBT_SETFOCUS              = 0x0009;
constexpr uint16_t MSGF_USER                  = 0x1000;
constexpr uint16_t HC_GETLPLPFN               = 0xFFFD;
constexpr uint16_t HC_LPLPFNNEXT              = 0xFFFE;
constexpr uint16_t HC_LPFNNEXT                = 0xFFFF;

// Hook procedure codes from DDEML
constexpr uint16_t MSGF_DDEMGR = 0x8001;

// ========================================================================================
// Controls
// ========================================================================================

// Dialog styles and messages
constexpr uint32_t DS_ABSALIGN   = 0x00000001;
constexpr uint32_t DS_SYSMODAL   = 0x00000002;
constexpr uint32_t DS_LOCALEDIT  = 0x00000020;
constexpr uint32_t DS_SETFONT    = 0x00000040;
constexpr uint32_t DS_MODALFRAME = 0x00000080;
constexpr uint32_t DS_NOIDLEMSG  = 0x00000100;

// Dialog manager messages
constexpr uint16_t DM_GETDEFID = 0x0400;
constexpr uint16_t DM_SETDEFID = 0x0401;
constexpr uint16_t DC_HASDEFID = 0x534B;

// Static control styles
constexpr uint32_t SS_LEFT           = 0x00000000;
constexpr uint32_t SS_CENTER         = 0x00000001;
constexpr uint32_t SS_RIGHT          = 0x00000002;
constexpr uint32_t SS_ICON           = 0x00000003;
constexpr uint32_t SS_BLACKRECT      = 0x00000004;
constexpr uint32_t SS_GRAYRECT       = 0x00000005;
constexpr uint32_t SS_WHITERECT      = 0x00000006;
constexpr uint32_t SS_BLACKFRAME     = 0x00000007;
constexpr uint32_t SS_GRAYFRAME      = 0x00000008;
constexpr uint32_t SS_WHITEFRAME     = 0x00000009;
constexpr uint32_t SS_USERITEM       = 0x0000000A;  // undocumented
constexpr uint32_t SS_SIMPLE         = 0x0000000B;
constexpr uint32_t SS_LEFTNOWORDWRAP = 0x0000000C;
constexpr uint32_t SS_NOPREFIX       = 0x00000080;

// Static control messages
constexpr uint16_t STM_SETICON = 0x0400;
constexpr uint16_t STM_GETICON = 0x0401;
constexpr uint16_t STM_MSGMAX  = 0x0402;  // undocumented

// Button styles
constexpr uint32_t BS_PUSHBUTTON      = 0x00000000;
constexpr uint32_t BS_DEFPUSHBUTTON   = 0x00000001;
constexpr uint32_t BS_CHECKBOX        = 0x00000002;
constexpr uint32_t BS_AUTOCHECKBOX    = 0x00000003;
constexpr uint32_t BS_RADIOBUTTON     = 0x00000004;
constexpr uint32_t BS_3STATE          = 0x00000005;
constexpr uint32_t BS_AUTO3STATE      = 0x00000006;
constexpr uint32_t BS_GROUPBOX        = 0x00000007;
constexpr uint32_t BS_USERBUTTON      = 0x00000008;
constexpr uint32_t BS_AUTORADIOBUTTON = 0x00000009;
constexpr uint32_t BS_PUSHBOX         = 0x0000000A;  // undocumented
constexpr uint32_t BS_OWNERDRAW       = 0x0000000B;
constexpr uint32_t BS_LEFTTEXT        = 0x00000020;

// Button messages
constexpr uint16_t BM_GETCHECK = 0x0400;
constexpr uint16_t BM_SETCHECK = 0x0401;
constexpr uint16_t BM_GETSTATE = 0x0402;
constexpr uint16_t BM_SETSTATE = 0x0403;
constexpr uint16_t BM_SETSTYLE = 0x0404;

// Button notifications (HIWORD lParam of WM_COMMAND)
constexpr uint16_t BN_CLICKED       = 0x0000;
constexpr uint16_t BN_PAINT         = 0x0001;
constexpr uint16_t BN_HILITE        = 0x0002;
constexpr uint16_t BN_UNHILITE      = 0x0003;
constexpr uint16_t BN_DISABLE       = 0x0004;
constexpr uint16_t BN_DOUBLECLICKED = 0x0005;

// Edit control styles
constexpr uint32_t ES_LEFT        = 0x00000000;
constexpr uint32_t ES_CENTER      = 0x00000001;
constexpr uint32_t ES_RIGHT       = 0x00000002;
constexpr uint32_t ES_MULTILINE   = 0x00000004;
constexpr uint32_t ES_UPPERCASE   = 0x00000008;
constexpr uint32_t ES_LOWERCASE   = 0x00000010;
constexpr uint32_t ES_PASSWORD    = 0x00000020;
constexpr uint32_t ES_AUTOVSCROLL = 0x00000040;
constexpr uint32_t ES_AUTOHSCROLL = 0x00000080;
constexpr uint32_t ES_NOHIDESEL   = 0x00000100;
constexpr uint32_t ES_OEMCONVERT  = 0x00000400;
constexpr uint32_t ES_READONLY    = 0x00000800;
constexpr uint32_t ES_WANTRETURN  = 0x00001000;

// Edit control messages (WM_USER based, unlike Win32)
constexpr uint16_t EM_GETSEL              = 0x0400;
constexpr uint16_t EM_SETSEL              = 0x0401;
constexpr uint16_t EM_GETRECT             = 0x0402;
constexpr uint16_t EM_SETRECT             = 0x0403;
constexpr uint16_t EM_SETRECTNP           = 0x0404;
constexpr uint16_t EM_SCROLL              = 0x0405;  // undocumented
constexpr uint16_t EM_LINESCROLL          = 0x0406;
constexpr uint16_t EM_GETMODIFY           = 0x0408;
constexpr uint16_t EM_SETMODIFY           = 0x0409;
constexpr uint16_t EM_GETLINECOUNT        = 0x040A;
constexpr uint16_t EM_LINEINDEX           = 0x040B;
constexpr uint16_t EM_SETHANDLE           = 0x040C;
constexpr uint16_t EM_GETHANDLE           = 0x040D;
constexpr uint16_t EM_GETTHUMB            = 0x040E;  // undocumented
constexpr uint16_t EM_LINELENGTH          = 0x0411;
constexpr uint16_t EM_REPLACESEL          = 0x0412;
constexpr uint16_t EM_SETFONT             = 0x0413;
constexpr uint16_t EM_GETLINE             = 0x0414;
constexpr uint16_t EM_LIMITTEXT           = 0x0415;
constexpr uint16_t EM_CANUNDO             = 0x0416;
constexpr uint16_t EM_UNDO                = 0x0417;
constexpr uint16_t EM_FMTLINES            = 0x0418;
constexpr uint16_t EM_LINEFROMCHAR        = 0x0419;
constexpr uint16_t EM_SETWORDBREAK        = 0x041A;
constexpr uint16_t EM_SETTABSTOPS         = 0x041B;
constexpr uint16_t EM_SETPASSWORDCHAR     = 0x041C;
constexpr uint16_t EM_EMPTYUNDOBUFFER     = 0x041D;
constexpr uint16_t EM_GETFIRSTVISIBLELINE = 0x041E;
constexpr uint16_t EM_SETREADONLY         = 0x041F;
constexpr uint16_t EM_SETWORDBREAKPROC    = 0x0420;
constexpr uint16_t EM_GETWORDBREAKPROC    = 0x0421;
constexpr uint16_t EM_GETPASSWORDCHAR     = 0x0422;
constexpr uint16_t EM_MSGMAX              = 0x0423;  // undocumented

// Edit control word-break codes
constexpr uint16_t WB_LEFT        = 0x0000;
constexpr uint16_t WB_RIGHT       = 0x0001;
constexpr uint16_t WB_ISDELIMITER = 0x0002;

// Edit control notifications
constexpr uint16_t EN_SETFOCUS  = 0x0100;
constexpr uint16_t EN_KILLFOCUS = 0x0200;
constexpr uint16_t EN_CHANGE    = 0x0300;
constexpr uint16_t EN_UPDATE    = 0x0400;
constexpr uint16_t EN_ERRSPACE  = 0x0500;
constexpr uint16_t EN_MAXTEXT   = 0x0501;
constexpr uint16_t EN_HSCROLL   = 0x0601;
constexpr uint16_t EN_VSCROLL   = 0x0602;

// Scroll bar control styles
constexpr uint32_t SBS_HORZ                    = 0x00000000;
constexpr uint32_t SBS_VERT                    = 0x00000001;
constexpr uint32_t SBS_TOPALIGN                = 0x00000002;
constexpr uint32_t SBS_LEFTALIGN               = 0x00000002;
constexpr uint32_t SBS_SIZEBOXTOPLEFTALIGN     = 0x00000002;
constexpr uint32_t SBS_BOTTOMALIGN             = 0x00000004;
constexpr uint32_t SBS_RIGHTALIGN              = 0x00000004;
constexpr uint32_t SBS_SIZEBOXBOTTOMRIGHTALIGN = 0x00000004;
constexpr uint32_t SBS_SIZEBOX                 = 0x00000008;

// List box styles
constexpr uint32_t LBS_NOTIFY            = 0x00000001;
constexpr uint32_t LBS_SORT              = 0x00000002;
constexpr uint32_t LBS_NOREDRAW          = 0x00000004;
constexpr uint32_t LBS_MULTIPLESEL       = 0x00000008;
constexpr uint32_t LBS_OWNERDRAWFIXED    = 0x00000010;
constexpr uint32_t LBS_OWNERDRAWVARIABLE = 0x00000020;
constexpr uint32_t LBS_HASSTRINGS        = 0x00000040;
constexpr uint32_t LBS_USETABSTOPS       = 0x00000080;
constexpr uint32_t LBS_NOINTEGRALHEIGHT  = 0x00000100;
constexpr uint32_t LBS_MULTICOLUMN       = 0x00000200;
constexpr uint32_t LBS_WANTKEYBOARDINPUT = 0x00000400;
constexpr uint32_t LBS_EXTENDEDSEL       = 0x00000800;
constexpr uint32_t LBS_DISABLENOSCROLL   = 0x00001000;
constexpr uint32_t LBS_STANDARD          = 0x00A00003;

// List box messages (WM_USER based, unlike Win32) and results. LB_ERR and LB_ERRSPACE are
// message results, so they are 32-bit -1 and -2.
constexpr uint16_t LB_OKAY                = 0x0000;
constexpr uint16_t LB_CTLCODE             = 0x0000;
constexpr uint16_t LB_ADDSTRING           = 0x0401;
constexpr uint16_t LB_INSERTSTRING        = 0x0402;
constexpr uint16_t LB_DELETESTRING        = 0x0403;
constexpr uint16_t LB_RESETCONTENT        = 0x0405;
constexpr uint16_t LB_SETSEL              = 0x0406;
constexpr uint16_t LB_SETCURSEL           = 0x0407;
constexpr uint16_t LB_GETSEL              = 0x0408;
constexpr uint16_t LB_GETCURSEL           = 0x0409;
constexpr uint16_t LB_GETTEXT             = 0x040A;
constexpr uint16_t LB_GETTEXTLEN          = 0x040B;
constexpr uint16_t LB_GETCOUNT            = 0x040C;
constexpr uint16_t LB_SELECTSTRING        = 0x040D;
constexpr uint16_t LB_DIR                 = 0x040E;
constexpr uint16_t LB_GETTOPINDEX         = 0x040F;
constexpr uint16_t LB_FINDSTRING          = 0x0410;
constexpr uint16_t LB_GETSELCOUNT         = 0x0411;
constexpr uint16_t LB_GETSELITEMS         = 0x0412;
constexpr uint16_t LB_SETTABSTOPS         = 0x0413;
constexpr uint16_t LB_GETHORIZONTALEXTENT = 0x0414;
constexpr uint16_t LB_SETHORIZONTALEXTENT = 0x0415;
constexpr uint16_t LB_SETCOLUMNWIDTH      = 0x0416;
constexpr uint16_t LB_ADDFILE             = 0x0417;  // undocumented
constexpr uint16_t LB_SETTOPINDEX         = 0x0418;
constexpr uint16_t LB_GETITEMRECT         = 0x0419;
constexpr uint16_t LB_GETITEMDATA         = 0x041A;
constexpr uint16_t LB_SETITEMDATA         = 0x041B;
constexpr uint16_t LB_SELITEMRANGE        = 0x041C;
constexpr uint16_t LB_SETANCHORINDEX      = 0x041D;  // undocumented
constexpr uint16_t LB_GETANCHORINDEX      = 0x041E;  // undocumented
constexpr uint16_t LB_SETCARETINDEX       = 0x041F;
constexpr uint16_t LB_GETCARETINDEX       = 0x0420;
constexpr uint16_t LB_SETITEMHEIGHT       = 0x0421;
constexpr uint16_t LB_GETITEMHEIGHT       = 0x0422;
constexpr uint16_t LB_FINDSTRINGEXACT     = 0x0423;
constexpr uint16_t LBCB_CARETON           = 0x0424;  // undocumented
constexpr uint16_t LBCB_CARETOFF          = 0x0425;  // undocumented
constexpr uint16_t LB_MSGMAX              = 0x0426;  // undocumented
constexpr uint32_t LB_ERRSPACE            = 0xFFFFFFFE;
constexpr uint32_t LB_ERR                 = 0xFFFFFFFF;

// List box notifications
constexpr uint16_t LBN_SELCHANGE = 0x0001;
constexpr uint16_t LBN_DBLCLK    = 0x0002;
constexpr uint16_t LBN_SELCANCEL = 0x0003;
constexpr uint16_t LBN_SETFOCUS  = 0x0004;
constexpr uint16_t LBN_KILLFOCUS = 0x0005;
constexpr uint16_t LBN_ERRSPACE  = 0xFFFE;

// Directory listing attributes (LB_DIR, CB_DIR, DlgDirList)
constexpr uint16_t DDL_READWRITE   = 0x0000;
constexpr uint16_t DDL_READONLY    = 0x0001;
constexpr uint16_t DDL_HIDDEN      = 0x0002;
constexpr uint16_t DDL_SYSTEM      = 0x0004;
constexpr uint16_t DDL_DIRECTORY   = 0x0010;
constexpr uint16_t DDL_ARCHIVE     = 0x0020;
constexpr uint16_t DDL_POSTMSGS    = 0x2000;
constexpr uint16_t DDL_DRIVES      = 0x4000;
constexpr uint16_t DDL_EXCLUSIVE   = 0x8000;
constexpr uint16_t LBD_UPPERCASE   = 0x8001;  // undocumented
constexpr uint16_t LBD_SIZE        = 0x8002;  // undocumented
constexpr uint16_t LBD_DATE        = 0x8004;  // undocumented
constexpr uint16_t LBD_TIME        = 0x8008;  // undocumented
constexpr uint16_t LBD_ATTRIBUTE   = 0x8010;  // undocumented
constexpr uint16_t LBD_FULLDETAILS = 0x801E;  // undocumented
constexpr uint16_t LBD_SENDDETAILS = 0x8020;  // undocumented
constexpr uint16_t DDL_VALID       = 0xE03F;  // undocumented

// Combo box styles
constexpr uint32_t CBS_SIMPLE            = 0x00000001;
constexpr uint32_t CBS_DROPDOWN          = 0x00000002;
constexpr uint32_t CBS_DROPDOWNLIST      = 0x00000003;
constexpr uint32_t CBS_OWNERDRAWFIXED    = 0x00000010;
constexpr uint32_t CBS_OWNERDRAWVARIABLE = 0x00000020;
constexpr uint32_t CBS_AUTOHSCROLL       = 0x00000040;
constexpr uint32_t CBS_OEMCONVERT        = 0x00000080;
constexpr uint32_t CBS_SORT              = 0x00000100;
constexpr uint32_t CBS_HASSTRINGS        = 0x00000200;
constexpr uint32_t CBS_NOINTEGRALHEIGHT  = 0x00000400;
constexpr uint32_t CBS_DISABLENOSCROLL   = 0x00000800;

// Combo box messages (WM_USER based, unlike Win32) and results. CB_ERR and CB_ERRSPACE are
// message results, so they are 32-bit -1 and -2.
constexpr uint16_t CB_OKAY                  = 0x0000;
constexpr uint16_t CB_GETEDITSEL            = 0x0400;
constexpr uint16_t CB_LIMITTEXT             = 0x0401;
constexpr uint16_t CB_SETEDITSEL            = 0x0402;
constexpr uint16_t CB_ADDSTRING             = 0x0403;
constexpr uint16_t CB_DELETESTRING          = 0x0404;
constexpr uint16_t CB_DIR                   = 0x0405;
constexpr uint16_t CB_GETCOUNT              = 0x0406;
constexpr uint16_t CB_GETCURSEL             = 0x0407;
constexpr uint16_t CB_GETLBTEXT             = 0x0408;
constexpr uint16_t CB_GETLBTEXTLEN          = 0x0409;
constexpr uint16_t CB_INSERTSTRING          = 0x040A;
constexpr uint16_t CB_RESETCONTENT          = 0x040B;
constexpr uint16_t CB_FINDSTRING            = 0x040C;
constexpr uint16_t CB_SELECTSTRING          = 0x040D;
constexpr uint16_t CB_SETCURSEL             = 0x040E;
constexpr uint16_t CB_SHOWDROPDOWN          = 0x040F;
constexpr uint16_t CB_GETITEMDATA           = 0x0410;
constexpr uint16_t CB_SETITEMDATA           = 0x0411;
constexpr uint16_t CB_GETDROPPEDCONTROLRECT = 0x0412;
constexpr uint16_t CB_SETITEMHEIGHT         = 0x0413;
constexpr uint16_t CB_GETITEMHEIGHT         = 0x0414;
constexpr uint16_t CB_SETEXTENDEDUI         = 0x0415;
constexpr uint16_t CB_GETEXTENDEDUI         = 0x0416;
constexpr uint16_t CB_GETDROPPEDSTATE       = 0x0417;
constexpr uint16_t CB_FINDSTRINGEXACT       = 0x0418;
constexpr uint16_t CB_MSGMAX                = 0x0419;  // undocumented
constexpr uint32_t CB_ERRSPACE              = 0xFFFFFFFE;
constexpr uint32_t CB_ERR                   = 0xFFFFFFFF;

// Combo box notifications
constexpr uint16_t CBN_SELCHANGE    = 0x0001;
constexpr uint16_t CBN_DBLCLK       = 0x0002;
constexpr uint16_t CBN_SETFOCUS     = 0x0003;
constexpr uint16_t CBN_KILLFOCUS    = 0x0004;
constexpr uint16_t CBN_EDITCHANGE   = 0x0005;
constexpr uint16_t CBN_EDITUPDATE   = 0x0006;
constexpr uint16_t CBN_DROPDOWN     = 0x0007;
constexpr uint16_t CBN_CLOSEUP      = 0x0008;
constexpr uint16_t CBN_SELENDOK     = 0x0009;
constexpr uint16_t CBN_SELENDCANCEL = 0x000A;
constexpr uint16_t CBN_ERRSPACE     = 0xFFFF;

// Owner-draw types, actions and states
constexpr uint16_t ODT_MENU       = 0x0001;
constexpr uint16_t ODA_DRAWENTIRE = 0x0001;
constexpr uint16_t ODS_SELECTED   = 0x0001;
constexpr uint16_t ODT_LISTBOX    = 0x0002;
constexpr uint16_t ODA_SELECT     = 0x0002;
constexpr uint16_t ODS_GRAYED     = 0x0002;
constexpr uint16_t ODT_COMBOBOX   = 0x0003;
constexpr uint16_t ODT_BUTTON     = 0x0004;
constexpr uint16_t ODA_FOCUS      = 0x0004;
constexpr uint16_t ODS_DISABLED   = 0x0004;
constexpr uint16_t ODS_CHECKED    = 0x0008;
constexpr uint16_t ODS_FOCUS      = 0x0010;

// Custom control interface
constexpr uint16_t CCINFOORD  = 0x0002;
constexpr uint16_t CCSTYLEORD = 0x0003;
constexpr uint16_t CCFLAGSORD = 0x0004;
constexpr uint16_t CTLTYPES   = 0x000C;
constexpr uint16_t CTLCLASS   = 0x0014;
constexpr uint16_t CTLDESCR   = 0x0016;
constexpr uint16_t CTLTITLE   = 0x005E;

// ========================================================================================
// GDI
// ========================================================================================

// Region results and combine modes. ERROR is the failing region result.
constexpr uint16_t ERROR                 = 0x0000;
constexpr uint16_t NULLREGION            = 0x0001;
constexpr uint16_t RGN_AND               = 0x0001;
constexpr uint16_t CP_REGION             = 0x0002;
constexpr uint16_t SIMPLEREGION          = 0x0002;
constexpr uint16_t RGN_OR                = 0x0002;
constexpr uint16_t COMPLEXREGION         = 0x0003;
constexpr uint16_t RGN_XOR               = 0x0003;
constexpr uint16_t RGN_DIFF              = 0x0004;
constexpr uint16_t RGN_COPY              = 0x0005;
constexpr uint16_t META_INVERTREGION     = 0x012A;
constexpr uint16_t META_PAINTREGION      = 0x012B;
constexpr uint16_t META_SELECTCLIPREGION = 0x012C;
constexpr uint16_t META_FILLREGION       = 0x0228;
constexpr uint16_t META_FRAMEREGION      = 0x0429;
constexpr uint16_t META_CREATEREGION     = 0x06FF;

// Mapping modes
constexpr uint16_t MM_TEXT        = 0x0001;
constexpr uint16_t MM_LOMETRIC    = 0x0002;
constexpr uint16_t MM_HIMETRIC    = 0x0003;
constexpr uint16_t MM_LOENGLISH   = 0x0004;
constexpr uint16_t MM_HIENGLISH   = 0x0005;
constexpr uint16_t MM_TWIPS       = 0x0006;
constexpr uint16_t MM_ISOTROPIC   = 0x0007;
constexpr uint16_t MM_ANISOTROPIC = 0x0008;

// Coordinate modes
constexpr uint16_t ABSOLUTE = 0x0001;
constexpr uint16_t RELATIVE = 0x0002;

// Binary raster operations
constexpr uint16_t R2_BLACK       = 0x0001;
constexpr uint16_t R2_NOTMERGEPEN = 0x0002;
constexpr uint16_t R2_MASKNOTPEN  = 0x0003;
constexpr uint16_t R2_NOTCOPYPEN  = 0x0004;
constexpr uint16_t R2_MASKPENNOT  = 0x0005;
constexpr uint16_t R2_NOT         = 0x0006;
constexpr uint16_t R2_XORPEN      = 0x0007;
constexpr uint16_t R2_NOTMASKPEN  = 0x0008;
constexpr uint16_t R2_MASKPEN     = 0x0009;
constexpr uint16_t R2_NOTXORPEN   = 0x000A;
constexpr uint16_t R2_NOP         = 0x000B;
constexpr uint16_t R2_MERGENOTPEN = 0x000C;
constexpr uint16_t R2_COPYPEN     = 0x000D;
constexpr uint16_t R2_MERGEPENNOT = 0x000E;
constexpr uint16_t R2_MERGEPEN    = 0x000F;
constexpr uint16_t R2_WHITE       = 0x0010;

// Ternary raster operations
constexpr uint32_t BLACKNESS   = 0x00000042;
constexpr uint32_t NOTSRCERASE = 0x001100A6;
constexpr uint32_t NOTSRCCOPY  = 0x00330008;
constexpr uint32_t SRCERASE    = 0x00440328;
constexpr uint32_t DSTINVERT   = 0x00550009;
constexpr uint32_t PATINVERT   = 0x005A0049;
constexpr uint32_t SRCINVERT   = 0x00660046;
constexpr uint32_t SRCAND      = 0x008800C6;
constexpr uint32_t MERGEPAINT  = 0x00BB0226;
constexpr uint32_t MERGECOPY   = 0x00C000CA;
constexpr uint32_t SRCCOPY     = 0x00CC0020;
constexpr uint32_t SRCPAINT    = 0x00EE0086;
constexpr uint32_t PATCOPY     = 0x00F00021;
constexpr uint32_t PATPAINT    = 0x00FB0A09;
constexpr uint32_t WHITENESS   = 0x00FF0062;

// StretchBlt modes
constexpr uint16_t BLACKONWHITE        = 0x0001;
constexpr uint16_t STRETCH_ANDSCANS    = 0x0001;
constexpr uint16_t WHITEONBLACK        = 0x0002;
constexpr uint16_t STRETCH_ORSCANS     = 0x0002;
constexpr uint16_t COLORONCOLOR        = 0x0003;
constexpr uint16_t STRETCH_DELETESCANS = 0x0003;

// Polygon fill modes
constexpr uint16_t ALTERNATE = 0x0001;
constexpr uint16_t WINDING   = 0x0002;

// Flood fill modes
constexpr uint16_t FLOODFILLBORDER  = 0x0000;
constexpr uint16_t FLOODFILLSURFACE = 0x0001;

// Pen styles
constexpr uint16_t PS_SOLID       = 0x0000;
constexpr uint16_t PS_DASH        = 0x0001;
constexpr uint16_t PS_DOT         = 0x0002;
constexpr uint16_t PS_DASHDOT     = 0x0003;
constexpr uint16_t PS_DASHDOTDOT  = 0x0004;
constexpr uint16_t PS_NULL        = 0x0005;
constexpr uint16_t PS_INSIDEFRAME = 0x0006;

// Brush styles
constexpr uint16_t BS_SOLID      = 0x0000;
constexpr uint16_t BS_NULL       = 0x0001;
constexpr uint16_t BS_HOLLOW     = 0x0001;
constexpr uint16_t BS_HATCHED    = 0x0002;
constexpr uint16_t BS_PATTERN    = 0x0003;
constexpr uint16_t BS_INDEXED    = 0x0004;
constexpr uint16_t BS_DIBPATTERN = 0x0005;

// Hatch styles
constexpr uint16_t HS_HORIZONTAL = 0x0000;
constexpr uint16_t HS_VERTICAL   = 0x0001;
constexpr uint16_t HS_FDIAGONAL  = 0x0002;
constexpr uint16_t HS_BDIAGONAL  = 0x0003;
constexpr uint16_t HS_CROSS      = 0x0004;
constexpr uint16_t HS_DIAGCROSS  = 0x0005;

// Object types for EnumObjects
constexpr uint16_t OBJ_PEN   = 0x0001;
constexpr uint16_t OBJ_BRUSH = 0x0002;

// Stock objects
constexpr uint16_t WHITE_BRUSH         = 0x0000;
constexpr uint16_t GDIOBJ_PEN          = 0x0001;  // undocumented
constexpr uint16_t LTGRAY_BRUSH        = 0x0001;
constexpr uint16_t GDIOBJ_BRUSH        = 0x0002;  // undocumented
constexpr uint16_t GRAY_BRUSH          = 0x0002;
constexpr uint16_t GDIOBJ_FONT         = 0x0003;  // undocumented
constexpr uint16_t DKGRAY_BRUSH        = 0x0003;
constexpr uint16_t BLACK_BRUSH         = 0x0004;
constexpr uint16_t NULL_BRUSH          = 0x0005;
constexpr uint16_t HOLLOW_BRUSH        = 0x0005;
constexpr uint16_t WHITE_PEN           = 0x0006;
constexpr uint16_t BLACK_PEN           = 0x0007;
constexpr uint16_t RT_FONT             = 0x0008;
constexpr uint16_t NULL_PEN            = 0x0008;
constexpr uint16_t OEM_FIXED_FONT      = 0x000A;
constexpr uint16_t ANSI_FIXED_FONT     = 0x000B;
constexpr uint16_t ANSI_VAR_FONT       = 0x000C;
constexpr uint16_t SYSTEM_FONT         = 0x000D;
constexpr uint16_t DEVICE_DEFAULT_FONT = 0x000E;
constexpr uint16_t DEFAULT_PALETTE     = 0x000F;
constexpr uint16_t SYSTEM_FIXED_FONT   = 0x0010;

// Object type codes
constexpr uint16_t GDIOBJ_PALETTE    = 0x0004;  // undocumented
constexpr uint16_t GDIOBJ_BITMAP     = 0x0005;  // undocumented
constexpr uint16_t GDIOBJ_RGN        = 0x0006;  // undocumented
constexpr uint16_t GDIOBJ_DC         = 0x0007;  // undocumented
constexpr uint16_t GDIOBJ_IC         = 0x0008;  // undocumented
constexpr uint16_t GDIOBJ_DISABLEDDC = 0x0009;  // undocumented
constexpr uint16_t GDIOBJ_METADC     = 0x000A;  // undocumented
constexpr uint16_t GDIOBJ_METAFILE   = 0x000B;  // undocumented

// Text output
constexpr uint16_t ETO_GRAYED  = 0x0001;
constexpr uint16_t ETO_OPAQUE  = 0x0002;
constexpr uint16_t ETO_CLIPPED = 0x0004;

// DrawText formats
constexpr uint16_t DT_TOP             = 0x0000;
constexpr uint16_t DT_LEFT            = 0x0000;
constexpr uint16_t DT_CENTER          = 0x0001;
constexpr uint16_t DT_RIGHT           = 0x0002;
constexpr uint16_t DT_VCENTER         = 0x0004;
constexpr uint16_t DT_BOTTOM          = 0x0008;
constexpr uint16_t DT_WORDBREAK       = 0x0010;
constexpr uint16_t DT_SINGLELINE      = 0x0020;
constexpr uint16_t DT_EXPANDTABS      = 0x0040;
constexpr uint16_t DT_TABSTOP         = 0x0080;
constexpr uint16_t DT_NOCLIP          = 0x0100;
constexpr uint16_t DT_EXTERNALLEADING = 0x0200;
constexpr uint16_t DT_CALCRECT        = 0x0400;
constexpr uint16_t DT_NOPREFIX        = 0x0800;
constexpr uint16_t DT_INTERNAL        = 0x1000;
constexpr uint16_t DT_VALID           = 0x1FFF;  // undocumented

// Background modes
constexpr uint16_t TRANSPARENT  = 0x0001;
constexpr uint16_t OPAQUE       = 0x0002;
constexpr uint16_t TRANSPARENT1 = 0x0003;  // undocumented

// Text alignment
constexpr uint16_t TA_NOUPDATECP = 0x0000;
constexpr uint16_t TA_LEFT       = 0x0000;
constexpr uint16_t TA_TOP        = 0x0000;
constexpr uint16_t TA_UPDATECP   = 0x0001;
constexpr uint16_t TA_RIGHT      = 0x0002;
constexpr uint16_t TA_CENTER     = 0x0006;
constexpr uint16_t TA_BOTTOM     = 0x0008;
constexpr uint16_t TA_BASELINE   = 0x0018;

// Mapper flags
constexpr uint16_t ASPECT_FILTERING = 0x0001;

// LOGFONT: sizes, weight
constexpr uint16_t LF_FACESIZE     = 0x0020;
constexpr uint16_t LF_FULLFACESIZE = 0x0040;
constexpr uint16_t FW_DONTCARE     = 0x0000;
constexpr uint16_t FW_THIN         = 0x0064;
constexpr uint16_t FW_EXTRALIGHT   = 0x00C8;
constexpr uint16_t FW_ULTRALIGHT   = 0x00C8;
constexpr uint16_t FW_LIGHT        = 0x012C;
constexpr uint16_t FW_NORMAL       = 0x0190;
constexpr uint16_t FW_REGULAR      = 0x0190;
constexpr uint16_t FW_MEDIUM       = 0x01F4;
constexpr uint16_t FW_SEMIBOLD     = 0x0258;
constexpr uint16_t FW_DEMIBOLD     = 0x0258;
constexpr uint16_t FW_BOLD         = 0x02BC;
constexpr uint16_t FW_EXTRABOLD    = 0x0320;
constexpr uint16_t FW_ULTRABOLD    = 0x0320;
constexpr uint16_t FW_HEAVY        = 0x0384;
constexpr uint16_t FW_BLACK        = 0x0384;

// LOGFONT: character sets
constexpr uint16_t ANSI_CHARSET        = 0x0000;
constexpr uint16_t DEFAULT_CHARSET     = 0x0001;
constexpr uint16_t SYMBOL_CHARSET      = 0x0002;
constexpr uint16_t SHIFTJIS_CHARSET    = 0x0080;
constexpr uint16_t HANGEUL_CHARSET     = 0x0081;
constexpr uint16_t CHINESEBIG5_CHARSET = 0x0088;
constexpr uint16_t OEM_CHARSET         = 0x00FF;

// LOGFONT: output precision, clipping, quality
constexpr uint16_t OUT_DEFAULT_PRECIS    = 0x0000;
constexpr uint16_t OUT_STRING_PRECIS     = 0x0001;
constexpr uint16_t OUT_CHARACTER_PRECIS  = 0x0002;
constexpr uint16_t OUT_STROKE_PRECIS     = 0x0003;
constexpr uint16_t OUT_TT_PRECIS         = 0x0004;
constexpr uint16_t OUT_DEVICE_PRECIS     = 0x0005;
constexpr uint16_t OUT_RASTER_PRECIS     = 0x0006;
constexpr uint16_t OUT_TT_ONLY_PRECIS    = 0x0007;
constexpr uint16_t CLIP_DEFAULT_PRECIS   = 0x0000;
constexpr uint16_t CLIP_CHARACTER_PRECIS = 0x0001;
constexpr uint16_t CLIP_STROKE_PRECIS    = 0x0002;
constexpr uint16_t CLIP_MASK             = 0x000F;
constexpr uint16_t CLIP_LH_ANGLES        = 0x0010;
constexpr uint16_t CLIP_TT_ALWAYS        = 0x0020;
constexpr uint16_t CLIP_EMBEDDED         = 0x0080;
constexpr uint16_t CLIP_TO_PATH          = 0x1001;
constexpr uint16_t DEFAULT_QUALITY       = 0x0000;
constexpr uint16_t DRAFT_QUALITY         = 0x0001;
constexpr uint16_t PROOF_QUALITY         = 0x0002;

// LOGFONT: pitch and family
constexpr uint16_t DEFAULT_PITCH    = 0x0000;
constexpr uint16_t FIXED_PITCH      = 0x0001;
constexpr uint16_t VARIABLE_PITCH   = 0x0002;
constexpr uint16_t FF_DONTCARE      = 0x0000;
constexpr uint16_t FF_ROMAN         = 0x0010;
constexpr uint16_t FF_SWISS         = 0x0020;
constexpr uint16_t FF_MODERN        = 0x0030;
constexpr uint16_t FF_SCRIPT        = 0x0040;
constexpr uint16_t FF_DECORATIVE    = 0x0050;
constexpr uint16_t TMPF_FIXED_PITCH = 0x0001;

// TEXTMETRIC pitch bits and NEWTEXTMETRIC flags. TMPF_FIXED_PITCH set means the font is NOT
// fixed pitch.
constexpr uint16_t TMPF_VECTOR   = 0x0002;
constexpr uint16_t TMPF_TRUETYPE = 0x0004;
constexpr uint16_t TMPF_DEVICE   = 0x0008;

// NEWTEXTMETRIC ntmFlags
constexpr uint32_t NTM_ITALIC  = 0x00000001;
constexpr uint32_t NTM_BOLD    = 0x00000020;
constexpr uint32_t NTM_REGULAR = 0x00000040;

// Font enumeration types
constexpr uint16_t RASTER_FONTTYPE   = 0x0001;
constexpr uint16_t DEVICE_FONTTYPE   = 0x0002;
constexpr uint16_t TRUETYPE_FONTTYPE = 0x0004;

// Glyph outlines and TrueType status
constexpr uint16_t GGO_METRICS     = 0x0000;
constexpr uint16_t GGO_BITMAP      = 0x0001;
constexpr uint16_t TT_PRIM_LINE    = 0x0001;
constexpr uint16_t TT_AVAILABLE    = 0x0001;
constexpr uint16_t GGO_NATIVE      = 0x0002;
constexpr uint16_t TT_PRIM_QSPLINE = 0x0002;
constexpr uint16_t TT_ENABLED      = 0x0002;
constexpr uint16_t TT_POLYGON_TYPE = 0x0018;

// DIB compression, colour use, creation
constexpr uint32_t BI_RGB   = 0x00000000;
constexpr uint32_t BI_RLE8  = 0x00000001;
constexpr uint32_t BI_RLE4  = 0x00000002;
constexpr uint32_t CBM_INIT = 0x00000004;

// DIB colour table use
constexpr uint16_t DIB_RGB_COLORS = 0x0000;
constexpr uint16_t DIB_PAL_COLORS = 0x0001;

// Palettes
constexpr uint16_t PC_RESERVED     = 0x0001;
constexpr uint16_t SYSPAL_STATIC   = 0x0001;
constexpr uint16_t PC_EXPLICIT     = 0x0002;
constexpr uint16_t SYSPAL_NOSTATIC = 0x0002;
constexpr uint16_t PC_NOCOLLAPSE   = 0x0004;

// SetBoundsRect flags
constexpr uint16_t DCB_RESET      = 0x0001;
constexpr uint16_t DCB_ACCUMULATE = 0x0002;
constexpr uint16_t DCB_DIRTY      = 0x0002;
constexpr uint16_t DCB_SET        = 0x0003;
constexpr uint16_t DCB_ENABLE     = 0x0004;
constexpr uint16_t DCB_DISABLE    = 0x0008;
constexpr uint16_t DCB_WINDOWMGR  = 0x8000;  // undocumented

// DC hook codes
constexpr uint16_t DCHC_INVALIDVISRGN    = 0x0001;  // undocumented
constexpr uint16_t DCHF_INVALIDATEVISRGN = 0x0001;  // undocumented
constexpr uint16_t DCHC_DELETEDC         = 0x0002;  // undocumented
constexpr uint16_t DCHF_VALIDATEVISRGN   = 0x0002;  // undocumented

// GetDeviceCaps indexes
constexpr uint16_t DRIVERVERSION   = 0x0000;
constexpr uint16_t TECHNOLOGY      = 0x0002;
constexpr uint16_t HORZSIZE        = 0x0004;
constexpr uint16_t VERTSIZE        = 0x0006;
constexpr uint16_t HORZRES         = 0x0008;
constexpr uint16_t VERTRES         = 0x000A;
constexpr uint16_t BITSPIXEL       = 0x000C;
constexpr uint16_t PLANES          = 0x000E;
constexpr uint16_t NUMBRUSHES      = 0x0010;
constexpr uint16_t NUMPENS         = 0x0012;
constexpr uint16_t NUMMARKERS      = 0x0014;
constexpr uint16_t NUMFONTS        = 0x0016;
constexpr uint16_t NUMCOLORS       = 0x0018;
constexpr uint16_t PDEVICESIZE     = 0x001A;
constexpr uint16_t CURVECAPS       = 0x001C;
constexpr uint16_t LINECAPS        = 0x001E;
constexpr uint16_t POLYGONALCAPS   = 0x0020;
constexpr uint16_t TEXTCAPS        = 0x0022;
constexpr uint16_t CLIPCAPS        = 0x0024;
constexpr uint16_t RASTERCAPS      = 0x0026;
constexpr uint16_t ASPECTX         = 0x0028;
constexpr uint16_t ASPECTY         = 0x002A;
constexpr uint16_t ASPECTXY        = 0x002C;
constexpr uint16_t LOGPIXELSX      = 0x0058;
constexpr uint16_t LOGPIXELSY      = 0x005A;
constexpr uint16_t NUMRESERVED     = 0x006A;
constexpr uint16_t COLORRES        = 0x006C;
constexpr uint16_t EXT_DEVICE_CAPS = 0x1003;

// GetDeviceCaps: driver transparency index and values
constexpr uint16_t NEWTRANSPARENT  = 0x0003;
constexpr uint16_t QUERYROPSUPPORT = 0x0028;
constexpr uint16_t SELECTDIB       = 0x0029;
constexpr uint16_t CAPS1           = 0x005E;
constexpr uint16_t C1_TRANSPARENT  = 0x0001;

// TECHNOLOGY values
constexpr uint16_t DT_PLOTTER    = 0x0000;
constexpr uint16_t DT_RASDISPLAY = 0x0001;
constexpr uint16_t DT_RASPRINTER = 0x0002;
constexpr uint16_t DT_RASCAMERA  = 0x0003;
constexpr uint16_t DT_CHARSTREAM = 0x0004;
constexpr uint16_t DT_METAFILE   = 0x0005;
constexpr uint16_t DT_DISPFILE   = 0x0006;

// CURVECAPS bits
constexpr uint16_t CC_NONE       = 0x0000;
constexpr uint16_t CC_CIRCLES    = 0x0001;
constexpr uint16_t CC_PIE        = 0x0002;
constexpr uint16_t CC_CHORD      = 0x0004;
constexpr uint16_t CC_ELLIPSES   = 0x0008;
constexpr uint16_t CC_WIDE       = 0x0010;
constexpr uint16_t CC_STYLED     = 0x0020;
constexpr uint16_t CC_WIDESTYLED = 0x0040;
constexpr uint16_t CC_INTERIORS  = 0x0080;
constexpr uint16_t CC_ROUNDRECT  = 0x0100;

// LINECAPS bits
constexpr uint16_t LC_NONE       = 0x0000;
constexpr uint16_t LC_POLYLINE   = 0x0002;
constexpr uint16_t LC_MARKER     = 0x0004;
constexpr uint16_t LC_POLYMARKER = 0x0008;
constexpr uint16_t LC_WIDE       = 0x0010;
constexpr uint16_t LC_STYLED     = 0x0020;
constexpr uint16_t LC_WIDESTYLED = 0x0040;
constexpr uint16_t LC_INTERIORS  = 0x0080;

// POLYGONALCAPS bits
constexpr uint16_t PC_NONE        = 0x0000;
constexpr uint16_t PC_POLYGON     = 0x0001;
constexpr uint16_t PC_RECTANGLE   = 0x0002;
constexpr uint16_t PC_WINDPOLYGON = 0x0004;
constexpr uint16_t PC_SCANLINE    = 0x0008;
constexpr uint16_t PC_WIDE        = 0x0010;
constexpr uint16_t PC_STYLED      = 0x0020;
constexpr uint16_t PC_WIDESTYLED  = 0x0040;
constexpr uint16_t PC_INTERIORS   = 0x0080;

// TEXTCAPS bits
constexpr uint16_t TC_OP_CHARACTER = 0x0001;
constexpr uint16_t TC_OP_STROKE    = 0x0002;
constexpr uint16_t TC_CP_STROKE    = 0x0004;
constexpr uint16_t TC_CR_90        = 0x0008;
constexpr uint16_t TC_CR_ANY       = 0x0010;
constexpr uint16_t TC_SF_X_YINDEP  = 0x0020;
constexpr uint16_t TC_SA_DOUBLE    = 0x0040;
constexpr uint16_t TC_SA_INTEGER   = 0x0080;
constexpr uint16_t TC_SA_CONTIN    = 0x0100;
constexpr uint16_t TC_EA_DOUBLE    = 0x0200;
constexpr uint16_t TC_IA_ABLE      = 0x0400;
constexpr uint16_t TC_UA_ABLE      = 0x0800;
constexpr uint16_t TC_SO_ABLE      = 0x1000;
constexpr uint16_t TC_RA_ABLE      = 0x2000;
constexpr uint16_t TC_VA_ABLE      = 0x4000;
constexpr uint16_t TC_RESERVED     = 0x8000;

// CLIPCAPS bits
constexpr uint16_t CP_NONE      = 0x0000;
constexpr uint16_t CP_RECTANGLE = 0x0001;

// RASTERCAPS bits
constexpr uint16_t RC_BITBLT       = 0x0001;
constexpr uint16_t RC_BANDING      = 0x0002;
constexpr uint16_t RC_SCALING      = 0x0004;
constexpr uint16_t RC_BITMAP64     = 0x0008;
constexpr uint16_t RC_GDI20_OUTPUT = 0x0010;
constexpr uint16_t RC_GDI20_STATE  = 0x0020;
constexpr uint16_t RC_SAVEBITMAP   = 0x0040;
constexpr uint16_t RC_DI_BITMAP    = 0x0080;
constexpr uint16_t RC_PALETTE      = 0x0100;
constexpr uint16_t RC_DIBTODEV     = 0x0200;
constexpr uint16_t RC_BIGFONT      = 0x0400;
constexpr uint16_t RC_STRETCHBLT   = 0x0800;
constexpr uint16_t RC_FLOODFILL    = 0x1000;
constexpr uint16_t RC_STRETCHDIB   = 0x2000;
constexpr uint16_t RC_OP_DX_OUTPUT = 0x4000;
constexpr uint16_t RC_DEVBITS      = 0x8000;

// Metafile record functions. The high byte is the parameter word count for the fixed-size records.
constexpr uint16_t META_SAVEDC                = 0x001E;
constexpr uint16_t META_REALIZEPALETTE        = 0x0035;
constexpr uint16_t META_SETPALENTRIES         = 0x0037;
constexpr uint16_t META_STARTPAGE             = 0x004F;
constexpr uint16_t META_ENDPAGE               = 0x0050;
constexpr uint16_t META_ABORTDOC              = 0x0052;
constexpr uint16_t META_ENDDOC                = 0x005E;
constexpr uint16_t META_CREATEPALETTE         = 0x00F7;
constexpr uint16_t META_CREATEBRUSH           = 0x00F8;
constexpr uint16_t META_SETBKMODE             = 0x0102;
constexpr uint16_t META_SETMAPMODE            = 0x0103;
constexpr uint16_t META_SETROP2               = 0x0104;
constexpr uint16_t META_SETRELABS             = 0x0105;
constexpr uint16_t META_SETPOLYFILLMODE       = 0x0106;
constexpr uint16_t META_SETSTRETCHBLTMODE     = 0x0107;
constexpr uint16_t META_SETTEXTCHAREXTRA      = 0x0108;
constexpr uint16_t META_RESTOREDC             = 0x0127;
constexpr uint16_t META_SELECTOBJECT          = 0x012D;
constexpr uint16_t META_SETTEXTALIGN          = 0x012E;
constexpr uint16_t META_RESIZEPALETTE         = 0x0139;
constexpr uint16_t META_DIBCREATEPATTERNBRUSH = 0x0142;
constexpr uint16_t META_RESETDC               = 0x014C;
constexpr uint16_t META_STARTDOC              = 0x014D;
constexpr uint16_t META_DELETEOBJECT          = 0x01F0;
constexpr uint16_t META_CREATEPATTERNBRUSH    = 0x01F9;
constexpr uint16_t META_SETBKCOLOR            = 0x0201;
constexpr uint16_t META_SETTEXTCOLOR          = 0x0209;
constexpr uint16_t META_SETTEXTJUSTIFICATION  = 0x020A;
constexpr uint16_t META_SETWINDOWORG          = 0x020B;
constexpr uint16_t META_SETWINDOWEXT          = 0x020C;
constexpr uint16_t META_SETVIEWPORTORG        = 0x020D;
constexpr uint16_t META_SETVIEWPORTEXT        = 0x020E;
constexpr uint16_t META_OFFSETWINDOWORG       = 0x020F;
constexpr uint16_t META_OFFSETVIEWPORTORG     = 0x0211;
constexpr uint16_t META_LINETO                = 0x0213;
constexpr uint16_t META_MOVETO                = 0x0214;
constexpr uint16_t META_OFFSETCLIPRGN         = 0x0220;
constexpr uint16_t META_SETMAPPERFLAGS        = 0x0231;
constexpr uint16_t META_SELECTPALETTE         = 0x0234;
constexpr uint16_t META_CREATEPENINDIRECT     = 0x02FA;
constexpr uint16_t META_CREATEFONTINDIRECT    = 0x02FB;
constexpr uint16_t META_CREATEBRUSHINDIRECT   = 0x02FC;
constexpr uint16_t META_CREATEBITMAPINDIRECT  = 0x02FD;
constexpr uint16_t META_POLYGON               = 0x0324;
constexpr uint16_t META_POLYLINE              = 0x0325;
constexpr uint16_t META_SCALEWINDOWEXT        = 0x0410;
constexpr uint16_t META_SCALEVIEWPORTEXT      = 0x0412;
constexpr uint16_t META_EXCLUDECLIPRECT       = 0x0415;
constexpr uint16_t META_INTERSECTCLIPRECT     = 0x0416;
constexpr uint16_t META_ELLIPSE               = 0x0418;
constexpr uint16_t META_FLOODFILL             = 0x0419;
constexpr uint16_t META_RECTANGLE             = 0x041B;
constexpr uint16_t META_SETPIXEL              = 0x041F;
constexpr uint16_t META_ANIMATEPALETTE        = 0x0436;
constexpr uint16_t META_TEXTOUT               = 0x0521;
constexpr uint16_t META_POLYPOLYGON           = 0x0538;
constexpr uint16_t META_EXTFLOODFILL          = 0x0548;
constexpr uint16_t META_ROUNDRECT             = 0x061C;
constexpr uint16_t META_PATBLT                = 0x061D;
constexpr uint16_t META_ESCAPE                = 0x0626;
constexpr uint16_t META_DRAWTEXT              = 0x062F;
constexpr uint16_t META_CREATEBITMAP          = 0x06FE;
constexpr uint16_t META_ARC                   = 0x0817;
constexpr uint16_t META_PIE                   = 0x081A;
constexpr uint16_t META_CHORD                 = 0x0830;
constexpr uint16_t META_BITBLT                = 0x0922;
constexpr uint16_t META_DIBBITBLT             = 0x0940;
constexpr uint16_t META_EXTTEXTOUT            = 0x0A32;
constexpr uint16_t META_STRETCHBLT            = 0x0B23;
constexpr uint16_t META_DIBSTRETCHBLT         = 0x0B41;
constexpr uint16_t META_SETDIBTODEV           = 0x0D33;
constexpr uint16_t META_STRETCHDIB            = 0x0F43;

// ========================================================================================
// Printing
// ========================================================================================

// Escape functions
constexpr uint16_t NEWFRAME               = 0x0001;
constexpr uint16_t ABORTDOC               = 0x0002;
constexpr uint16_t NEXTBAND               = 0x0003;
constexpr uint16_t SETCOLORTABLE          = 0x0004;
constexpr uint16_t GETCOLORTABLE          = 0x0005;
constexpr uint16_t FLUSHOUTPUT            = 0x0006;
constexpr uint16_t DRAFTMODE              = 0x0007;
constexpr uint16_t QUERYESCSUPPORT        = 0x0008;
constexpr uint16_t SETABORTPROC           = 0x0009;
constexpr uint16_t STARTDOC               = 0x000A;
constexpr uint16_t ENDDOC                 = 0x000B;
constexpr uint16_t GETPHYSPAGESIZE        = 0x000C;
constexpr uint16_t GETPRINTINGOFFSET      = 0x000D;
constexpr uint16_t GETSCALINGFACTOR       = 0x000E;
constexpr uint16_t MFCOMMENT              = 0x000F;
constexpr uint16_t GETPENWIDTH            = 0x0010;
constexpr uint16_t SETCOPYCOUNT           = 0x0011;
constexpr uint16_t SELECTPAPERSOURCE      = 0x0012;
constexpr uint16_t DEVICEDATA             = 0x0013;
constexpr uint16_t PASSTHROUGH            = 0x0013;
constexpr uint16_t GETTECHNOLGY           = 0x0014;
constexpr uint16_t GETTECHNOLOGY          = 0x0014;
constexpr uint16_t SETLINECAP             = 0x0015;
constexpr uint16_t SETLINEJOIN            = 0x0016;
constexpr uint16_t SETMITERLIMIT          = 0x0017;
constexpr uint16_t BANDINFO               = 0x0018;
constexpr uint16_t DRAWPATTERNRECT        = 0x0019;
constexpr uint16_t GETVECTORPENSIZE       = 0x001A;
constexpr uint16_t GETVECTORBRUSHSIZE     = 0x001B;
constexpr uint16_t ENABLEDUPLEX           = 0x001C;
constexpr uint16_t GETSETPAPERBINS        = 0x001D;
constexpr uint16_t GETSETPRINTORIENT      = 0x001E;
constexpr uint16_t ENUMPAPERBINS          = 0x001F;
constexpr uint16_t SETDIBSCALING          = 0x0020;
constexpr uint16_t EPSPRINTING            = 0x0021;
constexpr uint16_t ENUMPAPERMETRICS       = 0x0022;
constexpr uint16_t GETSETPAPERMETRICS     = 0x0023;
constexpr uint16_t POSTSCRIPT_DATA        = 0x0025;
constexpr uint16_t POSTSCRIPT_IGNORE      = 0x0026;
constexpr uint16_t MOUSETRAILS            = 0x0027;
constexpr uint16_t GETEXTENDEDTEXTMETRICS = 0x0100;
constexpr uint16_t GETEXTENTTABLE         = 0x0101;
constexpr uint16_t GETPAIRKERNTABLE       = 0x0102;
constexpr uint16_t GETTRACKKERNTABLE      = 0x0103;
constexpr uint16_t EXTTEXTOUT             = 0x0200;
constexpr uint16_t GETFACENAME            = 0x0201;
constexpr uint16_t ENABLERELATIVEWIDTHS   = 0x0300;
constexpr uint16_t ENABLEPAIRKERNING      = 0x0301;
constexpr uint16_t SETKERNTRACK           = 0x0302;
constexpr uint16_t SETALLJUSTVALUES       = 0x0303;
constexpr uint16_t SETCHARSET             = 0x0304;
constexpr uint16_t STRETCHBLT             = 0x0800;
constexpr uint16_t GETSETSCREENPARAMS     = 0x0C00;
constexpr uint16_t BEGIN_PATH             = 0x1000;
constexpr uint16_t END_PATH               = 0x1002;
constexpr uint16_t RESTORE_CTM            = 0x1004;
constexpr uint16_t SAVE_CTM               = 0x1005;
constexpr uint16_t SET_ARC_DIRECTION      = 0x1006;
constexpr uint16_t SET_BACKGROUND_COLOR   = 0x1007;
constexpr uint16_t SET_POLY_MODE          = 0x1008;
constexpr uint16_t SET_SCREEN_ANGLE       = 0x1009;
constexpr uint16_t SET_SPREAD             = 0x100A;
constexpr uint16_t TRANSFORM_CTM          = 0x100B;
constexpr uint16_t SET_CLIP_BOX           = 0x100C;
constexpr uint16_t SET_BOUNDS             = 0x100D;

// Spooler results. Negative results as 16-bit patterns.
constexpr uint16_t PR_JOBSTATUS   = 0x0000;
constexpr uint16_t SP_NOTREPORTED = 0x4000;
constexpr uint16_t SP_OUTOFMEMORY = 0xFFFB;
constexpr uint16_t SP_OUTOFDISK   = 0xFFFC;
constexpr uint16_t SP_USERABORT   = 0xFFFD;
constexpr uint16_t SP_APPABORT    = 0xFFFE;
constexpr uint16_t SP_ERROR       = 0xFFFF;

// Printer driver interface and DEVMODE
constexpr uint16_t USA_COUNTRYCODE            = 0x0001;
constexpr uint16_t CCHDEVICENAME              = 0x0020;
constexpr uint16_t CCHPAPERNAME               = 0x0040;
constexpr uint16_t DM_ORIENTATION             = 0x0001;
constexpr uint16_t DM_UPDATE                  = 0x0001;
constexpr uint16_t DM_OUT_DEFAULT             = 0x0001;
constexpr uint16_t DM_PAPERSIZE               = 0x0002;
constexpr uint16_t DM_COPY                    = 0x0002;
constexpr uint16_t DM_OUT_BUFFER              = 0x0002;
constexpr uint16_t DM_PAPERLENGTH             = 0x0004;
constexpr uint16_t DM_PROMPT                  = 0x0004;
constexpr uint16_t DM_IN_PROMPT               = 0x0004;
constexpr uint16_t DM_PAPERWIDTH              = 0x0008;
constexpr uint16_t DM_MODIFY                  = 0x0008;
constexpr uint16_t DM_IN_BUFFER               = 0x0008;
constexpr uint16_t DM_SCALE                   = 0x0010;
constexpr uint16_t DM_COPIES                  = 0x0100;
constexpr uint16_t DM_DEFAULTSOURCE           = 0x0200;
constexpr uint16_t DM_SPECVERSION             = 0x030A;
constexpr uint16_t DM_PRINTQUALITY            = 0x0400;
constexpr uint16_t DM_COLOR                   = 0x0800;
constexpr uint16_t DM_DUPLEX                  = 0x1000;
constexpr uint16_t DM_YRESOLUTION             = 0x2000;
constexpr uint16_t DM_TTOPTION                = 0x4000;
constexpr uint16_t DMORIENT_PORTRAIT          = 0x0001;
constexpr uint16_t DMORIENT_LANDSCAPE         = 0x0002;
constexpr uint16_t DMPAPER_FIRST              = 0x0001;
constexpr uint16_t DMPAPER_LETTER             = 0x0001;
constexpr uint16_t DMPAPER_LETTERSMALL        = 0x0002;
constexpr uint16_t DMPAPER_TABLOID            = 0x0003;
constexpr uint16_t DMPAPER_LEDGER             = 0x0004;
constexpr uint16_t DMPAPER_LEGAL              = 0x0005;
constexpr uint16_t DMPAPER_STATEMENT          = 0x0006;
constexpr uint16_t DMPAPER_EXECUTIVE          = 0x0007;
constexpr uint16_t DMPAPER_A3                 = 0x0008;
constexpr uint16_t DMPAPER_A4                 = 0x0009;
constexpr uint16_t DMPAPER_A4SMALL            = 0x000A;
constexpr uint16_t DMPAPER_A5                 = 0x000B;
constexpr uint16_t DMPAPER_B4                 = 0x000C;
constexpr uint16_t DMPAPER_B5                 = 0x000D;
constexpr uint16_t DMPAPER_FOLIO              = 0x000E;
constexpr uint16_t DMPAPER_QUARTO             = 0x000F;
constexpr uint16_t DMPAPER_10X14              = 0x0010;
constexpr uint16_t DMPAPER_11X17              = 0x0011;
constexpr uint16_t DMPAPER_NOTE               = 0x0012;
constexpr uint16_t DMPAPER_ENV_9              = 0x0013;
constexpr uint16_t DMPAPER_ENV_10             = 0x0014;
constexpr uint16_t DMPAPER_ENV_11             = 0x0015;
constexpr uint16_t DMPAPER_ENV_12             = 0x0016;
constexpr uint16_t DMPAPER_ENV_14             = 0x0017;
constexpr uint16_t DMPAPER_CSHEET             = 0x0018;
constexpr uint16_t DMPAPER_DSHEET             = 0x0019;
constexpr uint16_t DMPAPER_ESHEET             = 0x001A;
constexpr uint16_t DMPAPER_ENV_DL             = 0x001B;
constexpr uint16_t DMPAPER_ENV_C5             = 0x001C;
constexpr uint16_t DMPAPER_ENV_C3             = 0x001D;
constexpr uint16_t DMPAPER_ENV_C4             = 0x001E;
constexpr uint16_t DMPAPER_ENV_C6             = 0x001F;
constexpr uint16_t DMPAPER_ENV_C65            = 0x0020;
constexpr uint16_t DMPAPER_ENV_B4             = 0x0021;
constexpr uint16_t DMPAPER_ENV_B5             = 0x0022;
constexpr uint16_t DMPAPER_ENV_B6             = 0x0023;
constexpr uint16_t DMPAPER_ENV_ITALY          = 0x0024;
constexpr uint16_t DMPAPER_ENV_MONARCH        = 0x0025;
constexpr uint16_t DMPAPER_ENV_PERSONAL       = 0x0026;
constexpr uint16_t DMPAPER_FANFOLD_US         = 0x0027;
constexpr uint16_t DMPAPER_FANFOLD_STD_GERMAN = 0x0028;
constexpr uint16_t DMPAPER_FANFOLD_LGL_GERMAN = 0x0029;
constexpr uint16_t DMPAPER_LAST               = 0x0029;
constexpr uint16_t DMPAPER_USER               = 0x0100;
constexpr uint16_t DMBIN_FIRST                = 0x0001;
constexpr uint16_t DMBIN_UPPER                = 0x0001;
constexpr uint16_t DMBIN_ONLYONE              = 0x0001;
constexpr uint16_t DMBIN_LOWER                = 0x0002;
constexpr uint16_t DMBIN_MIDDLE               = 0x0003;
constexpr uint16_t DMBIN_MANUAL               = 0x0004;
constexpr uint16_t DMBIN_ENVELOPE             = 0x0005;
constexpr uint16_t DMBIN_ENVMANUAL            = 0x0006;
constexpr uint16_t DMBIN_AUTO                 = 0x0007;
constexpr uint16_t DMBIN_TRACTOR              = 0x0008;
constexpr uint16_t DMBIN_SMALLFMT             = 0x0009;
constexpr uint16_t DMBIN_LARGEFMT             = 0x000A;
constexpr uint16_t DMBIN_LARGECAPACITY        = 0x000B;
constexpr uint16_t DMBIN_CASSETTE             = 0x000E;
constexpr uint16_t DMBIN_LAST                 = 0x000E;
constexpr uint16_t DMBIN_USER                 = 0x0100;
constexpr uint16_t DMRES_HIGH                 = 0xFFFC;
constexpr uint16_t DMRES_MEDIUM               = 0xFFFD;
constexpr uint16_t DMRES_LOW                  = 0xFFFE;
constexpr uint16_t DMRES_DRAFT                = 0xFFFF;
constexpr uint16_t DMCOLOR_MONOCHROME         = 0x0001;
constexpr uint16_t DMCOLOR_COLOR              = 0x0002;
constexpr uint16_t DMDUP_SIMPLEX              = 0x0001;
constexpr uint16_t DMDUP_VERTICAL             = 0x0002;
constexpr uint16_t DMDUP_HORIZONTAL           = 0x0003;
constexpr uint16_t DMTT_BITMAP                = 0x0001;
constexpr uint16_t DMTT_DOWNLOAD              = 0x0002;
constexpr uint16_t DMTT_SUBDEV                = 0x0003;
constexpr uint16_t DC_FIELDS                  = 0x0001;
constexpr uint16_t DC_PAPERS                  = 0x0002;
constexpr uint16_t DC_PAPERSIZE               = 0x0003;
constexpr uint16_t DC_MINEXTENT               = 0x0004;
constexpr uint16_t DC_MAXEXTENT               = 0x0005;
constexpr uint16_t DC_BINS                    = 0x0006;
constexpr uint16_t DC_DUPLEX                  = 0x0007;
constexpr uint16_t DC_SIZE                    = 0x0008;
constexpr uint16_t DC_EXTRA                   = 0x0009;
constexpr uint16_t DC_VERSION                 = 0x000A;
constexpr uint16_t DC_DRIVER                  = 0x000B;
constexpr uint16_t DC_BINNAMES                = 0x000C;
constexpr uint16_t DC_ENUMRESOLUTIONS         = 0x000D;
constexpr uint16_t DC_FILEDEPENDENCIES        = 0x000E;
constexpr uint16_t DC_TRUETYPE                = 0x000F;
constexpr uint16_t DC_PAPERNAMES              = 0x0010;
constexpr uint16_t DC_ORIENTATION             = 0x0011;
constexpr uint16_t DC_COPIES                  = 0x0012;
constexpr uint16_t DCTT_BITMAP                = 0x0001;
constexpr uint16_t DCTT_DOWNLOAD              = 0x0002;
constexpr uint16_t DCTT_SUBDEV                = 0x0004;
constexpr uint16_t PROC_OLDDEVICEMODE         = 0x000D;
constexpr uint16_t PROC_EXTDEVICEMODE         = 0x005A;
constexpr uint16_t PROC_DEVICECAPABILITIES    = 0x005B;

// ========================================================================================
// Kernel
// ========================================================================================

// GetWinFlags bits
constexpr uint16_t WF_PMODE      = 0x0001;
constexpr uint16_t WF_CPU286     = 0x0002;
constexpr uint16_t WF_CPU386     = 0x0004;
constexpr uint16_t WF_CPU486     = 0x0008;
constexpr uint16_t WF_STANDARD   = 0x0010;
constexpr uint16_t WF_WIN286     = 0x0010;
constexpr uint16_t WF_ENHANCED   = 0x0020;
constexpr uint16_t WF_WIN386     = 0x0020;
constexpr uint16_t WF_CPU086     = 0x0040;
constexpr uint16_t WF_CPU186     = 0x0080;
constexpr uint16_t WF_LARGEFRAME = 0x0100;
constexpr uint16_t WF_SMALLFRAME = 0x0200;
constexpr uint16_t WF_80x87      = 0x0400;
constexpr uint16_t WF_PAGING     = 0x0800;
constexpr uint16_t WF_WLO        = 0x8000;

// GetFreeSystemResources selectors
constexpr uint16_t GFSR_SYSTEMRESOURCES = 0x0000;
constexpr uint16_t GFSR_GDIRESOURCES    = 0x0001;
constexpr uint16_t GFSR_USERRESOURCES   = 0x0002;
constexpr uint16_t GFSR_VALID           = 0x0002;  // undocumented

// Global memory flags
constexpr uint16_t GMEM_FIXED       = 0x0000;
constexpr uint16_t GMEM_MOVEABLE    = 0x0002;
constexpr uint16_t GMEM_NOCOMPACT   = 0x0010;
constexpr uint16_t GMEM_NODISCARD   = 0x0020;
constexpr uint16_t GMEM_ZEROINIT    = 0x0040;
constexpr uint16_t GPTR             = 0x0040;
constexpr uint16_t GHND             = 0x0042;
constexpr uint16_t GMEM_MODIFY      = 0x0080;
constexpr uint16_t GMEM_LOCKCOUNT   = 0x00FF;
constexpr uint16_t GMEM_DISCARDABLE = 0x0100;
constexpr uint16_t GMEM_NOT_BANKED  = 0x1000;
constexpr uint16_t GMEM_LOWER       = 0x1000;
constexpr uint16_t GMEM_SHARE       = 0x2000;
constexpr uint16_t GMEM_DDESHARE    = 0x2000;
constexpr uint16_t GMEM_NOTIFY      = 0x4000;
constexpr uint16_t GMEM_DISCARDED   = 0x4000;

// Local memory flags
constexpr uint16_t LMEM_FIXED       = 0x0000;
constexpr uint16_t NONZEROLPTR      = 0x0000;
constexpr uint16_t LNOTIFY_OUTOFMEM = 0x0000;  // undocumented
constexpr uint16_t LNOTIFY_MOVE     = 0x0001;  // undocumented
constexpr uint16_t LMEM_MOVEABLE    = 0x0002;
constexpr uint16_t NONZEROLHND      = 0x0002;
constexpr uint16_t LNOTIFY_DISCARD  = 0x0002;  // undocumented
constexpr uint16_t LMEM_NOCOMPACT   = 0x0010;
constexpr uint16_t LMEM_NODISCARD   = 0x0020;
constexpr uint16_t LMEM_ZEROINIT    = 0x0040;
constexpr uint16_t LPTR             = 0x0040;
constexpr uint16_t LHND             = 0x0042;
constexpr uint16_t LMEM_MODIFY      = 0x0080;
constexpr uint16_t LMEM_LOCKCOUNT   = 0x00FF;
constexpr uint16_t LMEM_DISCARDABLE = 0x0F00;
constexpr uint16_t LMEM_DISCARDED   = 0x4000;

// File access
constexpr uint16_t OF_READ             = 0x0000;
constexpr uint16_t OF_SHARE_COMPAT     = 0x0000;
constexpr uint16_t READ                = 0x0000;
constexpr uint16_t OF_WRITE            = 0x0001;
constexpr uint16_t WRITE               = 0x0001;
constexpr uint16_t OF_READWRITE        = 0x0002;
constexpr uint16_t READ_WRITE          = 0x0002;
constexpr uint16_t DRIVE_REMOVABLE     = 0x0002;
constexpr uint16_t DRIVE_FIXED         = 0x0003;
constexpr uint16_t DRIVE_REMOTE        = 0x0004;
constexpr uint16_t OF_SHARE_EXCLUSIVE  = 0x0010;
constexpr uint16_t OF_SHARE_DENY_WRITE = 0x0020;
constexpr uint16_t OF_SHARE_DENY_READ  = 0x0030;
constexpr uint16_t OF_SHARE_DENY_NONE  = 0x0040;
constexpr uint16_t TF_FORCEDRIVE       = 0x0080;
constexpr uint16_t OF_PARSE            = 0x0100;
constexpr uint16_t OF_DELETE           = 0x0200;
constexpr uint16_t OF_VERIFY           = 0x0400;
constexpr uint16_t OF_SEARCH           = 0x0400;
constexpr uint16_t OF_CANCEL           = 0x0800;
constexpr uint16_t OF_CREATE           = 0x1000;
constexpr uint16_t OF_PROMPT           = 0x2000;
constexpr uint16_t OF_EXIST            = 0x4000;
constexpr uint16_t OF_REOPEN           = 0x8000;
constexpr uint16_t HFILE_ERROR         = 0xFFFF;

// Resource types
constexpr uint16_t RT_CURSOR       = 0x0001;
constexpr uint16_t ORD_LANGDRIVER  = 0x0001;  // undocumented
constexpr uint16_t RT_BITMAP       = 0x0002;
constexpr uint16_t RT_ICON         = 0x0003;
constexpr uint16_t RT_MENU         = 0x0004;
constexpr uint16_t RT_DIALOG       = 0x0005;
constexpr uint16_t RT_STRING       = 0x0006;
constexpr uint16_t RT_FONTDIR      = 0x0007;
constexpr uint16_t RT_ACCELERATOR  = 0x0009;
constexpr uint16_t RT_RCDATA       = 0x000A;
constexpr uint16_t DIFFERENCE      = 0x000B;  // undocumented
constexpr uint16_t RT_GROUP_CURSOR = 0x000C;
constexpr uint16_t RT_GROUP_ICON   = 0x000E;

// Error mode and instance errors
constexpr uint16_t WEP_FREE_DLL           = 0x0000;
constexpr uint16_t SEM_FAILCRITICALERRORS = 0x0001;
constexpr uint16_t WEP_SYSTEM_EXIT        = 0x0001;
constexpr uint16_t SEM_NOGPFAULTERRORBOX  = 0x0002;
constexpr uint16_t HINSTANCE_ERROR        = 0x0020;
constexpr uint16_t SEM_NOOPENFILEERRORBOX = 0x8000;

// Parameter validation and fatal error codes
constexpr uint16_t ERO_PARAM_ERROR_BREAK = 0x0001;  // undocumented
constexpr uint16_t ERR_GALLOC            = 0x0001;
constexpr uint16_t ERO_BUFFER_FILL       = 0x0002;  // undocumented
constexpr uint16_t ERR_GREALLOC          = 0x0002;
constexpr uint16_t ERR_GLOCK             = 0x0003;
constexpr uint16_t ERR_LALLOC            = 0x0004;
constexpr uint16_t ERR_LREALLOC          = 0x0005;
constexpr uint16_t ERR_LLOCK             = 0x0006;
constexpr uint16_t ERR_ALLOCRES          = 0x0007;
constexpr uint16_t ERR_LOCKRES           = 0x0008;
constexpr uint16_t ERR_LOADMODULE        = 0x0009;
constexpr uint16_t ERR_SIZE_SHIFT        = 0x000C;  // undocumented
constexpr uint16_t ERR_CREATEDLG         = 0x0040;
constexpr uint16_t ERR_CREATEDLG2        = 0x0041;
constexpr uint16_t ERR_REGISTERCLASS     = 0x0042;
constexpr uint16_t ERR_DCBUSY            = 0x0043;
constexpr uint16_t ERR_CREATEWND         = 0x0044;
constexpr uint16_t ERR_STRUCEXTRA        = 0x0045;
constexpr uint16_t ERR_LOADSTR           = 0x0046;
constexpr uint16_t ERR_LOADMENU          = 0x0047;
constexpr uint16_t ERR_NESTEDBEGINPAINT  = 0x0048;
constexpr uint16_t ERR_BADINDEX          = 0x0049;
constexpr uint16_t ERR_CREATEMENU        = 0x004A;
constexpr uint16_t ERR_CREATEDC          = 0x0080;
constexpr uint16_t ERR_CREATEMETA        = 0x0081;
constexpr uint16_t ERR_DELOBJSELECTED    = 0x0082;
constexpr uint16_t ERR_SELBITMAP         = 0x0083;
constexpr uint16_t ERR_TYPE_MASK         = 0x0FFF;  // undocumented
constexpr uint16_t ERR_BYTE              = 0x1000;
constexpr uint16_t ERR_WORD              = 0x2000;
constexpr uint16_t ERR_SIZE_MASK         = 0x3000;
constexpr uint16_t ERR_DWORD             = 0x3000;
constexpr uint16_t ERR_PARAM             = 0x4000;
constexpr uint16_t ERR_BAD_VALUE         = 0x6001;
constexpr uint16_t ERR_BAD_FLAGS         = 0x6002;
constexpr uint16_t ERR_BAD_INDEX         = 0x6003;
constexpr uint16_t ERR_BAD_SELECTOR      = 0x6009;
constexpr uint16_t ERR_BAD_HANDLE        = 0x600B;
constexpr uint16_t ERR_BAD_HINSTANCE     = 0x6020;
constexpr uint16_t ERR_BAD_HMODULE       = 0x6021;
constexpr uint16_t ERR_BAD_GLOBAL_HANDLE = 0x6022;
constexpr uint16_t ERR_BAD_LOCAL_HANDLE  = 0x6023;
constexpr uint16_t ERR_BAD_ATOM          = 0x6024;
constexpr uint16_t ERR_BAD_HFILE         = 0x6025;
constexpr uint16_t ERR_BAD_HWND          = 0x6040;
constexpr uint16_t ERR_BAD_HMENU         = 0x6041;
constexpr uint16_t ERR_BAD_HCURSOR       = 0x6042;
constexpr uint16_t ERR_BAD_HICON         = 0x6043;
constexpr uint16_t ERR_BAD_HDWP          = 0x6044;
constexpr uint16_t ERR_BAD_CID           = 0x6045;
constexpr uint16_t ERR_BAD_HDRVR         = 0x6046;
constexpr uint16_t ERR_BAD_GDI_OBJECT    = 0x6061;
constexpr uint16_t ERR_BAD_HDC           = 0x6062;
constexpr uint16_t ERR_BAD_HPEN          = 0x6063;
constexpr uint16_t ERR_BAD_HFONT         = 0x6064;
constexpr uint16_t ERR_BAD_HBRUSH        = 0x6065;
constexpr uint16_t ERR_BAD_HBITMAP       = 0x6066;
constexpr uint16_t ERR_BAD_HRGN          = 0x6067;
constexpr uint16_t ERR_BAD_HPALETTE      = 0x6068;
constexpr uint16_t ERR_BAD_HMETAFILE     = 0x6069;
constexpr uint16_t ERR_BAD_DVALUE        = 0x7004;
constexpr uint16_t ERR_BAD_DFLAGS        = 0x7005;
constexpr uint16_t ERR_BAD_DINDEX        = 0x7006;
constexpr uint16_t ERR_BAD_PTR           = 0x7007;
constexpr uint16_t ERR_BAD_FUNC_PTR      = 0x7008;
constexpr uint16_t ERR_BAD_STRING_PTR    = 0x700A;
constexpr uint16_t ERR_BAD_COORDS        = 0x7060;
constexpr uint16_t ERR_WARNING           = 0x8000;
constexpr uint16_t ERR_FLAGS_MASK        = 0xC000;  // undocumented

// Debug support
constexpr uint16_t DBF_TRACE             = 0x0000;
constexpr uint16_t WDI_OPTIONS           = 0x0001;
constexpr uint16_t DBO_CHECKHEAP         = 0x0001;
constexpr uint16_t DBF_KRN_MEMMAN        = 0x0001;
constexpr uint16_t WDI_FILTER            = 0x0002;
constexpr uint16_t DBF_KRN_LOADMODULE    = 0x0002;
constexpr uint16_t WDI_ALLOCBREAK        = 0x0004;
constexpr uint16_t DBO_BUFFERFILL        = 0x0004;
constexpr uint16_t DBF_KRN_SEGMENTLOAD   = 0x0004;
constexpr uint16_t WDI_VALID             = 0x0007;  // undocumented
constexpr uint16_t DBF_APPLICATION       = 0x0008;
constexpr uint16_t DBO_DISABLEGPTRAPPING = 0x0010;
constexpr uint16_t DBF_DRIVER            = 0x0010;
constexpr uint16_t DBO_CHECKFREE         = 0x0020;
constexpr uint16_t DBF_PENWIN            = 0x0020;
constexpr uint16_t DBF_MMSYSTEM          = 0x0040;
constexpr uint16_t DBGFILL_STACK         = 0x00F7;  // undocumented
constexpr uint16_t DBGFILL_BUFFER        = 0x00F9;  // undocumented
constexpr uint16_t DBGFILL_FREE          = 0x00FB;  // undocumented
constexpr uint16_t DBGFILL_ALLOC         = 0x00FD;  // undocumented
constexpr uint16_t DBO_INT3BREAK         = 0x0100;
constexpr uint16_t DBO_NOFATALBREAK      = 0x0400;
constexpr uint16_t DBF_GDI               = 0x0400;
constexpr uint16_t DBO_NOERRORBREAK      = 0x0800;
constexpr uint16_t DBF_USER              = 0x0800;
constexpr uint16_t DBO_WARNINGBREAK      = 0x1000;
constexpr uint16_t DBF_KERNEL            = 0x1000;
constexpr uint16_t DBO_TRACEBREAK        = 0x2000;
constexpr uint16_t DBF_FILTERMASK        = 0x3FFF;  // undocumented
constexpr uint16_t DBF_WARNING           = 0x4000;
constexpr uint16_t DBO_SILENT            = 0x8000;
constexpr uint16_t DBF_ERROR             = 0x8000;
constexpr uint16_t DBF_FATAL             = 0xC000;
constexpr uint16_t DBF_SEVMASK           = 0xC000;  // undocumented

// Task compatibility flags
constexpr uint32_t GACF_IGNORENODISCARD    = 0x00000001;  // undocumented
constexpr uint32_t GACF_FORCETEXTBAND      = 0x00000002;  // undocumented
constexpr uint32_t GACF_ONELANDGRXBAND     = 0x00000004;  // undocumented
constexpr uint32_t GACF_IGNORETOPMOST      = 0x00000008;  // undocumented
constexpr uint32_t GACF_CALLTTDEVICE       = 0x00000010;  // undocumented
constexpr uint32_t GACF_MULTIPLEBANDS      = 0x00000020;  // undocumented
constexpr uint32_t GACF_ALWAYSSENDNCPAINT  = 0x00000040;  // undocumented
constexpr uint32_t GACF_EDITSETTEXTMUNGE   = 0x00000080;  // undocumented
constexpr uint32_t GACF_MOREEXTRAWNDWORDS  = 0x00000100;  // undocumented
constexpr uint32_t GACF_TTIGNORERASTERDUPE = 0x00000200;  // undocumented
constexpr uint32_t GACF_HACKWINFLAGS       = 0x00000400;  // undocumented
constexpr uint32_t GACF_DELAYHWHNDSHAKECHK = 0x00000800;  // undocumented
constexpr uint32_t GACF_ENUMHELVNTMSRMN    = 0x00001000;  // undocumented
constexpr uint32_t GACF_ENUMTTNOTDEVICE    = 0x00002000;  // undocumented
constexpr uint32_t GACF_SUBTRACTCLIPSIBS   = 0x00004000;  // undocumented
constexpr uint32_t GACF_FORCETTGRAPHICS    = 0x00008000;  // undocumented
constexpr uint32_t GACF_NOHRGN1            = 0x00010000;  // undocumented
constexpr uint32_t GACF_NCCALCSIZEONMOVE   = 0x00020000;  // undocumented
constexpr uint32_t GACF_SENDMENUDBLCLK     = 0x00040000;  // undocumented
constexpr uint32_t GACF_30AVGWIDTH         = 0x00080000;  // undocumented

// Network (WNet) results
constexpr uint16_t WN_SUCCESS           = 0x0000;
constexpr uint16_t WN_NOT_SUPPORTED     = 0x0001;
constexpr uint16_t WN_NET_ERROR         = 0x0002;
constexpr uint16_t WN_MORE_DATA         = 0x0003;
constexpr uint16_t WN_BAD_POINTER       = 0x0004;
constexpr uint16_t WN_BAD_VALUE         = 0x0005;
constexpr uint16_t WN_BAD_PASSWORD      = 0x0006;
constexpr uint16_t WN_ACCESS_DENIED     = 0x0007;
constexpr uint16_t WN_FUNCTION_BUSY     = 0x0008;
constexpr uint16_t WN_WINDOWS_ERROR     = 0x0009;
constexpr uint16_t WN_BAD_USER          = 0x000A;
constexpr uint16_t WN_OUT_OF_MEMORY     = 0x000B;
constexpr uint16_t WN_CANCEL            = 0x000C;
constexpr uint16_t WN_CONTINUE          = 0x000D;
constexpr uint16_t WN_NOT_CONNECTED     = 0x0030;
constexpr uint16_t WN_OPEN_FILES        = 0x0031;
constexpr uint16_t WN_BAD_NETNAME       = 0x0032;
constexpr uint16_t WN_BAD_LOCALNAME     = 0x0033;
constexpr uint16_t WN_ALREADY_CONNECTED = 0x0034;
constexpr uint16_t WN_DEVICE_ERROR      = 0x0035;
constexpr uint16_t WN_CONNECTION_CLOSED = 0x0036;

// System modal and task queue states
constexpr uint16_t SDS_MENU        = 0x0001;
constexpr uint16_t SDS_SYSMODAL    = 0x0002;
constexpr uint16_t SDS_NOTASKQUEUE = 0x0004;
constexpr uint16_t SDS_DIALOG      = 0x0008;
constexpr uint16_t SDS_TASKLOCKED  = 0x0010;

// Installable drivers
constexpr uint16_t DRVCNF_CANCEL         = 0x0000;
constexpr uint16_t GND_FORWARD           = 0x0000;
constexpr uint16_t DRV_LOAD              = 0x0001;
constexpr uint16_t DRVCNF_OK             = 0x0001;
constexpr uint16_t DRVEA_NORMALEXIT      = 0x0001;
constexpr uint16_t GND_FIRSTINSTANCEONLY = 0x0001;
constexpr uint16_t DRV_ENABLE            = 0x0002;
constexpr uint16_t DRVCNF_RESTART        = 0x0002;
constexpr uint16_t DRVEA_ABNORMALEXIT    = 0x0002;
constexpr uint16_t GND_REVERSE           = 0x0002;
constexpr uint16_t DRV_OPEN              = 0x0003;
constexpr uint16_t GND_VALID             = 0x0003;  // undocumented
constexpr uint16_t DRV_CLOSE             = 0x0004;
constexpr uint16_t DRV_DISABLE           = 0x0005;
constexpr uint16_t DRV_FREE              = 0x0006;
constexpr uint16_t DRV_CONFIGURE         = 0x0007;
constexpr uint16_t DRV_QUERYCONFIGURE    = 0x0008;
constexpr uint16_t DRV_INSTALL           = 0x0009;
constexpr uint16_t DRV_REMOVE            = 0x000A;
constexpr uint16_t DRV_EXITSESSION       = 0x000B;
constexpr uint16_t DRV_EXITAPPLICATION   = 0x000C;
constexpr uint16_t DRV_POWER             = 0x000F;
constexpr uint16_t DRV_RESERVED          = 0x0800;
constexpr uint16_t DRV_USER              = 0x4000;

// Header version
constexpr uint16_t WINVER = 0x030A;  // undocumented

// ========================================================================================
// Comm
// ========================================================================================

// Parity and stop bits
constexpr uint16_t NOPARITY     = 0x0000;
constexpr uint16_t ONESTOPBIT   = 0x0000;
constexpr uint16_t IGNORE       = 0x0000;
constexpr uint16_t ODDPARITY    = 0x0001;
constexpr uint16_t ONE5STOPBITS = 0x0001;
constexpr uint16_t EVENPARITY   = 0x0002;
constexpr uint16_t TWOSTOPBITS  = 0x0002;
constexpr uint16_t MARKPARITY   = 0x0003;
constexpr uint16_t SPACEPARITY  = 0x0004;
constexpr uint16_t CE_RXPARITY  = 0x0004;
constexpr uint16_t INFINITE     = 0xFFFF;

// Baud rate indexes
constexpr uint16_t CBR_110    = 0xFF10;
constexpr uint16_t CBR_300    = 0xFF11;
constexpr uint16_t CBR_600    = 0xFF12;
constexpr uint16_t CBR_1200   = 0xFF13;
constexpr uint16_t CBR_2400   = 0xFF14;
constexpr uint16_t CBR_4800   = 0xFF15;
constexpr uint16_t CBR_9600   = 0xFF16;
constexpr uint16_t CBR_14400  = 0xFF17;
constexpr uint16_t CBR_19200  = 0xFF18;
constexpr uint16_t CBR_38400  = 0xFF1B;
constexpr uint16_t CBR_56000  = 0xFF1F;
constexpr uint16_t CBR_128000 = 0xFF23;
constexpr uint16_t CBR_256000 = 0xFF27;

// Line errors (GetCommError)
constexpr uint16_t CE_RXOVER  = 0x0001;
constexpr uint16_t CE_OVERRUN = 0x0002;
constexpr uint16_t CE_FRAME   = 0x0008;
constexpr uint16_t CE_BREAK   = 0x0010;
constexpr uint16_t CE_CTSTO   = 0x0020;
constexpr uint16_t CE_DSRTO   = 0x0040;
constexpr uint16_t CE_RLSDTO  = 0x0080;
constexpr uint16_t CE_TXFULL  = 0x0100;
constexpr uint16_t CE_PTO     = 0x0200;
constexpr uint16_t CE_IOE     = 0x0400;
constexpr uint16_t CE_DNS     = 0x0800;
constexpr uint16_t CE_OOP     = 0x1000;
constexpr uint16_t CE_MODE    = 0x8000;

// OpenComm errors. Negative results as 16-bit patterns.
constexpr uint16_t IE_BAUDRATE = 0xFFF4;
constexpr uint16_t IE_BYTESIZE = 0xFFF5;
constexpr uint16_t IE_HARDWARE = 0xFFF6;
constexpr uint16_t IE_DEFAULT  = 0xFFFB;
constexpr uint16_t IE_MEMORY   = 0xFFFC;
constexpr uint16_t IE_NOPEN    = 0xFFFD;
constexpr uint16_t IE_OPEN     = 0xFFFE;
constexpr uint16_t IE_BADID    = 0xFFFF;

// Events
constexpr uint16_t EV_RXCHAR  = 0x0001;
constexpr uint16_t EV_RXFLAG  = 0x0002;
constexpr uint16_t EV_TXEMPTY = 0x0004;
constexpr uint16_t EV_CTS     = 0x0008;
constexpr uint16_t EV_DSR     = 0x0010;
constexpr uint16_t EV_RLSD    = 0x0020;
constexpr uint16_t EV_BREAK   = 0x0040;
constexpr uint16_t EV_ERR     = 0x0080;
constexpr uint16_t EV_RING    = 0x0100;
constexpr uint16_t EV_PERR    = 0x0200;
constexpr uint16_t EV_CTSS    = 0x0400;
constexpr uint16_t EV_DSRS    = 0x0800;
constexpr uint16_t EV_RLSDS   = 0x1000;
constexpr uint16_t EV_RingTe  = 0x2000;
constexpr uint16_t EV_RINGTE  = 0x2000;
constexpr uint16_t EV_VALID   = 0x3FFF;  // undocumented

// WM_COMMNOTIFY codes
constexpr uint16_t CN_RECEIVE  = 0x0001;
constexpr uint16_t CN_TRANSMIT = 0x0002;
constexpr uint16_t CN_EVENT    = 0x0004;

// EscapeCommFunction codes
constexpr uint16_t SETXOFF    = 0x0001;
constexpr uint16_t SETXON     = 0x0002;
constexpr uint16_t SETRTS     = 0x0003;
constexpr uint16_t CLRRTS     = 0x0004;
constexpr uint16_t SETDTR     = 0x0005;
constexpr uint16_t CLRDTR     = 0x0006;
constexpr uint16_t RESETDEV   = 0x0007;
constexpr uint16_t LPTx       = 0x0080;
constexpr uint16_t GETMAXLPT  = 0x0008;
constexpr uint16_t GETMAXCOM  = 0x0009;
constexpr uint16_t GETBASEIRQ = 0x000A;

// COMSTAT status bits
constexpr uint16_t CSTF_CTSHOLD  = 0x0001;
constexpr uint16_t CSTF_DSRHOLD  = 0x0002;
constexpr uint16_t CSTF_RLSDHOLD = 0x0004;
constexpr uint16_t CSTF_XOFFHOLD = 0x0008;
constexpr uint16_t CSTF_XOFFSENT = 0x0010;
constexpr uint16_t CSTF_EOF      = 0x0020;
constexpr uint16_t CSTF_TXIM     = 0x0040;

// ========================================================================================
// Sound
// ========================================================================================

// Old SOUND driver. Negative results as 16-bit patterns.
constexpr uint16_t S_PERIOD512    = 0x0000;
constexpr uint16_t S_QUEUEEMPTY   = 0x0000;
constexpr uint16_t S_NORMAL       = 0x0000;
constexpr uint16_t S_PERIOD1024   = 0x0001;
constexpr uint16_t S_THRESHOLD    = 0x0001;
constexpr uint16_t S_LEGATO       = 0x0001;
constexpr uint16_t S_PERIOD2048   = 0x0002;
constexpr uint16_t S_ALLTHRESHOLD = 0x0002;
constexpr uint16_t S_STACCATO     = 0x0002;
constexpr uint16_t S_PERIODVOICE  = 0x0003;
constexpr uint16_t S_WHITE512     = 0x0004;
constexpr uint16_t S_WHITE1024    = 0x0005;
constexpr uint16_t S_WHITE2048    = 0x0006;
constexpr uint16_t S_WHITEVOICE   = 0x0007;
constexpr uint16_t S_SERDST       = 0xFFF0;
constexpr uint16_t S_SERDSR       = 0xFFF1;
constexpr uint16_t S_SERDDR       = 0xFFF2;
constexpr uint16_t S_SERDFQ       = 0xFFF3;
constexpr uint16_t S_SERDPT       = 0xFFF4;
constexpr uint16_t S_SERDSH       = 0xFFF5;
constexpr uint16_t S_SERDMD       = 0xFFF6;
constexpr uint16_t S_SERDVL       = 0xFFF7;
constexpr uint16_t S_SERDTP       = 0xFFF8;
constexpr uint16_t S_SERDCC       = 0xFFF9;
constexpr uint16_t S_SERDLN       = 0xFFFA;
constexpr uint16_t S_SERBDNT      = 0xFFFB;
constexpr uint16_t S_SERQFUL      = 0xFFFC;
constexpr uint16_t S_SERMACT      = 0xFFFD;
constexpr uint16_t S_SEROFM       = 0xFFFE;
constexpr uint16_t S_SERDVNA      = 0xFFFF;

// ========================================================================================
// Loader and resource encodings
// ========================================================================================

// Values stored in NE files and binary resources. The headers have no public names for these;
// the names are MacWin3's own.
constexpr uint16_t RESTYPE_NAMETABLE   = 0x000F;
constexpr uint16_t RESTYPE_VERSION     = 0x0010;
constexpr uint16_t RESFLAG_MOVEABLE    = 0x0010;
constexpr uint16_t RESFLAG_PURE        = 0x0020;
constexpr uint16_t RESFLAG_PRELOAD     = 0x0040;
constexpr uint16_t RESFLAG_DISCARDABLE = 0x1000;
constexpr uint16_t ACCEL_VIRTKEY       = 0x0001;
constexpr uint16_t ACCEL_NOINVERT      = 0x0002;
constexpr uint16_t ACCEL_SHIFT         = 0x0004;
constexpr uint16_t ACCEL_CONTROL       = 0x0008;
constexpr uint16_t ACCEL_ALT           = 0x0010;
constexpr uint16_t ACCEL_LAST          = 0x0080;
constexpr uint16_t DLGITEM_BUTTON      = 0x0080;
constexpr uint16_t DLGITEM_EDIT        = 0x0081;
constexpr uint16_t DLGITEM_STATIC      = 0x0082;
constexpr uint16_t DLGITEM_LISTBOX     = 0x0083;
constexpr uint16_t DLGITEM_SCROLLBAR   = 0x0084;
constexpr uint16_t DLGITEM_COMBOBOX    = 0x0085;
constexpr uint16_t CLASSATOM_MENU      = 0x8000;
constexpr uint16_t CLASSATOM_DESKTOP   = 0x8001;
constexpr uint16_t CLASSATOM_DIALOG    = 0x8002;
constexpr uint16_t CLASSATOM_SWITCH    = 0x8003;
constexpr uint16_t CLASSATOM_ICONTITLE = 0x8004;

// WinExec, LoadLibrary and LoadModule failures. Any result below HINSTANCE_ERROR (32) is a
// failure. The names are MacWin3's own.
constexpr uint16_t LOADERR_OUT_OF_MEMORY                 = 0x0000;
constexpr uint16_t LOADERR_FILE_NOT_FOUND                = 0x0002;
constexpr uint16_t LOADERR_PATH_NOT_FOUND                = 0x0003;
constexpr uint16_t LOADERR_CANNOT_LINK_TASK              = 0x0005;
constexpr uint16_t LOADERR_LIB_MULTIPLE_DATA             = 0x0006;
constexpr uint16_t LOADERR_LOW_MEMORY                    = 0x0008;
constexpr uint16_t LOADERR_WRONG_WINDOWS_VERSION         = 0x000A;
constexpr uint16_t LOADERR_INVALID_EXE                   = 0x000B;
constexpr uint16_t LOADERR_OS2_APP                       = 0x000C;
constexpr uint16_t LOADERR_DOS4_APP                      = 0x000D;
constexpr uint16_t LOADERR_UNKNOWN_EXE_TYPE              = 0x000E;
constexpr uint16_t LOADERR_REAL_MODE_APP                 = 0x000F;
constexpr uint16_t LOADERR_SECOND_INSTANCE_MULTIPLE_DATA = 0x0010;
constexpr uint16_t LOADERR_COMPRESSED_EXE                = 0x0013;
constexpr uint16_t LOADERR_INVALID_DLL                   = 0x0014;
constexpr uint16_t LOADERR_NEEDS_WIN32                   = 0x0015;

// ========================================================================================
// COMMDLG
// ========================================================================================

// File dialogs
constexpr uint32_t OFN_SHAREWARN            = 0x00000000;
constexpr uint32_t OFN_READONLY             = 0x00000001;
constexpr uint32_t OFN_SHARENOWARN          = 0x00000001;
constexpr uint32_t OFN_OVERWRITEPROMPT      = 0x00000002;
constexpr uint32_t OFN_SHAREFALLTHROUGH     = 0x00000002;
constexpr uint32_t OFN_HIDEREADONLY         = 0x00000004;
constexpr uint32_t OFN_NOCHANGEDIR          = 0x00000008;
constexpr uint32_t OFN_SHOWHELP             = 0x00000010;
constexpr uint32_t OFN_ENABLEHOOK           = 0x00000020;
constexpr uint32_t OFN_ENABLETEMPLATE       = 0x00000040;
constexpr uint32_t OFN_ENABLETEMPLATEHANDLE = 0x00000080;
constexpr uint32_t OFN_NOVALIDATE           = 0x00000100;
constexpr uint32_t OFN_ALLOWMULTISELECT     = 0x00000200;
constexpr uint32_t OFN_EXTENSIONDIFFERENT   = 0x00000400;
constexpr uint32_t OFN_PATHMUSTEXIST        = 0x00000800;
constexpr uint32_t OFN_FILEMUSTEXIST        = 0x00001000;
constexpr uint32_t OFN_CREATEPROMPT         = 0x00002000;
constexpr uint32_t OFN_SHAREAWARE           = 0x00004000;
constexpr uint32_t OFN_NOREADONLYRETURN     = 0x00008000;
constexpr uint32_t OFN_NOTESTFILECREATE     = 0x00010000;

// Colour dialog
constexpr uint32_t CC_RGBINIT              = 0x00000001;
constexpr uint32_t CC_FULLOPEN             = 0x00000002;
constexpr uint32_t CC_PREVENTFULLOPEN      = 0x00000004;
constexpr uint32_t CC_SHOWHELP             = 0x00000008;
constexpr uint32_t CC_ENABLEHOOK           = 0x00000010;
constexpr uint32_t CC_ENABLETEMPLATE       = 0x00000020;
constexpr uint32_t CC_ENABLETEMPLATEHANDLE = 0x00000040;

// Font dialog
constexpr uint32_t CF_SCREENFONTS          = 0x00000001;
constexpr uint32_t CF_PRINTERFONTS         = 0x00000002;
constexpr uint32_t CF_BOTH                 = 0x00000003;
constexpr uint32_t CF_SHOWHELP             = 0x00000004;
constexpr uint32_t CF_ENABLEHOOK           = 0x00000008;
constexpr uint32_t CF_ENABLETEMPLATE       = 0x00000010;
constexpr uint32_t CF_ENABLETEMPLATEHANDLE = 0x00000020;
constexpr uint32_t CF_INITTOLOGFONTSTRUCT  = 0x00000040;
constexpr uint32_t CF_USESTYLE             = 0x00000080;
constexpr uint32_t CF_EFFECTS              = 0x00000100;
constexpr uint32_t CF_APPLY                = 0x00000200;
constexpr uint32_t CF_ANSIONLY             = 0x00000400;
constexpr uint32_t CF_NOVECTORFONTS        = 0x00000800;
constexpr uint32_t CF_NOOEMFONTS           = 0x00000800;
constexpr uint32_t CF_NOSIMULATIONS        = 0x00001000;
constexpr uint32_t CF_LIMITSIZE            = 0x00002000;
constexpr uint32_t CF_FIXEDPITCHONLY       = 0x00004000;
constexpr uint32_t CF_WYSIWYG              = 0x00008000;
constexpr uint32_t CF_FORCEFONTEXIST       = 0x00010000;
constexpr uint32_t CF_SCALABLEONLY         = 0x00020000;
constexpr uint32_t CF_TTONLY               = 0x00040000;
constexpr uint32_t CF_NOFACESEL            = 0x00080000;
constexpr uint32_t CF_NOSTYLESEL           = 0x00100000;
constexpr uint32_t CF_NOSIZESEL            = 0x00200000;

// Font types reported by the font dialog
constexpr uint16_t SIMULATED_FONTTYPE = 0x8000;
constexpr uint16_t PRINTER_FONTTYPE   = 0x4000;
constexpr uint16_t SCREEN_FONTTYPE    = 0x2000;
constexpr uint16_t BOLD_FONTTYPE      = 0x0100;
constexpr uint16_t ITALIC_FONTTYPE    = 0x0200;
constexpr uint16_t REGULAR_FONTTYPE   = 0x0400;

// Find and replace
constexpr uint32_t FR_DOWN                 = 0x00000001;
constexpr uint32_t FR_WHOLEWORD            = 0x00000002;
constexpr uint32_t FR_MATCHCASE            = 0x00000004;
constexpr uint32_t FR_FINDNEXT             = 0x00000008;
constexpr uint32_t FR_REPLACE              = 0x00000010;
constexpr uint32_t FR_REPLACEALL           = 0x00000020;
constexpr uint32_t FR_DIALOGTERM           = 0x00000040;
constexpr uint32_t FR_SHOWHELP             = 0x00000080;
constexpr uint32_t FR_ENABLEHOOK           = 0x00000100;
constexpr uint32_t FR_ENABLETEMPLATE       = 0x00000200;
constexpr uint32_t FR_NOUPDOWN             = 0x00000400;
constexpr uint32_t FR_NOMATCHCASE          = 0x00000800;
constexpr uint32_t FR_NOWHOLEWORD          = 0x00001000;
constexpr uint32_t FR_ENABLETEMPLATEHANDLE = 0x00002000;
constexpr uint32_t FR_HIDEUPDOWN           = 0x00004000;
constexpr uint32_t FR_HIDEMATCHCASE        = 0x00008000;
constexpr uint32_t FR_HIDEWHOLEWORD        = 0x00010000;

// Print dialog
constexpr uint32_t PD_ALLPAGES                  = 0x00000000;
constexpr uint32_t PD_SELECTION                 = 0x00000001;
constexpr uint32_t PD_PAGENUMS                  = 0x00000002;
constexpr uint32_t PD_NOSELECTION               = 0x00000004;
constexpr uint32_t PD_NOPAGENUMS                = 0x00000008;
constexpr uint32_t PD_COLLATE                   = 0x00000010;
constexpr uint32_t PD_PRINTTOFILE               = 0x00000020;
constexpr uint32_t PD_PRINTSETUP                = 0x00000040;
constexpr uint32_t PD_NOWARNING                 = 0x00000080;
constexpr uint32_t PD_RETURNDC                  = 0x00000100;
constexpr uint32_t PD_RETURNIC                  = 0x00000200;
constexpr uint32_t PD_RETURNDEFAULT             = 0x00000400;
constexpr uint32_t PD_SHOWHELP                  = 0x00000800;
constexpr uint32_t PD_ENABLEPRINTHOOK           = 0x00001000;
constexpr uint32_t PD_ENABLESETUPHOOK           = 0x00002000;
constexpr uint32_t PD_ENABLEPRINTTEMPLATE       = 0x00004000;
constexpr uint32_t PD_ENABLESETUPTEMPLATE       = 0x00008000;
constexpr uint32_t PD_ENABLEPRINTTEMPLATEHANDLE = 0x00010000;
constexpr uint32_t PD_ENABLESETUPTEMPLATEHANDLE = 0x00020000;
constexpr uint32_t PD_USEDEVMODECOPIES          = 0x00040000;
constexpr uint32_t PD_DISABLEPRINTTOFILE        = 0x00080000;
constexpr uint32_t PD_HIDEPRINTTOFILE           = 0x00100000;

// List box change codes and DEVNAMES flag
constexpr uint16_t CD_LBSELCHANGE  = 0x0000;
constexpr uint16_t CD_LBSELSUB     = 0x0001;
constexpr uint16_t CD_LBSELADD     = 0x0002;
constexpr uint16_t CD_LBSELNOITEMS = 0xFFFF;
constexpr uint16_t DN_DEFAULTPRN   = 0x0001;

// CommDlgExtendedError results
constexpr uint16_t CDERR_GENERALCODES     = 0x0000;
constexpr uint16_t CDERR_STRUCTSIZE       = 0x0001;
constexpr uint16_t CDERR_INITIALIZATION   = 0x0002;
constexpr uint16_t CDERR_NOTEMPLATE       = 0x0003;
constexpr uint16_t CDERR_NOHINSTANCE      = 0x0004;
constexpr uint16_t CDERR_LOADSTRFAILURE   = 0x0005;
constexpr uint16_t CDERR_FINDRESFAILURE   = 0x0006;
constexpr uint16_t CDERR_LOADRESFAILURE   = 0x0007;
constexpr uint16_t CDERR_LOCKRESFAILURE   = 0x0008;
constexpr uint16_t CDERR_MEMALLOCFAILURE  = 0x0009;
constexpr uint16_t CDERR_MEMLOCKFAILURE   = 0x000A;
constexpr uint16_t CDERR_NOHOOK           = 0x000B;
constexpr uint16_t CDERR_REGISTERMSGFAIL  = 0x000C;
constexpr uint16_t CDERR_DIALOGFAILURE    = 0xFFFF;
constexpr uint16_t PDERR_PRINTERCODES     = 0x1000;
constexpr uint16_t PDERR_SETUPFAILURE     = 0x1001;
constexpr uint16_t PDERR_PARSEFAILURE     = 0x1002;
constexpr uint16_t PDERR_RETDEFFAILURE    = 0x1003;
constexpr uint16_t PDERR_LOADDRVFAILURE   = 0x1004;
constexpr uint16_t PDERR_GETDEVMODEFAIL   = 0x1005;
constexpr uint16_t PDERR_INITFAILURE      = 0x1006;
constexpr uint16_t PDERR_NODEVICES        = 0x1007;
constexpr uint16_t PDERR_NODEFAULTPRN     = 0x1008;
constexpr uint16_t PDERR_DNDMMISMATCH     = 0x1009;
constexpr uint16_t PDERR_CREATEICFAILURE  = 0x100A;
constexpr uint16_t PDERR_PRINTERNOTFOUND  = 0x100B;
constexpr uint16_t PDERR_DEFAULTDIFFERENT = 0x100C;
constexpr uint16_t CFERR_CHOOSEFONTCODES  = 0x2000;
constexpr uint16_t CFERR_NOFONTS          = 0x2001;
constexpr uint16_t CFERR_MAXLESSTHANMIN   = 0x2002;
constexpr uint16_t FNERR_FILENAMECODES    = 0x3000;
constexpr uint16_t FNERR_SUBCLASSFAILURE  = 0x3001;
constexpr uint16_t FNERR_INVALIDFILENAME  = 0x3002;
constexpr uint16_t FNERR_BUFFERTOOSMALL   = 0x3003;
constexpr uint16_t FRERR_FINDREPLACECODES = 0x4000;
constexpr uint16_t FRERR_BUFFERLENGTHZERO = 0x4001;
constexpr uint16_t CCERR_CHOOSECOLORCODES = 0x5000;

// Dialog template and control ids
constexpr uint16_t ctlFirst         = 0x0400;
constexpr uint16_t ctlLast          = 0x04FF;
constexpr uint16_t psh1             = 0x0400;
constexpr uint16_t psh2             = 0x0401;
constexpr uint16_t psh3             = 0x0402;
constexpr uint16_t psh4             = 0x0403;
constexpr uint16_t psh5             = 0x0404;
constexpr uint16_t psh6             = 0x0405;
constexpr uint16_t psh7             = 0x0406;
constexpr uint16_t psh8             = 0x0407;
constexpr uint16_t psh9             = 0x0408;
constexpr uint16_t psh10            = 0x0409;
constexpr uint16_t psh11            = 0x040A;
constexpr uint16_t psh12            = 0x040B;
constexpr uint16_t psh13            = 0x040C;
constexpr uint16_t psh14            = 0x040D;
constexpr uint16_t psh15            = 0x040E;
constexpr uint16_t pshHelp          = 0x040E;
constexpr uint16_t psh16            = 0x040F;
constexpr uint16_t chx1             = 0x0410;
constexpr uint16_t chx2             = 0x0411;
constexpr uint16_t chx3             = 0x0412;
constexpr uint16_t chx4             = 0x0413;
constexpr uint16_t chx5             = 0x0414;
constexpr uint16_t chx6             = 0x0415;
constexpr uint16_t chx7             = 0x0416;
constexpr uint16_t chx8             = 0x0417;
constexpr uint16_t chx9             = 0x0418;
constexpr uint16_t chx10            = 0x0419;
constexpr uint16_t chx11            = 0x041A;
constexpr uint16_t chx12            = 0x041B;
constexpr uint16_t chx13            = 0x041C;
constexpr uint16_t chx14            = 0x041D;
constexpr uint16_t chx15            = 0x041E;
constexpr uint16_t chx16            = 0x041F;
constexpr uint16_t rad1             = 0x0420;
constexpr uint16_t rad2             = 0x0421;
constexpr uint16_t rad3             = 0x0422;
constexpr uint16_t rad4             = 0x0423;
constexpr uint16_t rad5             = 0x0424;
constexpr uint16_t rad6             = 0x0425;
constexpr uint16_t rad7             = 0x0426;
constexpr uint16_t rad8             = 0x0427;
constexpr uint16_t rad9             = 0x0428;
constexpr uint16_t rad10            = 0x0429;
constexpr uint16_t rad11            = 0x042A;
constexpr uint16_t rad12            = 0x042B;
constexpr uint16_t rad13            = 0x042C;
constexpr uint16_t rad14            = 0x042D;
constexpr uint16_t rad15            = 0x042E;
constexpr uint16_t rad16            = 0x042F;
constexpr uint16_t grp1             = 0x0430;
constexpr uint16_t grp2             = 0x0431;
constexpr uint16_t grp3             = 0x0432;
constexpr uint16_t grp4             = 0x0433;
constexpr uint16_t frm1             = 0x0434;
constexpr uint16_t frm2             = 0x0435;
constexpr uint16_t frm3             = 0x0436;
constexpr uint16_t frm4             = 0x0437;
constexpr uint16_t rct1             = 0x0438;
constexpr uint16_t rct2             = 0x0439;
constexpr uint16_t rct3             = 0x043A;
constexpr uint16_t rct4             = 0x043B;
constexpr uint16_t ico1             = 0x043C;
constexpr uint16_t ico2             = 0x043D;
constexpr uint16_t ico3             = 0x043E;
constexpr uint16_t ico4             = 0x043F;
constexpr uint16_t stc1             = 0x0440;
constexpr uint16_t stc2             = 0x0441;
constexpr uint16_t stc3             = 0x0442;
constexpr uint16_t stc4             = 0x0443;
constexpr uint16_t stc5             = 0x0444;
constexpr uint16_t stc6             = 0x0445;
constexpr uint16_t stc7             = 0x0446;
constexpr uint16_t stc8             = 0x0447;
constexpr uint16_t stc9             = 0x0448;
constexpr uint16_t stc10            = 0x0449;
constexpr uint16_t stc11            = 0x044A;
constexpr uint16_t stc12            = 0x044B;
constexpr uint16_t stc13            = 0x044C;
constexpr uint16_t stc14            = 0x044D;
constexpr uint16_t stc15            = 0x044E;
constexpr uint16_t stc16            = 0x044F;
constexpr uint16_t stc17            = 0x0450;
constexpr uint16_t stc18            = 0x0451;
constexpr uint16_t stc19            = 0x0452;
constexpr uint16_t stc20            = 0x0453;
constexpr uint16_t stc21            = 0x0454;
constexpr uint16_t stc22            = 0x0455;
constexpr uint16_t stc23            = 0x0456;
constexpr uint16_t stc24            = 0x0457;
constexpr uint16_t stc25            = 0x0458;
constexpr uint16_t stc26            = 0x0459;
constexpr uint16_t stc27            = 0x045A;
constexpr uint16_t stc28            = 0x045B;
constexpr uint16_t stc29            = 0x045C;
constexpr uint16_t stc30            = 0x045D;
constexpr uint16_t stc31            = 0x045E;
constexpr uint16_t stc32            = 0x045F;
constexpr uint16_t lst1             = 0x0460;
constexpr uint16_t lst2             = 0x0461;
constexpr uint16_t lst3             = 0x0462;
constexpr uint16_t lst4             = 0x0463;
constexpr uint16_t lst5             = 0x0464;
constexpr uint16_t lst6             = 0x0465;
constexpr uint16_t lst7             = 0x0466;
constexpr uint16_t lst8             = 0x0467;
constexpr uint16_t lst9             = 0x0468;
constexpr uint16_t lst10            = 0x0469;
constexpr uint16_t lst11            = 0x046A;
constexpr uint16_t lst12            = 0x046B;
constexpr uint16_t lst13            = 0x046C;
constexpr uint16_t lst14            = 0x046D;
constexpr uint16_t lst15            = 0x046E;
constexpr uint16_t lst16            = 0x046F;
constexpr uint16_t cmb1             = 0x0470;
constexpr uint16_t cmb2             = 0x0471;
constexpr uint16_t cmb3             = 0x0472;
constexpr uint16_t cmb4             = 0x0473;
constexpr uint16_t cmb5             = 0x0474;
constexpr uint16_t cmb6             = 0x0475;
constexpr uint16_t cmb7             = 0x0476;
constexpr uint16_t cmb8             = 0x0477;
constexpr uint16_t cmb9             = 0x0478;
constexpr uint16_t cmb10            = 0x0479;
constexpr uint16_t cmb11            = 0x047A;
constexpr uint16_t cmb12            = 0x047B;
constexpr uint16_t cmb13            = 0x047C;
constexpr uint16_t cmb14            = 0x047D;
constexpr uint16_t cmb15            = 0x047E;
constexpr uint16_t cmb16            = 0x047F;
constexpr uint16_t edt1             = 0x0480;
constexpr uint16_t edt2             = 0x0481;
constexpr uint16_t edt3             = 0x0482;
constexpr uint16_t edt4             = 0x0483;
constexpr uint16_t edt5             = 0x0484;
constexpr uint16_t edt6             = 0x0485;
constexpr uint16_t edt7             = 0x0486;
constexpr uint16_t edt8             = 0x0487;
constexpr uint16_t edt9             = 0x0488;
constexpr uint16_t edt10            = 0x0489;
constexpr uint16_t edt11            = 0x048A;
constexpr uint16_t edt12            = 0x048B;
constexpr uint16_t edt13            = 0x048C;
constexpr uint16_t edt14            = 0x048D;
constexpr uint16_t edt15            = 0x048E;
constexpr uint16_t edt16            = 0x048F;
constexpr uint16_t scr1             = 0x0490;
constexpr uint16_t scr2             = 0x0491;
constexpr uint16_t scr3             = 0x0492;
constexpr uint16_t scr4             = 0x0493;
constexpr uint16_t scr5             = 0x0494;
constexpr uint16_t scr6             = 0x0495;
constexpr uint16_t scr7             = 0x0496;
constexpr uint16_t scr8             = 0x0497;
constexpr uint16_t FILEOPENORD      = 0x0600;
constexpr uint16_t MULTIFILEOPENORD = 0x0601;
constexpr uint16_t PRINTDLGORD      = 0x0602;
constexpr uint16_t PRNSETUPDLGORD   = 0x0603;
constexpr uint16_t FINDDLGORD       = 0x0604;
constexpr uint16_t REPLACEDLGORD    = 0x0605;
constexpr uint16_t FONTDLGORD       = 0x0606;
constexpr uint16_t FORMATDLGORD31   = 0x0607;
constexpr uint16_t FORMATDLGORD30   = 0x0608;

// ========================================================================================
// SHELL
// ========================================================================================

// Registration database and ShellExecute
constexpr uint16_t ERROR_SUCCESS           = 0x0000;
constexpr uint16_t ERROR_BADDB             = 0x0001;
constexpr uint16_t ERROR_BADKEY            = 0x0002;
constexpr uint16_t ERROR_CANTOPEN          = 0x0003;
constexpr uint16_t ERROR_CANTREAD          = 0x0004;
constexpr uint16_t ERROR_CANTWRITE         = 0x0005;
constexpr uint16_t ERROR_OUTOFMEMORY       = 0x0006;
constexpr uint16_t ERROR_INVALID_PARAMETER = 0x0007;
constexpr uint16_t ERROR_ACCESS_DENIED     = 0x0008;
constexpr uint16_t REG_SZ                  = 0x0001;
constexpr uint16_t HKEY_CLASSES_ROOT       = 0x0001;
constexpr uint16_t SE_ERR_SHARE            = 0x001A;
constexpr uint16_t SE_ERR_ASSOCINCOMPLETE  = 0x001B;
constexpr uint16_t SE_ERR_DDETIMEOUT       = 0x001C;
constexpr uint16_t SE_ERR_DDEFAIL          = 0x001D;
constexpr uint16_t SE_ERR_DDEBUSY          = 0x001E;
constexpr uint16_t SE_ERR_NOASSOC          = 0x001F;

// ========================================================================================
// DDE
// ========================================================================================

// DDEML: conversation states and status
constexpr uint16_t XST_NULL           = 0x0000;
constexpr uint16_t XST_INCOMPLETE     = 0x0001;
constexpr uint16_t XST_CONNECTED      = 0x0002;
constexpr uint16_t XST_INIT1          = 0x0003;
constexpr uint16_t XST_INIT2          = 0x0004;
constexpr uint16_t XST_REQSENT        = 0x0005;
constexpr uint16_t XST_DATARCVD       = 0x0006;
constexpr uint16_t XST_POKESENT       = 0x0007;
constexpr uint16_t XST_POKEACKRCVD    = 0x0008;
constexpr uint16_t XST_EXECSENT       = 0x0009;
constexpr uint16_t XST_EXECACKRCVD    = 0x000A;
constexpr uint16_t XST_ADVSENT        = 0x000B;
constexpr uint16_t XST_UNADVSENT      = 0x000C;
constexpr uint16_t XST_ADVACKRCVD     = 0x000D;
constexpr uint16_t XST_UNADVACKRCVD   = 0x000E;
constexpr uint16_t XST_ADVDATASENT    = 0x000F;
constexpr uint16_t XST_ADVDATAACKRCVD = 0x0010;
constexpr uint16_t CADV_LATEACK       = 0xFFFF;
constexpr uint16_t ST_CONNECTED       = 0x0001;
constexpr uint16_t ST_ADVISE          = 0x0002;
constexpr uint16_t ST_ISLOCAL         = 0x0004;
constexpr uint16_t ST_BLOCKED         = 0x0008;
constexpr uint16_t ST_CLIENT          = 0x0010;
constexpr uint16_t ST_TERMINATED      = 0x0020;
constexpr uint16_t ST_INLIST          = 0x0040;
constexpr uint16_t ST_BLOCKNEXT       = 0x0080;
constexpr uint16_t ST_ISSELF          = 0x0100;

// DDEML: DDE status word bits
constexpr uint16_t DDE_FNOTPROCESSED = 0x0000;
constexpr uint16_t DDE_FAPPSTATUS    = 0x00FF;
constexpr uint16_t DDE_FREQUESTED    = 0x1000;
constexpr uint16_t DDE_FRELEASE      = 0x2000;
constexpr uint16_t DDE_FACKRESERVED  = 0x3FF0;
constexpr uint16_t DDE_FADVRESERVED  = 0x3FFF;
constexpr uint16_t DDE_FBUSY         = 0x4000;
constexpr uint16_t DDE_FDEFERUPD     = 0x4000;
constexpr uint16_t DDE_FDATRESERVED  = 0x4FFF;
constexpr uint16_t DDE_FACK          = 0x8000;
constexpr uint16_t DDE_FACKREQ       = 0x8000;
constexpr uint16_t DDE_FPOKRESERVED  = 0xDFFF;

// DDEML: transactions
constexpr uint16_t CP_WINANSI           = 0x03EC;
constexpr uint16_t XTYPF_NOBLOCK        = 0x0002;
constexpr uint16_t XTYPF_NODATA         = 0x0004;
constexpr uint16_t XTYPF_ACKREQ         = 0x0008;
constexpr uint16_t XCLASS_BOOL          = 0x1000;
constexpr uint16_t XCLASS_DATA          = 0x2000;
constexpr uint16_t XCLASS_FLAGS         = 0x4000;
constexpr uint16_t XCLASS_NOTIFICATION  = 0x8000;
constexpr uint16_t XCLASS_MASK          = 0xFC00;
constexpr uint16_t XTYP_SHIFT           = 0x0004;
constexpr uint16_t XTYP_MASK            = 0x00F0;
constexpr uint16_t XTYP_ADVSTART        = 0x1030;
constexpr uint16_t XTYP_CONNECT         = 0x1062;
constexpr uint16_t XTYP_ADVREQ          = 0x2022;
constexpr uint16_t XTYP_REQUEST         = 0x20B0;
constexpr uint16_t XTYP_WILDCONNECT     = 0x20E2;
constexpr uint16_t XTYP_ADVDATA         = 0x4010;
constexpr uint16_t XTYP_EXECUTE         = 0x4050;
constexpr uint16_t XTYP_POKE            = 0x4090;
constexpr uint16_t XTYP_ERROR           = 0x8002;
constexpr uint16_t XTYP_ADVSTOP         = 0x8040;
constexpr uint16_t XTYP_CONNECT_CONFIRM = 0x8072;
constexpr uint16_t XTYP_XACT_COMPLETE   = 0x8080;
constexpr uint16_t XTYP_REGISTER        = 0x80A2;
constexpr uint16_t XTYP_DISCONNECT      = 0x80C2;
constexpr uint16_t XTYP_UNREGISTER      = 0x80D2;
constexpr uint16_t XTYP_MONITOR         = 0x80F2;

// DDEML: special values. All of these are 32-bit.
constexpr uint32_t TIMEOUT_ASYNC = 0xFFFFFFFF;
constexpr uint32_t QID_SYNC      = 0xFFFFFFFF;
constexpr uint32_t CBR_BLOCK     = 0xFFFFFFFF;

// DDEML: DdeInitialize flags
constexpr uint32_t CBF_FAIL_SELFCONNECTIONS  = 0x00001000;
constexpr uint32_t CBF_FAIL_CONNECTIONS      = 0x00002000;
constexpr uint32_t CBF_FAIL_ADVISES          = 0x00004000;
constexpr uint32_t CBF_FAIL_EXECUTES         = 0x00008000;
constexpr uint32_t CBF_FAIL_POKES            = 0x00010000;
constexpr uint32_t CBF_FAIL_REQUESTS         = 0x00020000;
constexpr uint32_t CBF_FAIL_ALLSVRXACTIONS   = 0x0003F000;
constexpr uint32_t CBF_SKIP_CONNECT_CONFIRMS = 0x00040000;
constexpr uint32_t CBF_SKIP_REGISTRATIONS    = 0x00080000;
constexpr uint32_t CBF_SKIP_UNREGISTRATIONS  = 0x00100000;
constexpr uint32_t CBF_SKIP_DISCONNECTS      = 0x00200000;
constexpr uint32_t CBF_SKIP_ALLNOTIFICATIONS = 0x003C0000;
constexpr uint32_t APPCMD_CLIENTONLY         = 0x00000010;
constexpr uint32_t APPCMD_FILTERINITS        = 0x00000020;
constexpr uint32_t APPCMD_MASK               = 0x00000FF0;
constexpr uint32_t APPCLASS_STANDARD         = 0x00000000;
constexpr uint32_t APPCLASS_MONITOR          = 0x00000001;
constexpr uint32_t APPCLASS_MASK             = 0x0000000F;

// DDEML: monitor flags
constexpr uint32_t MF_HSZ_INFO  = 0x01000000;
constexpr uint32_t MF_SENDMSGS  = 0x02000000;
constexpr uint32_t MF_POSTMSGS  = 0x04000000;
constexpr uint32_t MF_CALLBACKS = 0x08000000;
constexpr uint32_t MF_ERRORS    = 0x10000000;
constexpr uint32_t MF_LINKS     = 0x20000000;
constexpr uint32_t MF_CONV      = 0x40000000;
constexpr uint32_t MF_MASK      = 0xFF000000;

// DDEML: errors
constexpr uint16_t DMLERR_NO_ERROR            = 0x0000;
constexpr uint16_t DMLERR_FIRST               = 0x4000;
constexpr uint16_t DMLERR_ADVACKTIMEOUT       = 0x4000;
constexpr uint16_t DMLERR_BUSY                = 0x4001;
constexpr uint16_t DMLERR_DATAACKTIMEOUT      = 0x4002;
constexpr uint16_t DMLERR_DLL_NOT_INITIALIZED = 0x4003;
constexpr uint16_t DMLERR_DLL_USAGE           = 0x4004;
constexpr uint16_t DMLERR_EXECACKTIMEOUT      = 0x4005;
constexpr uint16_t DMLERR_INVALIDPARAMETER    = 0x4006;
constexpr uint16_t DMLERR_LOW_MEMORY          = 0x4007;
constexpr uint16_t DMLERR_MEMORY_ERROR        = 0x4008;
constexpr uint16_t DMLERR_NOTPROCESSED        = 0x4009;
constexpr uint16_t DMLERR_NO_CONV_ESTABLISHED = 0x400A;
constexpr uint16_t DMLERR_POKEACKTIMEOUT      = 0x400B;
constexpr uint16_t DMLERR_POSTMSG_FAILED      = 0x400C;
constexpr uint16_t DMLERR_REENTRANCY          = 0x400D;
constexpr uint16_t DMLERR_SERVER_DIED         = 0x400E;
constexpr uint16_t DMLERR_SYS_ERROR           = 0x400F;
constexpr uint16_t DMLERR_UNADVACKTIMEOUT     = 0x4010;
constexpr uint16_t DMLERR_UNFOUND_QUEUE_ID    = 0x4011;
constexpr uint16_t DMLERR_LAST                = 0x4011;

// DDEML: other
constexpr uint16_t EC_ENABLEALL    = 0x0000;
constexpr uint16_t EC_QUERYWAITING = 0x0002;
constexpr uint16_t EC_DISABLE      = 0x0008;
constexpr uint16_t EC_ENABLEONE    = 0x0080;
constexpr uint16_t DNS_REGISTER    = 0x0001;
constexpr uint16_t DNS_UNREGISTER  = 0x0002;
constexpr uint16_t DNS_FILTERON    = 0x0004;
constexpr uint16_t DNS_FILTEROFF   = 0x0008;
constexpr uint16_t HDATA_APPOWNED  = 0x0001;
constexpr uint16_t MH_CREATE       = 0x0001;
constexpr uint16_t MH_KEEP         = 0x0002;
constexpr uint16_t MH_DELETE       = 0x0003;
constexpr uint16_t MH_CLEANUP      = 0x0004;
constexpr uint16_t MAX_MONITORS    = 0x0004;

// ========================================================================================
// OLE
// ========================================================================================

// Status codes (OLESTATUS, a 16-bit enumeration)
constexpr uint16_t OLE_OK                         = 0x0000;
constexpr uint16_t OLE_WAIT_FOR_RELEASE           = 0x0001;
constexpr uint16_t OLE_BUSY                       = 0x0002;
constexpr uint16_t OLE_ERROR_PROTECT_ONLY         = 0x0003;
constexpr uint16_t OLE_ERROR_MEMORY               = 0x0004;
constexpr uint16_t OLE_ERROR_STREAM               = 0x0005;
constexpr uint16_t OLE_ERROR_STATIC               = 0x0006;
constexpr uint16_t OLE_ERROR_BLANK                = 0x0007;
constexpr uint16_t OLE_ERROR_DRAW                 = 0x0008;
constexpr uint16_t OLE_ERROR_METAFILE             = 0x0009;
constexpr uint16_t OLE_ERROR_ABORT                = 0x000A;
constexpr uint16_t OLE_ERROR_CLIPBOARD            = 0x000B;
constexpr uint16_t OLE_ERROR_FORMAT               = 0x000C;
constexpr uint16_t OLE_ERROR_OBJECT               = 0x000D;
constexpr uint16_t OLE_ERROR_OPTION               = 0x000E;
constexpr uint16_t OLE_ERROR_PROTOCOL             = 0x000F;
constexpr uint16_t OLE_ERROR_ADDRESS              = 0x0010;
constexpr uint16_t OLE_ERROR_NOT_EQUAL            = 0x0011;
constexpr uint16_t OLE_ERROR_HANDLE               = 0x0012;
constexpr uint16_t OLE_ERROR_GENERIC              = 0x0013;
constexpr uint16_t OLE_ERROR_CLASS                = 0x0014;
constexpr uint16_t OLE_ERROR_SYNTAX               = 0x0015;
constexpr uint16_t OLE_ERROR_DATATYPE             = 0x0016;
constexpr uint16_t OLE_ERROR_PALETTE              = 0x0017;
constexpr uint16_t OLE_ERROR_NOT_LINK             = 0x0018;
constexpr uint16_t OLE_ERROR_NOT_EMPTY            = 0x0019;
constexpr uint16_t OLE_ERROR_SIZE                 = 0x001A;
constexpr uint16_t OLE_ERROR_DRIVE                = 0x001B;
constexpr uint16_t OLE_ERROR_NETWORK              = 0x001C;
constexpr uint16_t OLE_ERROR_NAME                 = 0x001D;
constexpr uint16_t OLE_ERROR_TEMPLATE             = 0x001E;
constexpr uint16_t OLE_ERROR_NEW                  = 0x001F;
constexpr uint16_t OLE_ERROR_EDIT                 = 0x0020;
constexpr uint16_t OLE_ERROR_OPEN                 = 0x0021;
constexpr uint16_t OLE_ERROR_NOT_OPEN             = 0x0022;
constexpr uint16_t OLE_ERROR_LAUNCH               = 0x0023;
constexpr uint16_t OLE_ERROR_COMM                 = 0x0024;
constexpr uint16_t OLE_ERROR_TERMINATE            = 0x0025;
constexpr uint16_t OLE_ERROR_COMMAND              = 0x0026;
constexpr uint16_t OLE_ERROR_SHOW                 = 0x0027;
constexpr uint16_t OLE_ERROR_DOVERB               = 0x0028;
constexpr uint16_t OLE_ERROR_ADVISE_NATIVE        = 0x0029;
constexpr uint16_t OLE_ERROR_ADVISE_PICT          = 0x002A;
constexpr uint16_t OLE_ERROR_ADVISE_RENAME        = 0x002B;
constexpr uint16_t OLE_ERROR_POKE_NATIVE          = 0x002C;
constexpr uint16_t OLE_ERROR_REQUEST_NATIVE       = 0x002D;
constexpr uint16_t OLE_ERROR_REQUEST_PICT         = 0x002E;
constexpr uint16_t OLE_ERROR_SERVER_BLOCKED       = 0x002F;
constexpr uint16_t OLE_ERROR_REGISTRATION         = 0x0030;
constexpr uint16_t OLE_ERROR_ALREADY_REGISTERED   = 0x0031;
constexpr uint16_t OLE_ERROR_TASK                 = 0x0032;
constexpr uint16_t OLE_ERROR_OUTOFDATE            = 0x0033;
constexpr uint16_t OLE_ERROR_CANT_UPDATE_CLIENT   = 0x0034;
constexpr uint16_t OLE_ERROR_UPDATE               = 0x0035;
constexpr uint16_t OLE_ERROR_SETDATA_FORMAT       = 0x0036;
constexpr uint16_t OLE_ERROR_STATIC_FROM_OTHER_OS = 0x0037;
constexpr uint16_t OLE_WARN_DELETE_DATA           = 0x03E8;

// Client notifications
constexpr uint16_t OLE_CHANGED     = 0x0000;
constexpr uint16_t OLE_SAVED       = 0x0001;
constexpr uint16_t OLE_CLOSED      = 0x0002;
constexpr uint16_t OLE_RENAMED     = 0x0003;
constexpr uint16_t OLE_QUERY_PAINT = 0x0004;
constexpr uint16_t OLE_RELEASE     = 0x0005;
constexpr uint16_t OLE_QUERY_RETRY = 0x0006;

// Asynchronous operation codes
constexpr uint16_t OLE_NONE               = 0x0000;
constexpr uint16_t OLE_DELETE             = 0x0001;
constexpr uint16_t OLE_LNKPASTE           = 0x0002;
constexpr uint16_t OLE_EMBPASTE           = 0x0003;
constexpr uint16_t OLE_SHOW               = 0x0004;
constexpr uint16_t OLE_RUN                = 0x0005;
constexpr uint16_t OLE_ACTIVATE           = 0x0006;
constexpr uint16_t OLE_UPDATE             = 0x0007;
constexpr uint16_t OLE_CLOSE              = 0x0008;
constexpr uint16_t OLE_RECONNECT          = 0x0009;
constexpr uint16_t OLE_SETUPDATEOPTIONS   = 0x000A;
constexpr uint16_t OLE_SERVERUNLAUNCH     = 0x000B;
constexpr uint16_t OLE_LOADFROMSTREAM     = 0x000C;
constexpr uint16_t OLE_SETDATA            = 0x000D;
constexpr uint16_t OLE_REQUESTDATA        = 0x000E;
constexpr uint16_t OLE_OTHER              = 0x000F;
constexpr uint16_t OLE_CREATE             = 0x0010;
constexpr uint16_t OLE_CREATEFROMTEMPLATE = 0x0011;
constexpr uint16_t OLE_CREATELINKFROMFILE = 0x0012;
constexpr uint16_t OLE_COPYFROMLNK        = 0x0013;
constexpr uint16_t OLE_CREATEFROMFILE     = 0x0014;
constexpr uint16_t OLE_CREATEINVISIBLE    = 0x0015;

// Render options, update options, server use
constexpr uint16_t olerender_none    = 0x0000;
constexpr uint16_t olerender_draw    = 0x0001;
constexpr uint16_t olerender_format  = 0x0002;
constexpr uint16_t oleupdate_always  = 0x0000;
constexpr uint16_t oleupdate_onsave  = 0x0001;
constexpr uint16_t oleupdate_oncall  = 0x0002;
constexpr uint16_t OLE_SERVER_MULTI  = 0x0000;
constexpr uint16_t OLE_SERVER_SINGLE = 0x0001;

// Object types, verbs and target device flags
constexpr uint16_t OT_LINK         = 0x0001;
constexpr uint16_t OT_EMBEDDED     = 0x0002;
constexpr uint16_t OT_STATIC       = 0x0003;
constexpr uint16_t OLEVERB_PRIMARY = 0x0000;
constexpr uint16_t OF_SET          = 0x0001;
constexpr uint16_t OF_GET          = 0x0002;
constexpr uint16_t OF_HANDLER      = 0x0004;

// ========================================================================================
// TOOLHELP
// ========================================================================================

// Limits
constexpr uint16_t MAX_MODULE_NAME = 0x0009;
constexpr uint16_t MAX_DATA        = 0x000B;
constexpr uint16_t MAX_PATH        = 0x00FF;
constexpr uint16_t MAX_CLASSNAME   = 0x00FF;

// Heap walking
constexpr uint16_t GLOBAL_ALL                 = 0x0000;
constexpr uint16_t GLOBAL_LRU                 = 0x0001;
constexpr uint16_t GLOBAL_FREE                = 0x0002;
constexpr uint16_t GT_UNKNOWN                 = 0x0000;
constexpr uint16_t GT_DGROUP                  = 0x0001;
constexpr uint16_t GT_DATA                    = 0x0002;
constexpr uint16_t GT_CODE                    = 0x0003;
constexpr uint16_t GT_TASK                    = 0x0004;
constexpr uint16_t GT_RESOURCE                = 0x0005;
constexpr uint16_t GT_MODULE                  = 0x0006;
constexpr uint16_t GT_FREE                    = 0x0007;
constexpr uint16_t GT_INTERNAL                = 0x0008;
constexpr uint16_t GT_SENTINEL                = 0x0009;
constexpr uint16_t GT_BURGERMASTER            = 0x000A;
constexpr uint16_t GD_USERDEFINED             = 0x0000;
constexpr uint16_t GD_CURSORCOMPONENT         = 0x0001;
constexpr uint16_t GD_BITMAP                  = 0x0002;
constexpr uint16_t GD_ICONCOMPONENT           = 0x0003;
constexpr uint16_t GD_MENU                    = 0x0004;
constexpr uint16_t GD_DIALOG                  = 0x0005;
constexpr uint16_t GD_STRING                  = 0x0006;
constexpr uint16_t GD_FONTDIR                 = 0x0007;
constexpr uint16_t GD_FONT                    = 0x0008;
constexpr uint16_t GD_ACCELERATORS            = 0x0009;
constexpr uint16_t GD_RCDATA                  = 0x000A;
constexpr uint16_t GD_ERRTABLE                = 0x000B;
constexpr uint16_t GD_CURSOR                  = 0x000C;
constexpr uint16_t GD_ICON                    = 0x000E;
constexpr uint16_t GD_NAMETABLE               = 0x000F;
constexpr uint16_t GD_MAX_RESOURCE            = 0x000F;
constexpr uint16_t GF_PDB_OWNER               = 0x0100;
constexpr uint16_t NORMAL_HEAP                = 0x0000;
constexpr uint16_t USER_HEAP                  = 0x0001;
constexpr uint16_t GDI_HEAP                   = 0x0002;
constexpr uint16_t LF_FIXED                   = 0x0001;
constexpr uint16_t LF_FREE                    = 0x0002;
constexpr uint16_t LF_MOVEABLE                = 0x0004;
constexpr uint16_t LT_NORMAL                  = 0x0000;
constexpr uint16_t LT_GDI_PEN                 = 0x0001;
constexpr uint16_t LT_USER_CLASS              = 0x0001;
constexpr uint16_t LT_GDI_BRUSH               = 0x0002;
constexpr uint16_t LT_USER_WND                = 0x0002;
constexpr uint16_t LT_GDI_FONT                = 0x0003;
constexpr uint16_t LT_USER_STRING             = 0x0003;
constexpr uint16_t LT_GDI_PALETTE             = 0x0004;
constexpr uint16_t LT_USER_MENU               = 0x0004;
constexpr uint16_t LT_GDI_BITMAP              = 0x0005;
constexpr uint16_t LT_USER_CLIP               = 0x0005;
constexpr uint16_t LT_GDI_RGN                 = 0x0006;
constexpr uint16_t LT_USER_CBOX               = 0x0006;
constexpr uint16_t LT_GDI_DC                  = 0x0007;
constexpr uint16_t LT_USER_PALETTE            = 0x0007;
constexpr uint16_t LT_GDI_DISABLED_DC         = 0x0008;
constexpr uint16_t LT_USER_ED                 = 0x0008;
constexpr uint16_t LT_GDI_METADC              = 0x0009;
constexpr uint16_t LT_USER_BWL                = 0x0009;
constexpr uint16_t LT_GDI_METAFILE            = 0x000A;
constexpr uint16_t LT_GDI_MAX                 = 0x000A;
constexpr uint16_t LT_USER_OWNERDRAW          = 0x000A;
constexpr uint16_t LT_USER_SPB                = 0x000B;
constexpr uint16_t LT_USER_CHECKPOINT         = 0x000C;
constexpr uint16_t LT_USER_DCE                = 0x000D;
constexpr uint16_t LT_USER_MWP                = 0x000E;
constexpr uint16_t LT_USER_PROP               = 0x000F;
constexpr uint16_t LT_USER_LBIV               = 0x0010;
constexpr uint16_t LT_USER_MISC               = 0x0011;
constexpr uint16_t LT_USER_ATOMS              = 0x0012;
constexpr uint16_t LT_USER_LOCKINPUTSTATE     = 0x0013;
constexpr uint16_t LT_USER_HOOKLIST           = 0x0014;
constexpr uint16_t LT_USER_USERSEEUSERDOALLOC = 0x0015;
constexpr uint16_t LT_USER_HOTKEYLIST         = 0x0016;
constexpr uint16_t LT_USER_POPUPMENU          = 0x0017;
constexpr uint16_t LT_USER_HANDLETABLE        = 0x0020;
constexpr uint16_t LT_USER_MAX                = 0x0020;
constexpr uint16_t LT_FREE                    = 0x00FF;

// Stack frames, interrupts, notifications
constexpr uint16_t FRAME_FAR         = 0x0000;
constexpr uint16_t FRAME_NEAR        = 0x0001;
constexpr uint16_t INT_DIV0          = 0x0000;
constexpr uint16_t INT_1             = 0x0001;
constexpr uint16_t INT_3             = 0x0003;
constexpr uint16_t INT_UDINSTR       = 0x0006;
constexpr uint16_t INT_STKFAULT      = 0x000C;
constexpr uint16_t INT_GPFAULT       = 0x000D;
constexpr uint16_t INT_BADPAGEFAULT  = 0x000E;
constexpr uint16_t INT_CTLALTSYSRQ   = 0x0100;
constexpr uint16_t NFY_UNKNOWN       = 0x0000;
constexpr uint16_t NFY_LOADSEG       = 0x0001;
constexpr uint16_t NFY_FREESEG       = 0x0002;
constexpr uint16_t NFY_STARTDLL      = 0x0003;
constexpr uint16_t NFY_STARTTASK     = 0x0004;
constexpr uint16_t NFY_EXITTASK      = 0x0005;
constexpr uint16_t NFY_DELMODULE     = 0x0006;
constexpr uint16_t NFY_RIP           = 0x0007;
constexpr uint16_t NFY_TASKIN        = 0x0008;
constexpr uint16_t NFY_TASKOUT       = 0x0009;
constexpr uint16_t NFY_INCHAR        = 0x000A;
constexpr uint16_t NFY_OUTSTR        = 0x000B;
constexpr uint16_t NFY_LOGERROR      = 0x000C;
constexpr uint16_t NFY_LOGPARAMERROR = 0x000D;
constexpr uint16_t NF_NORMAL         = 0x0000;
constexpr uint16_t NF_TASKSWITCH     = 0x0001;
constexpr uint16_t NF_RIP            = 0x0002;
constexpr uint16_t UAE_BOX           = 0x0000;
constexpr uint16_t NO_UAE_BOX        = 0x0001;

// ========================================================================================
// VER
// ========================================================================================

// Version resource ids
constexpr uint16_t VS_VERSION_INFO = 0x0001;
constexpr uint16_t VS_FILE_INFO    = 0x0010;
constexpr uint16_t VS_USER_DEFINED = 0x0064;

// VS_FIXEDFILEINFO values
constexpr uint32_t VS_FF_DEBUG          = 0x00000001;
constexpr uint32_t VS_FF_PRERELEASE     = 0x00000002;
constexpr uint32_t VS_FF_PATCHED        = 0x00000004;
constexpr uint32_t VS_FF_PRIVATEBUILD   = 0x00000008;
constexpr uint32_t VS_FF_INFOINFERRED   = 0x00000010;
constexpr uint32_t VS_FF_SPECIALBUILD   = 0x00000020;
constexpr uint32_t VS_FFI_FILEFLAGSMASK = 0x0000003F;
constexpr uint32_t VS_FFI_STRUCVERSION  = 0x00010000;
constexpr uint32_t VS_FFI_SIGNATURE     = 0xFEEF04BD;
constexpr uint32_t VOS_UNKNOWN          = 0x00000000;
constexpr uint32_t VOS__BASE            = 0x00000000;
constexpr uint32_t VOS__WINDOWS16       = 0x00000001;
constexpr uint32_t VOS__PM16            = 0x00000002;
constexpr uint32_t VOS__PM32            = 0x00000003;
constexpr uint32_t VOS__WINDOWS32       = 0x00000004;
constexpr uint32_t VOS_DOS              = 0x00010000;
constexpr uint32_t VOS_DOS_WINDOWS16    = 0x00010001;
constexpr uint32_t VOS_DOS_WINDOWS32    = 0x00010004;
constexpr uint32_t VOS_OS216            = 0x00020000;
constexpr uint32_t VOS_OS216_PM16       = 0x00020002;
constexpr uint32_t VOS_OS232            = 0x00030000;
constexpr uint32_t VOS_OS232_PM32       = 0x00030003;
constexpr uint32_t VOS_NT               = 0x00040000;
constexpr uint32_t VOS_NT_WINDOWS32     = 0x00040004;
constexpr uint32_t VFT_UNKNOWN          = 0x00000000;
constexpr uint32_t VFT_APP              = 0x00000001;
constexpr uint32_t VFT_DLL              = 0x00000002;
constexpr uint32_t VFT_DRV              = 0x00000003;
constexpr uint32_t VFT_FONT             = 0x00000004;
constexpr uint32_t VFT_VXD              = 0x00000005;
constexpr uint32_t VFT_STATIC_LIB       = 0x00000007;
constexpr uint32_t VFT2_UNKNOWN         = 0x00000000;
constexpr uint32_t VFT2_DRV_PRINTER     = 0x00000001;
constexpr uint32_t VFT2_FONT_RASTER     = 0x00000001;
constexpr uint32_t VFT2_DRV_KEYBOARD    = 0x00000002;
constexpr uint32_t VFT2_FONT_VECTOR     = 0x00000002;
constexpr uint32_t VFT2_DRV_LANGUAGE    = 0x00000003;
constexpr uint32_t VFT2_FONT_TRUETYPE   = 0x00000003;
constexpr uint32_t VFT2_DRV_DISPLAY     = 0x00000004;
constexpr uint32_t VFT2_DRV_MOUSE       = 0x00000005;
constexpr uint32_t VFT2_DRV_NETWORK     = 0x00000006;
constexpr uint32_t VFT2_DRV_SYSTEM      = 0x00000007;
constexpr uint32_t VFT2_DRV_INSTALLABLE = 0x00000008;
constexpr uint32_t VFT2_DRV_SOUND       = 0x00000009;
constexpr uint32_t VFT2_DRV_COMM        = 0x0000000A;

// VerFindFile, VerInstallFile flags and results
constexpr uint16_t VFFF_ISSHAREDFILE    = 0x0001;
constexpr uint16_t VFF_CURNEDEST        = 0x0001;
constexpr uint16_t VFF_FILEINUSE        = 0x0002;
constexpr uint16_t VFF_BUFFTOOSMALL     = 0x0004;
constexpr uint16_t VIFF_FORCEINSTALL    = 0x0001;
constexpr uint16_t VIFF_DONTDELETEOLD   = 0x0002;
constexpr uint32_t VIF_TEMPFILE         = 0x00000001;
constexpr uint32_t VIF_MISMATCH         = 0x00000002;
constexpr uint32_t VIF_SRCOLD           = 0x00000004;
constexpr uint32_t VIF_DIFFLANG         = 0x00000008;
constexpr uint32_t VIF_DIFFCODEPG       = 0x00000010;
constexpr uint32_t VIF_DIFFTYPE         = 0x00000020;
constexpr uint32_t VIF_WRITEPROT        = 0x00000040;
constexpr uint32_t VIF_FILEINUSE        = 0x00000080;
constexpr uint32_t VIF_OUTOFSPACE       = 0x00000100;
constexpr uint32_t VIF_ACCESSVIOLATION  = 0x00000200;
constexpr uint32_t VIF_SHARINGVIOLATION = 0x00000400;
constexpr uint32_t VIF_CANNOTCREATE     = 0x00000800;
constexpr uint32_t VIF_CANNOTDELETE     = 0x00001000;
constexpr uint32_t VIF_CANNOTRENAME     = 0x00002000;
constexpr uint32_t VIF_CANNOTDELETECUR  = 0x00004000;
constexpr uint32_t VIF_OUTOFMEMORY      = 0x00008000;
constexpr uint32_t VIF_CANNOTREADSRC    = 0x00010000;
constexpr uint32_t VIF_CANNOTREADDST    = 0x00020000;
constexpr uint32_t VIF_BUFFTOOSMALL     = 0x00040000;

// ========================================================================================
// LZEXPAND
// ========================================================================================

// Errors. Negative results as 16-bit patterns; LZCopy and CopyLZFile return them sign-extended
// in DX:AX.
constexpr uint16_t LZERROR_UNKNOWNALG   = 0xFFF8;
constexpr uint16_t LZERROR_BADVALUE     = 0xFFF9;
constexpr uint16_t LZERROR_GLOBLOCK     = 0xFFFA;
constexpr uint16_t LZERROR_GLOBALLOC    = 0xFFFB;
constexpr uint16_t LZERROR_WRITE        = 0xFFFC;
constexpr uint16_t LZERROR_READ         = 0xFFFD;
constexpr uint16_t LZERROR_BADOUTHANDLE = 0xFFFE;
constexpr uint16_t LZERROR_BADINHANDLE  = 0xFFFF;

// ========================================================================================
// CPL
// ========================================================================================

// Control panel applets
constexpr uint16_t CPL_INIT             = 0x0001;
constexpr uint16_t CPL_GETCOUNT         = 0x0002;
constexpr uint16_t CPL_INQUIRE          = 0x0003;
constexpr uint16_t CPL_SELECT           = 0x0004;
constexpr uint16_t CPL_DBLCLK           = 0x0005;
constexpr uint16_t CPL_STOP             = 0x0006;
constexpr uint16_t CPL_EXIT             = 0x0007;
constexpr uint16_t CPL_NEWINQUIRE       = 0x0008;
constexpr uint16_t CPL_DO_PRINTER_SETUP = 0x0064;  // undocumented
constexpr uint16_t CPL_DO_NETPRN_SETUP  = 0x0065;  // undocumented

// ========================================================================================
// MMSYSTEM
// ========================================================================================

// Limits and time formats
constexpr uint16_t MAXPNAMELEN    = 0x0020;
constexpr uint16_t MAXERRORLENGTH = 0x0080;
constexpr uint16_t TIME_MS        = 0x0001;
constexpr uint16_t TIME_SAMPLES   = 0x0002;
constexpr uint16_t TIME_BYTES     = 0x0004;
constexpr uint16_t TIME_SMPTE     = 0x0008;
constexpr uint16_t TIME_MIDI      = 0x0010;

// Error bases
constexpr uint16_t MMSYSERR_BASE             = 0x0000;
constexpr uint16_t WAVERR_BASE               = 0x0020;
constexpr uint16_t MIDIERR_BASE              = 0x0040;
constexpr uint16_t TIMERR_BASE               = 0x0060;
constexpr uint16_t JOYERR_BASE               = 0x00A0;
constexpr uint16_t MCIERR_BASE               = 0x0100;
constexpr uint16_t MCIERR_CUSTOM_DRIVER_BASE = 0x0200;
constexpr uint16_t MCI_STRING_OFFSET         = 0x0200;
constexpr uint16_t MCI_VD_OFFSET             = 0x0400;
constexpr uint16_t MCI_CD_OFFSET             = 0x0440;
constexpr uint16_t MCI_WAVE_OFFSET           = 0x0480;
constexpr uint16_t MCI_SEQ_OFFSET            = 0x04C0;
constexpr uint16_t MMIOERR_BASE              = 0x0100;

// Errors
constexpr uint16_t MMSYSERR_NOERROR      = 0x0000;
constexpr uint16_t MMSYSERR_ERROR        = 0x0001;
constexpr uint16_t MMSYSERR_BADDEVICEID  = 0x0002;
constexpr uint16_t MMSYSERR_NOTENABLED   = 0x0003;
constexpr uint16_t MMSYSERR_ALLOCATED    = 0x0004;
constexpr uint16_t MMSYSERR_INVALHANDLE  = 0x0005;
constexpr uint16_t MMSYSERR_NODRIVER     = 0x0006;
constexpr uint16_t MMSYSERR_NOMEM        = 0x0007;
constexpr uint16_t MMSYSERR_NOTSUPPORTED = 0x0008;
constexpr uint16_t MMSYSERR_BADERRNUM    = 0x0009;
constexpr uint16_t MMSYSERR_INVALFLAG    = 0x000A;
constexpr uint16_t MMSYSERR_INVALPARAM   = 0x000B;
constexpr uint16_t MMSYSERR_LASTERROR    = 0x000B;
constexpr uint16_t WAVERR_BADFORMAT      = 0x0020;
constexpr uint16_t WAVERR_STILLPLAYING   = 0x0021;
constexpr uint16_t WAVERR_UNPREPARED     = 0x0022;
constexpr uint16_t WAVERR_SYNC           = 0x0023;
constexpr uint16_t WAVERR_LASTERROR      = 0x0023;
constexpr uint16_t MIDIERR_UNPREPARED    = 0x0040;
constexpr uint16_t MIDIERR_STILLPLAYING  = 0x0041;
constexpr uint16_t MIDIERR_NOMAP         = 0x0042;
constexpr uint16_t MIDIERR_NOTREADY      = 0x0043;
constexpr uint16_t MIDIERR_NODEVICE      = 0x0044;
constexpr uint16_t MIDIERR_INVALIDSETUP  = 0x0045;
constexpr uint16_t MIDIERR_LASTERROR     = 0x0045;
constexpr uint16_t TIMERR_NOERROR        = 0x0000;
constexpr uint16_t TIMERR_NOCANDO        = 0x0061;
constexpr uint16_t TIMERR_STRUCT         = 0x0081;
constexpr uint16_t JOYERR_NOERROR        = 0x0000;
constexpr uint16_t JOYERR_PARMS          = 0x00A5;
constexpr uint16_t JOYERR_NOCANDO        = 0x00A6;
constexpr uint16_t JOYERR_UNPLUGGED      = 0x00A7;
constexpr uint16_t MMIOERR_FILENOTFOUND  = 0x0101;
constexpr uint16_t MMIOERR_OUTOFMEMORY   = 0x0102;
constexpr uint16_t MMIOERR_CANNOTOPEN    = 0x0103;
constexpr uint16_t MMIOERR_CANNOTCLOSE   = 0x0104;
constexpr uint16_t MMIOERR_CANNOTREAD    = 0x0105;
constexpr uint16_t MMIOERR_CANNOTWRITE   = 0x0106;
constexpr uint16_t MMIOERR_CANNOTSEEK    = 0x0107;
constexpr uint16_t MMIOERR_CANNOTEXPAND  = 0x0108;
constexpr uint16_t MMIOERR_CHUNKNOTFOUND = 0x0109;
constexpr uint16_t MMIOERR_UNBUFFERED    = 0x010A;

// MCI errors
constexpr uint16_t MCIERR_INVALID_DEVICE_ID        = 0x0101;
constexpr uint16_t MCIERR_UNRECOGNIZED_KEYWORD     = 0x0103;
constexpr uint16_t MCIERR_UNRECOGNIZED_COMMAND     = 0x0105;
constexpr uint16_t MCIERR_HARDWARE                 = 0x0106;
constexpr uint16_t MCIERR_INVALID_DEVICE_NAME      = 0x0107;
constexpr uint16_t MCIERR_OUT_OF_MEMORY            = 0x0108;
constexpr uint16_t MCIERR_DEVICE_OPEN              = 0x0109;
constexpr uint16_t MCIERR_CANNOT_LOAD_DRIVER       = 0x010A;
constexpr uint16_t MCIERR_MISSING_COMMAND_STRING   = 0x010B;
constexpr uint16_t MCIERR_PARAM_OVERFLOW           = 0x010C;
constexpr uint16_t MCIERR_MISSING_STRING_ARGUMENT  = 0x010D;
constexpr uint16_t MCIERR_BAD_INTEGER              = 0x010E;
constexpr uint16_t MCIERR_PARSER_INTERNAL          = 0x010F;
constexpr uint16_t MCIERR_DRIVER_INTERNAL          = 0x0110;
constexpr uint16_t MCIERR_MISSING_PARAMETER        = 0x0111;
constexpr uint16_t MCIERR_UNSUPPORTED_FUNCTION     = 0x0112;
constexpr uint16_t MCIERR_FILE_NOT_FOUND           = 0x0113;
constexpr uint16_t MCIERR_DEVICE_NOT_READY         = 0x0114;
constexpr uint16_t MCIERR_INTERNAL                 = 0x0115;
constexpr uint16_t MCIERR_DRIVER                   = 0x0116;
constexpr uint16_t MCIERR_CANNOT_USE_ALL           = 0x0117;
constexpr uint16_t MCIERR_MULTIPLE                 = 0x0118;
constexpr uint16_t MCIERR_EXTENSION_NOT_FOUND      = 0x0119;
constexpr uint16_t MCIERR_OUTOFRANGE               = 0x011A;
constexpr uint16_t MCIERR_FLAGS_NOT_COMPATIBLE     = 0x011C;
constexpr uint16_t MCIERR_FILE_NOT_SAVED           = 0x011E;
constexpr uint16_t MCIERR_DEVICE_TYPE_REQUIRED     = 0x011F;
constexpr uint16_t MCIERR_DEVICE_LOCKED            = 0x0120;
constexpr uint16_t MCIERR_DUPLICATE_ALIAS          = 0x0121;
constexpr uint16_t MCIERR_BAD_CONSTANT             = 0x0122;
constexpr uint16_t MCIERR_MUST_USE_SHAREABLE       = 0x0123;
constexpr uint16_t MCIERR_MISSING_DEVICE_NAME      = 0x0124;
constexpr uint16_t MCIERR_BAD_TIME_FORMAT          = 0x0125;
constexpr uint16_t MCIERR_NO_CLOSING_QUOTE         = 0x0126;
constexpr uint16_t MCIERR_DUPLICATE_FLAGS          = 0x0127;
constexpr uint16_t MCIERR_INVALID_FILE             = 0x0128;
constexpr uint16_t MCIERR_NULL_PARAMETER_BLOCK     = 0x0129;
constexpr uint16_t MCIERR_UNNAMED_RESOURCE         = 0x012A;
constexpr uint16_t MCIERR_NEW_REQUIRES_ALIAS       = 0x012B;
constexpr uint16_t MCIERR_NOTIFY_ON_AUTO_OPEN      = 0x012C;
constexpr uint16_t MCIERR_NO_ELEMENT_ALLOWED       = 0x012D;
constexpr uint16_t MCIERR_NONAPPLICABLE_FUNCTION   = 0x012E;
constexpr uint16_t MCIERR_ILLEGAL_FOR_AUTO_OPEN    = 0x012F;
constexpr uint16_t MCIERR_FILENAME_REQUIRED        = 0x0130;
constexpr uint16_t MCIERR_EXTRA_CHARACTERS         = 0x0131;
constexpr uint16_t MCIERR_DEVICE_NOT_INSTALLED     = 0x0132;
constexpr uint16_t MCIERR_GET_CD                   = 0x0133;
constexpr uint16_t MCIERR_SET_CD                   = 0x0134;
constexpr uint16_t MCIERR_SET_DRIVE                = 0x0135;
constexpr uint16_t MCIERR_DEVICE_LENGTH            = 0x0136;
constexpr uint16_t MCIERR_DEVICE_ORD_LENGTH        = 0x0137;
constexpr uint16_t MCIERR_NO_INTEGER               = 0x0138;
constexpr uint16_t MCIERR_WAVE_OUTPUTSINUSE        = 0x0140;
constexpr uint16_t MCIERR_WAVE_SETOUTPUTINUSE      = 0x0141;
constexpr uint16_t MCIERR_WAVE_INPUTSINUSE         = 0x0142;
constexpr uint16_t MCIERR_WAVE_SETINPUTINUSE       = 0x0143;
constexpr uint16_t MCIERR_WAVE_OUTPUTUNSPECIFIED   = 0x0144;
constexpr uint16_t MCIERR_WAVE_INPUTUNSPECIFIED    = 0x0145;
constexpr uint16_t MCIERR_WAVE_OUTPUTSUNSUITABLE   = 0x0146;
constexpr uint16_t MCIERR_WAVE_SETOUTPUTUNSUITABLE = 0x0147;
constexpr uint16_t MCIERR_WAVE_INPUTSUNSUITABLE    = 0x0148;
constexpr uint16_t MCIERR_WAVE_SETINPUTUNSUITABLE  = 0x0149;
constexpr uint16_t MCIERR_SEQ_DIV_INCOMPATIBLE     = 0x0150;
constexpr uint16_t MCIERR_SEQ_PORT_INUSE           = 0x0151;
constexpr uint16_t MCIERR_SEQ_PORT_NONEXISTENT     = 0x0152;
constexpr uint16_t MCIERR_SEQ_PORT_MAPNODEVICE     = 0x0153;
constexpr uint16_t MCIERR_SEQ_PORT_MISCERROR       = 0x0154;
constexpr uint16_t MCIERR_SEQ_TIMER                = 0x0155;
constexpr uint16_t MCIERR_SEQ_PORTUNSPECIFIED      = 0x0156;
constexpr uint16_t MCIERR_SEQ_NOMIDIPRESENT        = 0x0157;
constexpr uint16_t MCIERR_NO_WINDOW                = 0x015A;
constexpr uint16_t MCIERR_CREATEWINDOW             = 0x015B;
constexpr uint16_t MCIERR_FILE_READ                = 0x015C;
constexpr uint16_t MCIERR_FILE_WRITE               = 0x015D;

// Driver messages
constexpr uint16_t DRV_CANCEL    = 0x0000;
constexpr uint16_t DRV_OK        = 0x0001;
constexpr uint16_t DRV_RESTART   = 0x0002;
constexpr uint16_t DRV_MCI_FIRST = 0x0800;
constexpr uint16_t DRV_MCI_LAST  = 0x17FF;

// Callback flags
constexpr uint32_t CALLBACK_NULL     = 0x00000000;
constexpr uint32_t CALLBACK_WINDOW   = 0x00010000;
constexpr uint32_t CALLBACK_TASK     = 0x00020000;
constexpr uint32_t CALLBACK_FUNCTION = 0x00030000;
constexpr uint32_t CALLBACK_TYPEMASK = 0x00070000;

// Manufacturer and product ids
constexpr uint16_t MM_MICROSOFT       = 0x0001;
constexpr uint16_t MM_MIDI_MAPPER     = 0x0001;
constexpr uint16_t MM_WAVE_MAPPER     = 0x0002;
constexpr uint16_t MM_SNDBLST_MIDIOUT = 0x0003;
constexpr uint16_t MM_SNDBLST_MIDIIN  = 0x0004;
constexpr uint16_t MM_SNDBLST_SYNTH   = 0x0005;
constexpr uint16_t MM_SNDBLST_WAVEOUT = 0x0006;
constexpr uint16_t MM_SNDBLST_WAVEIN  = 0x0007;
constexpr uint16_t MM_ADLIB           = 0x0009;
constexpr uint16_t MM_MPU401_MIDIOUT  = 0x000A;
constexpr uint16_t MM_MPU401_MIDIIN   = 0x000B;
constexpr uint16_t MM_PC_JOYSTICK     = 0x000C;

// sndPlaySound flags
constexpr uint16_t SND_SYNC      = 0x0000;
constexpr uint16_t SND_ASYNC     = 0x0001;
constexpr uint16_t SND_NODEFAULT = 0x0002;
constexpr uint16_t SND_MEMORY    = 0x0004;
constexpr uint16_t SND_LOOP      = 0x0008;
constexpr uint16_t SND_NOSTOP    = 0x0010;
constexpr uint16_t SND_VALID     = 0x001F;  // undocumented

// Waveform audio: callback messages
constexpr uint16_t WOM_OPEN  = 0x03BB;
constexpr uint16_t WOM_CLOSE = 0x03BC;
constexpr uint16_t WOM_DONE  = 0x03BD;
constexpr uint16_t WIM_OPEN  = 0x03BE;
constexpr uint16_t WIM_CLOSE = 0x03BF;
constexpr uint16_t WIM_DATA  = 0x03C0;

// Waveform audio: device id and format tag
constexpr uint16_t WAVE_FORMAT_PCM = 0x0001;
constexpr uint16_t WAVE_MAPPER     = 0xFFFF;

// Waveform audio: open flags, header flags, capabilities, formats
constexpr uint32_t WAVE_INVALIDFORMAT    = 0x00000000;
constexpr uint32_t WAVE_FORMAT_QUERY     = 0x00000001;
constexpr uint32_t WAVE_FORMAT_1M08      = 0x00000001;
constexpr uint32_t WAVE_ALLOWSYNC        = 0x00000002;
constexpr uint32_t WAVE_FORMAT_1S08      = 0x00000002;
constexpr uint32_t WAVE_VALID            = 0x00000003;  // undocumented
constexpr uint32_t WAVE_FORMAT_1M16      = 0x00000004;
constexpr uint32_t WAVE_FORMAT_1S16      = 0x00000008;
constexpr uint32_t WAVE_FORMAT_2M08      = 0x00000010;
constexpr uint32_t WAVE_FORMAT_2S08      = 0x00000020;
constexpr uint32_t WAVE_FORMAT_2M16      = 0x00000040;
constexpr uint32_t WAVE_FORMAT_2S16      = 0x00000080;
constexpr uint32_t WAVE_FORMAT_4M08      = 0x00000100;
constexpr uint32_t WAVE_FORMAT_4S08      = 0x00000200;
constexpr uint32_t WAVE_FORMAT_4M16      = 0x00000400;
constexpr uint32_t WAVE_FORMAT_4S16      = 0x00000800;
constexpr uint32_t WHDR_DONE             = 0x00000001;
constexpr uint32_t WHDR_PREPARED         = 0x00000002;
constexpr uint32_t WHDR_BEGINLOOP        = 0x00000004;
constexpr uint32_t WHDR_ENDLOOP          = 0x00000008;
constexpr uint32_t WHDR_INQUEUE          = 0x00000010;
constexpr uint32_t WHDR_VALID            = 0x0000001F;  // undocumented
constexpr uint32_t WAVECAPS_PITCH        = 0x00000001;
constexpr uint32_t WAVECAPS_PLAYBACKRATE = 0x00000002;
constexpr uint32_t WAVECAPS_VOLUME       = 0x00000004;
constexpr uint32_t WAVECAPS_LRVOLUME     = 0x00000008;
constexpr uint32_t WAVECAPS_SYNC         = 0x00000010;

// MIDI: callback messages
constexpr uint16_t MIM_OPEN      = 0x03C1;
constexpr uint16_t MIM_CLOSE     = 0x03C2;
constexpr uint16_t MIM_DATA      = 0x03C3;
constexpr uint16_t MIM_LONGDATA  = 0x03C4;
constexpr uint16_t MIM_ERROR     = 0x03C5;
constexpr uint16_t MIM_LONGERROR = 0x03C6;
constexpr uint16_t MOM_OPEN      = 0x03C7;
constexpr uint16_t MOM_CLOSE     = 0x03C8;
constexpr uint16_t MOM_DONE      = 0x03C9;

// MIDI: devices, patch caching, technology
constexpr uint16_t MIDIPATCHSIZE      = 0x0080;
constexpr uint16_t MIDIMAPPER         = 0xFFFF;
constexpr uint16_t MIDI_CACHE_ALL     = 0x0001;
constexpr uint16_t MIDI_CACHE_BESTFIT = 0x0002;
constexpr uint16_t MIDI_CACHE_QUERY   = 0x0003;
constexpr uint16_t MIDI_UNCACHE       = 0x0004;
constexpr uint16_t MIDI_CACHE_VALID   = 0x0007;  // undocumented
constexpr uint16_t MIDI_MAPPER        = 0xFFFF;
constexpr uint16_t MOD_MIDIPORT       = 0x0001;
constexpr uint16_t MOD_SYNTH          = 0x0002;
constexpr uint16_t MOD_SQSYNTH        = 0x0003;
constexpr uint16_t MOD_FMSYNTH        = 0x0004;
constexpr uint16_t MOD_MAPPER         = 0x0005;

// MIDI: header flags and capabilities
constexpr uint32_t MIDICAPS_VOLUME   = 0x00000001;
constexpr uint32_t MIDICAPS_LRVOLUME = 0x00000002;
constexpr uint32_t MIDICAPS_CACHE    = 0x00000004;
constexpr uint32_t MHDR_DONE         = 0x00000001;
constexpr uint32_t MHDR_PREPARED     = 0x00000002;
constexpr uint32_t MHDR_INQUEUE      = 0x00000004;
constexpr uint32_t MHDR_VALID        = 0x00000007;  // undocumented

// Auxiliary audio
constexpr uint16_t AUX_MAPPER      = 0xFFFF;
constexpr uint16_t AUXCAPS_CDAUDIO = 0x0001;
constexpr uint16_t AUXCAPS_AUXIN   = 0x0002;

// Auxiliary audio capabilities
constexpr uint32_t AUXCAPS_VOLUME   = 0x00000001;
constexpr uint32_t AUXCAPS_LRVOLUME = 0x00000002;

// Timer events
constexpr uint16_t TIME_ONESHOT  = 0x0000;
constexpr uint16_t TIME_PERIODIC = 0x0001;

// Joystick
constexpr uint16_t JOY_BUTTON1    = 0x0001;
constexpr uint16_t JOY_BUTTON2    = 0x0002;
constexpr uint16_t JOY_BUTTON3    = 0x0004;
constexpr uint16_t JOY_BUTTON4    = 0x0008;
constexpr uint16_t JOY_BUTTON1CHG = 0x0100;
constexpr uint16_t JOY_BUTTON2CHG = 0x0200;
constexpr uint16_t JOY_BUTTON3CHG = 0x0400;
constexpr uint16_t JOY_BUTTON4CHG = 0x0800;
constexpr uint16_t JOYSTICKID1    = 0x0000;
constexpr uint16_t JOYSTICKID2    = 0x0001;

// Multimedia file I/O
constexpr uint32_t CFSEPCHAR          = 0x0000002B;
constexpr uint32_t MMIO_READ          = 0x00000000;
constexpr uint32_t MMIO_COMPAT        = 0x00000000;
constexpr uint32_t MMIO_ADVANCE_VALID = 0x00000001;  // undocumented
constexpr uint32_t MMIO_WRITE         = 0x00000001;
constexpr uint32_t MMIO_READWRITE     = 0x00000002;
constexpr uint32_t MMIO_RWMODE        = 0x00000003;
constexpr uint32_t MMIO_FLUSH_VALID   = 0x00000010;  // undocumented
constexpr uint32_t MMIO_FOURCC_VALID  = 0x00000010;  // undocumented
constexpr uint32_t MMIO_EXCLUSIVE     = 0x00000010;
constexpr uint32_t MMIO_FHOPEN        = 0x00000010;
constexpr uint32_t MMIO_EMPTYBUF      = 0x00000010;
constexpr uint32_t MMIO_TOUPPER       = 0x00000010;
constexpr uint32_t MMIO_FINDCHUNK     = 0x00000010;
constexpr uint32_t MMIO_DENYWRITE     = 0x00000020;
constexpr uint32_t MMIO_FINDRIFF      = 0x00000020;
constexpr uint32_t MMIO_CREATERIFF    = 0x00000020;
constexpr uint32_t MMIO_DENYREAD      = 0x00000030;
constexpr uint32_t MMIO_DENYNONE      = 0x00000040;
constexpr uint32_t MMIO_FINDLIST      = 0x00000040;
constexpr uint32_t MMIO_CREATELIST    = 0x00000040;
constexpr uint32_t MMIO_CREATE_VALID  = 0x00000060;  // undocumented
constexpr uint32_t MMIO_SHAREMODE     = 0x00000070;
constexpr uint32_t MMIO_DESCEND_VALID = 0x00000070;  // undocumented
constexpr uint32_t MMIO_PARSE         = 0x00000100;
constexpr uint32_t MMIO_DELETE        = 0x00000200;
constexpr uint32_t MMIO_CREATE        = 0x00001000;
constexpr uint32_t MMIO_DEFAULTBUFFER = 0x00002000;
constexpr uint32_t MMIO_EXIST         = 0x00004000;
constexpr uint32_t MMIO_ALLOCBUF      = 0x00010000;
constexpr uint32_t MMIO_INSTALLPROC   = 0x00010000;
constexpr uint32_t MMIO_GETTEMP       = 0x00020000;
constexpr uint32_t MMIO_REMOVEPROC    = 0x00020000;
constexpr uint32_t MMIO_OPEN_VALID    = 0x0003FFFF;  // undocumented
constexpr uint32_t MMIO_FINDPROC      = 0x00040000;
constexpr uint32_t MMIO_DIRTY         = 0x10000000;
constexpr uint32_t MMIO_GLOBALPROC    = 0x10000000;
constexpr uint32_t MMIO_VALIDPROC     = 0x10070000;  // undocumented
constexpr uint32_t MMIOM_READ         = 0x00000000;
constexpr uint32_t MMIOM_WRITE        = 0x00000001;
constexpr uint32_t MMIOM_SEEK         = 0x00000002;
constexpr uint32_t MMIOM_OPEN         = 0x00000003;
constexpr uint32_t MMIOM_CLOSE        = 0x00000004;
constexpr uint32_t MMIOM_WRITEFLUSH   = 0x00000005;
constexpr uint32_t MMIOM_RENAME       = 0x00000006;
constexpr uint32_t MMIOM_USER         = 0x00008000;
constexpr uint32_t FOURCC_MEM         = 0x204D454D;
constexpr uint32_t FOURCC_DOS         = 0x20534F44;
constexpr uint32_t FOURCC_RIFF        = 0x46464952;
constexpr uint32_t FOURCC_LIST        = 0x5453494C;

// MCI: command messages
constexpr uint16_t MCI_OPEN          = 0x0803;
constexpr uint16_t MCI_CLOSE         = 0x0804;
constexpr uint16_t MCI_ESCAPE        = 0x0805;
constexpr uint16_t MCI_PLAY          = 0x0806;
constexpr uint16_t MCI_SEEK          = 0x0807;
constexpr uint16_t MCI_STOP          = 0x0808;
constexpr uint16_t MCI_PAUSE         = 0x0809;
constexpr uint16_t MCI_INFO          = 0x080A;
constexpr uint16_t MCI_GETDEVCAPS    = 0x080B;
constexpr uint16_t MCI_SPIN          = 0x080C;
constexpr uint16_t MCI_SET           = 0x080D;
constexpr uint16_t MCI_STEP          = 0x080E;
constexpr uint16_t MCI_RECORD        = 0x080F;
constexpr uint16_t MCI_SYSINFO       = 0x0810;
constexpr uint16_t MCI_BREAK         = 0x0811;
constexpr uint16_t MCI_SOUND         = 0x0812;
constexpr uint16_t MCI_SAVE          = 0x0813;
constexpr uint16_t MCI_STATUS        = 0x0814;
constexpr uint16_t MCI_CUE           = 0x0830;
constexpr uint16_t MCI_REALIZE       = 0x0840;
constexpr uint16_t MCI_WINDOW        = 0x0841;
constexpr uint16_t MCI_PUT           = 0x0842;
constexpr uint16_t MCI_WHERE         = 0x0843;
constexpr uint16_t MCI_FREEZE        = 0x0844;
constexpr uint16_t MCI_UNFREEZE      = 0x0845;
constexpr uint16_t MCI_LOAD          = 0x0850;
constexpr uint16_t MCI_CUT           = 0x0851;
constexpr uint16_t MCI_COPY          = 0x0852;
constexpr uint16_t MCI_PASTE         = 0x0853;
constexpr uint16_t MCI_UPDATE        = 0x0854;
constexpr uint16_t MCI_RESUME        = 0x0855;
constexpr uint16_t MCI_DELETE        = 0x0856;
constexpr uint16_t MCI_USER_MESSAGES = 0x0C00;

// MCI: device id and device types
constexpr uint16_t MCI_DEVTYPE_VCR            = 0x0201;
constexpr uint16_t MCI_DEVTYPE_FIRST          = 0x0201;
constexpr uint16_t MCI_DEVTYPE_VIDEODISC      = 0x0202;
constexpr uint16_t MCI_DEVTYPE_OVERLAY        = 0x0203;
constexpr uint16_t MCI_DEVTYPE_CD_AUDIO       = 0x0204;
constexpr uint16_t MCI_DEVTYPE_DAT            = 0x0205;
constexpr uint16_t MCI_DEVTYPE_SCANNER        = 0x0206;
constexpr uint16_t MCI_DEVTYPE_ANIMATION      = 0x0207;
constexpr uint16_t MCI_DEVTYPE_DIGITAL_VIDEO  = 0x0208;
constexpr uint16_t MCI_DEVTYPE_OTHER          = 0x0209;
constexpr uint16_t MCI_DEVTYPE_WAVEFORM_AUDIO = 0x020A;
constexpr uint16_t MCI_DEVTYPE_SEQUENCER      = 0x020B;
constexpr uint16_t MCI_DEVTYPE_LAST           = 0x020B;
constexpr uint16_t MCI_ALL_DEVICE_ID          = 0xFFFF;

// MCI: modes, notifications and time formats
constexpr uint16_t MCI_FORMAT_MILLISECONDS = 0x0000;
constexpr uint16_t MCI_FORMAT_HMS          = 0x0001;
constexpr uint16_t MCI_NOTIFY_SUCCESSFUL   = 0x0001;
constexpr uint16_t MCI_FORMAT_MSF          = 0x0002;
constexpr uint16_t MCI_NOTIFY_SUPERSEDED   = 0x0002;
constexpr uint16_t MCI_FORMAT_FRAMES       = 0x0003;
constexpr uint16_t MCI_FORMAT_SMPTE_24     = 0x0004;
constexpr uint16_t MCI_NOTIFY_ABORTED      = 0x0004;
constexpr uint16_t MCI_FORMAT_SMPTE_25     = 0x0005;
constexpr uint16_t MCI_FORMAT_SMPTE_30     = 0x0006;
constexpr uint16_t MCI_FORMAT_SMPTE_30DROP = 0x0007;
constexpr uint16_t MCI_FORMAT_BYTES        = 0x0008;
constexpr uint16_t MCI_NOTIFY_FAILURE      = 0x0008;
constexpr uint16_t MCI_FORMAT_SAMPLES      = 0x0009;
constexpr uint16_t MCI_FORMAT_TMSF         = 0x000A;
constexpr uint16_t MCI_MODE_NOT_READY      = 0x020C;
constexpr uint16_t MCI_MODE_STOP           = 0x020D;
constexpr uint16_t MCI_MODE_PLAY           = 0x020E;
constexpr uint16_t MCI_MODE_RECORD         = 0x020F;
constexpr uint16_t MCI_MODE_SEEK           = 0x0210;
constexpr uint16_t MCI_MODE_PAUSE          = 0x0211;
constexpr uint16_t MCI_MODE_OPEN           = 0x0212;

// MCI: command flags and items. Flags go in the 32-bit dwFlags parameter; items go in 32-bit
// structure members.
constexpr uint32_t MCI_SET_AUDIO_ALL               = 0x00000000;
constexpr uint32_t MCI_ANIM_WINDOW_DEFAULT         = 0x00000000;
constexpr uint32_t MCI_OVLY_WINDOW_DEFAULT         = 0x00000000;
constexpr uint32_t MCI_NOTIFY                      = 0x00000001;
constexpr uint32_t MCI_STATUS_LENGTH               = 0x00000001;
constexpr uint32_t MCI_GETDEVCAPS_CAN_RECORD       = 0x00000001;
constexpr uint32_t MCI_SET_AUDIO_LEFT              = 0x00000001;
constexpr uint32_t MCI_WAIT                        = 0x00000002;
constexpr uint32_t MCI_STATUS_POSITION             = 0x00000002;
constexpr uint32_t MCI_GETDEVCAPS_HAS_AUDIO        = 0x00000002;
constexpr uint32_t MCI_SET_AUDIO_RIGHT             = 0x00000002;
constexpr uint32_t MCI_STATUS_NUMBER_OF_TRACKS     = 0x00000003;
constexpr uint32_t MCI_GETDEVCAPS_HAS_VIDEO        = 0x00000003;
constexpr uint32_t MCI_FROM                        = 0x00000004;
constexpr uint32_t MCI_STATUS_MODE                 = 0x00000004;
constexpr uint32_t MCI_GETDEVCAPS_DEVICE_TYPE      = 0x00000004;
constexpr uint32_t MCI_STATUS_MEDIA_PRESENT        = 0x00000005;
constexpr uint32_t MCI_GETDEVCAPS_USES_FILES       = 0x00000005;
constexpr uint32_t MCI_STATUS_TIME_FORMAT          = 0x00000006;
constexpr uint32_t MCI_GETDEVCAPS_COMPOUND_DEVICE  = 0x00000006;
constexpr uint32_t MCI_STATUS_READY                = 0x00000007;
constexpr uint32_t MCI_GETDEVCAPS_CAN_EJECT        = 0x00000007;
constexpr uint32_t MCI_TO                          = 0x00000008;
constexpr uint32_t MCI_STATUS_CURRENT_TRACK        = 0x00000008;
constexpr uint32_t MCI_GETDEVCAPS_CAN_PLAY         = 0x00000008;
constexpr uint32_t MCI_GETDEVCAPS_CAN_SAVE         = 0x00000009;
constexpr uint32_t MCI_TRACK                       = 0x00000010;
constexpr uint32_t MCI_OPEN_SHAREABLE              = 0x00000100;
constexpr uint32_t MCI_SEEK_TO_START               = 0x00000100;
constexpr uint32_t MCI_STATUS_ITEM                 = 0x00000100;
constexpr uint32_t MCI_INFO_PRODUCT                = 0x00000100;
constexpr uint32_t MCI_GETDEVCAPS_ITEM             = 0x00000100;
constexpr uint32_t MCI_SYSINFO_QUANTITY            = 0x00000100;
constexpr uint32_t MCI_SET_DOOR_OPEN               = 0x00000100;
constexpr uint32_t MCI_BREAK_KEY                   = 0x00000100;
constexpr uint32_t MCI_RECORD_INSERT               = 0x00000100;
constexpr uint32_t MCI_SOUND_NAME                  = 0x00000100;
constexpr uint32_t MCI_SAVE_FILE                   = 0x00000100;
constexpr uint32_t MCI_LOAD_FILE                   = 0x00000100;
constexpr uint32_t MCI_VD_ESCAPE_STRING            = 0x00000100;
constexpr uint32_t MCI_OPEN_ELEMENT                = 0x00000200;
constexpr uint32_t MCI_SEEK_TO_END                 = 0x00000200;
constexpr uint32_t MCI_STATUS_START                = 0x00000200;
constexpr uint32_t MCI_INFO_FILE                   = 0x00000200;
constexpr uint32_t MCI_SYSINFO_OPEN                = 0x00000200;
constexpr uint32_t MCI_SET_DOOR_CLOSED             = 0x00000200;
constexpr uint32_t MCI_BREAK_HWND                  = 0x00000200;
constexpr uint32_t MCI_RECORD_OVERWRITE            = 0x00000200;
constexpr uint32_t MCI_OPEN_ALIAS                  = 0x00000400;
constexpr uint32_t MCI_SYSINFO_NAME                = 0x00000400;
constexpr uint32_t MCI_SET_TIME_FORMAT             = 0x00000400;
constexpr uint32_t MCI_BREAK_OFF                   = 0x00000400;
constexpr uint32_t MCI_VD_MODE_PARK                = 0x00000401;
constexpr uint32_t MCI_VD_MEDIA_CLV                = 0x00000402;
constexpr uint32_t MCI_VD_MEDIA_CAV                = 0x00000403;
constexpr uint32_t MCI_VD_MEDIA_OTHER              = 0x00000404;
constexpr uint32_t MCI_SEQ_DIV_PPQN                = 0x000004C0;
constexpr uint32_t MCI_SEQ_DIV_SMPTE_24            = 0x000004C1;
constexpr uint32_t MCI_SEQ_DIV_SMPTE_25            = 0x000004C2;
constexpr uint32_t MCI_SEQ_DIV_SMPTE_30DROP        = 0x000004C3;
constexpr uint32_t MCI_SEQ_DIV_SMPTE_30            = 0x000004C4;
constexpr uint32_t MCI_OPEN_ELEMENT_ID             = 0x00000800;
constexpr uint32_t MCI_SYSINFO_INSTALLNAME         = 0x00000800;
constexpr uint32_t MCI_SET_AUDIO                   = 0x00000800;
constexpr uint32_t MCI_OPEN_TYPE_ID                = 0x00001000;
constexpr uint32_t MCI_SET_VIDEO                   = 0x00001000;
constexpr uint32_t MCI_OPEN_TYPE                   = 0x00002000;
constexpr uint32_t MCI_SET_ON                      = 0x00002000;
constexpr uint32_t MCI_SET_OFF                     = 0x00004000;
constexpr uint32_t MCI_VD_FORMAT_TRACK             = 0x00004001;
constexpr uint32_t MCI_WAVE_STATUS_FORMATTAG       = 0x00004001;
constexpr uint32_t MCI_WAVE_GETDEVCAPS_INPUTS      = 0x00004001;
constexpr uint32_t MCI_SEQ_FORMAT_SONGPTR          = 0x00004001;
constexpr uint32_t MCI_ANIM_STATUS_SPEED           = 0x00004001;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_CAN_REVERSE = 0x00004001;
constexpr uint32_t MCI_OVLY_STATUS_HWND            = 0x00004001;
constexpr uint32_t MCI_OVLY_GETDEVCAPS_CAN_STRETCH = 0x00004001;
constexpr uint32_t MCI_VD_STATUS_SPEED             = 0x00004002;
constexpr uint32_t MCI_VD_GETDEVCAPS_CAN_REVERSE   = 0x00004002;
constexpr uint32_t MCI_WAVE_STATUS_CHANNELS        = 0x00004002;
constexpr uint32_t MCI_WAVE_GETDEVCAPS_OUTPUTS     = 0x00004002;
constexpr uint32_t MCI_SEQ_FILE                    = 0x00004002;
constexpr uint32_t MCI_SEQ_STATUS_TEMPO            = 0x00004002;
constexpr uint32_t MCI_ANIM_STATUS_FORWARD         = 0x00004002;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_FAST_RATE   = 0x00004002;
constexpr uint32_t MCI_OVLY_STATUS_STRETCH         = 0x00004002;
constexpr uint32_t MCI_OVLY_GETDEVCAPS_CAN_FREEZE  = 0x00004002;
constexpr uint32_t MCI_VD_STATUS_FORWARD           = 0x00004003;
constexpr uint32_t MCI_VD_GETDEVCAPS_FAST_RATE     = 0x00004003;
constexpr uint32_t MCI_WAVE_STATUS_SAMPLESPERSEC   = 0x00004003;
constexpr uint32_t MCI_SEQ_MIDI                    = 0x00004003;
constexpr uint32_t MCI_SEQ_STATUS_PORT             = 0x00004003;
constexpr uint32_t MCI_ANIM_STATUS_HWND            = 0x00004003;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_SLOW_RATE   = 0x00004003;
constexpr uint32_t MCI_OVLY_GETDEVCAPS_MAX_WINDOWS = 0x00004003;
constexpr uint32_t MCI_VD_STATUS_MEDIA_TYPE        = 0x00004004;
constexpr uint32_t MCI_VD_GETDEVCAPS_SLOW_RATE     = 0x00004004;
constexpr uint32_t MCI_WAVE_STATUS_AVGBYTESPERSEC  = 0x00004004;
constexpr uint32_t MCI_SEQ_SMPTE                   = 0x00004004;
constexpr uint32_t MCI_ANIM_STATUS_HPAL            = 0x00004004;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_NORMAL_RATE = 0x00004004;
constexpr uint32_t MCI_VD_STATUS_SIDE              = 0x00004005;
constexpr uint32_t MCI_VD_GETDEVCAPS_NORMAL_RATE   = 0x00004005;
constexpr uint32_t MCI_WAVE_STATUS_BLOCKALIGN      = 0x00004005;
constexpr uint32_t MCI_ANIM_STATUS_STRETCH         = 0x00004005;
constexpr uint32_t MCI_VD_STATUS_DISC_SIZE         = 0x00004006;
constexpr uint32_t MCI_WAVE_STATUS_BITSPERSAMPLE   = 0x00004006;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_PALETTES    = 0x00004006;
constexpr uint32_t MCI_WAVE_STATUS_LEVEL           = 0x00004007;
constexpr uint32_t MCI_SEQ_STATUS_SLAVE            = 0x00004007;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_CAN_STRETCH = 0x00004007;
constexpr uint32_t MCI_SEQ_STATUS_MASTER           = 0x00004008;
constexpr uint32_t MCI_ANIM_GETDEVCAPS_MAX_WINDOWS = 0x00004008;
constexpr uint32_t MCI_SEQ_STATUS_OFFSET           = 0x00004009;
constexpr uint32_t MCI_SEQ_STATUS_DIVTYPE          = 0x0000400A;
constexpr uint32_t MCI_SEQ_NONE                    = 0x0000FFFD;
constexpr uint32_t MCI_VD_PLAY_REVERSE             = 0x00010000;
constexpr uint32_t MCI_VD_SEEK_REVERSE             = 0x00010000;
constexpr uint32_t MCI_VD_GETDEVCAPS_CLV           = 0x00010000;
constexpr uint32_t MCI_VD_SPIN_UP                  = 0x00010000;
constexpr uint32_t MCI_VD_STEP_FRAMES              = 0x00010000;
constexpr uint32_t MCI_WAVE_OPEN_BUFFER            = 0x00010000;
constexpr uint32_t MCI_WAVE_SET_FORMATTAG          = 0x00010000;
constexpr uint32_t MCI_SEQ_SET_TEMPO               = 0x00010000;
constexpr uint32_t MCI_ANIM_OPEN_WS                = 0x00010000;
constexpr uint32_t MCI_ANIM_PLAY_SPEED             = 0x00010000;
constexpr uint32_t MCI_ANIM_STEP_REVERSE           = 0x00010000;
constexpr uint32_t MCI_ANIM_INFO_TEXT              = 0x00010000;
constexpr uint32_t MCI_ANIM_REALIZE_NORM           = 0x00010000;
constexpr uint32_t MCI_ANIM_WINDOW_HWND            = 0x00010000;
constexpr uint32_t MCI_ANIM_RECT                   = 0x00010000;
constexpr uint32_t MCI_OVLY_OPEN_WS                = 0x00010000;
constexpr uint32_t MCI_OVLY_INFO_TEXT              = 0x00010000;
constexpr uint32_t MCI_OVLY_WINDOW_HWND            = 0x00010000;
constexpr uint32_t MCI_OVLY_RECT                   = 0x00010000;
constexpr uint32_t MCI_VD_PLAY_FAST                = 0x00020000;
constexpr uint32_t MCI_VD_GETDEVCAPS_CAV           = 0x00020000;
constexpr uint32_t MCI_VD_SPIN_DOWN                = 0x00020000;
constexpr uint32_t MCI_VD_STEP_REVERSE             = 0x00020000;
constexpr uint32_t MCI_WAVE_SET_CHANNELS           = 0x00020000;
constexpr uint32_t MCI_SEQ_SET_PORT                = 0x00020000;
constexpr uint32_t MCI_ANIM_OPEN_PARENT            = 0x00020000;
constexpr uint32_t MCI_ANIM_PLAY_REVERSE           = 0x00020000;
constexpr uint32_t MCI_ANIM_STEP_FRAMES            = 0x00020000;
constexpr uint32_t MCI_ANIM_REALIZE_BKGD           = 0x00020000;
constexpr uint32_t MCI_ANIM_PUT_SOURCE             = 0x00020000;
constexpr uint32_t MCI_ANIM_WHERE_SOURCE           = 0x00020000;
constexpr uint32_t MCI_ANIM_UPDATE_HDC             = 0x00020000;
constexpr uint32_t MCI_OVLY_OPEN_PARENT            = 0x00020000;
constexpr uint32_t MCI_OVLY_PUT_SOURCE             = 0x00020000;
constexpr uint32_t MCI_OVLY_WHERE_SOURCE           = 0x00020000;
constexpr uint32_t MCI_VD_PLAY_SPEED               = 0x00040000;
constexpr uint32_t MCI_WAVE_SET_SAMPLESPERSEC      = 0x00040000;
constexpr uint32_t MCI_SEQ_SET_SLAVE               = 0x00040000;
constexpr uint32_t MCI_ANIM_OPEN_NOSTATIC          = 0x00040000;
constexpr uint32_t MCI_ANIM_PLAY_FAST              = 0x00040000;
constexpr uint32_t MCI_ANIM_WINDOW_STATE           = 0x00040000;
constexpr uint32_t MCI_ANIM_PUT_DESTINATION        = 0x00040000;
constexpr uint32_t MCI_ANIM_WHERE_DESTINATION      = 0x00040000;
constexpr uint32_t MCI_OVLY_WINDOW_STATE           = 0x00040000;
constexpr uint32_t MCI_OVLY_PUT_DESTINATION        = 0x00040000;
constexpr uint32_t MCI_OVLY_WHERE_DESTINATION      = 0x00040000;
constexpr uint32_t MCI_VD_PLAY_SCAN                = 0x00080000;
constexpr uint32_t MCI_WAVE_SET_AVGBYTESPERSEC     = 0x00080000;
constexpr uint32_t MCI_SEQ_SET_MASTER              = 0x00080000;
constexpr uint32_t MCI_ANIM_PLAY_SLOW              = 0x00080000;
constexpr uint32_t MCI_ANIM_WINDOW_TEXT            = 0x00080000;
constexpr uint32_t MCI_OVLY_WINDOW_TEXT            = 0x00080000;
constexpr uint32_t MCI_OVLY_PUT_FRAME              = 0x00080000;
constexpr uint32_t MCI_OVLY_WHERE_FRAME            = 0x00080000;
constexpr uint32_t MCI_VD_PLAY_SLOW                = 0x00100000;
constexpr uint32_t MCI_WAVE_SET_BLOCKALIGN         = 0x00100000;
constexpr uint32_t MCI_ANIM_PLAY_SCAN              = 0x00100000;
constexpr uint32_t MCI_ANIM_WINDOW_ENABLE_STRETCH  = 0x00100000;
constexpr uint32_t MCI_OVLY_WINDOW_ENABLE_STRETCH  = 0x00100000;
constexpr uint32_t MCI_OVLY_PUT_VIDEO              = 0x00100000;
constexpr uint32_t MCI_OVLY_WHERE_VIDEO            = 0x00100000;
constexpr uint32_t MCI_WAVE_SET_BITSPERSAMPLE      = 0x00200000;
constexpr uint32_t MCI_ANIM_WINDOW_DISABLE_STRETCH = 0x00200000;
constexpr uint32_t MCI_OVLY_WINDOW_DISABLE_STRETCH = 0x00200000;
constexpr uint32_t MCI_WAVE_INPUT                  = 0x00400000;
constexpr uint32_t MCI_WAVE_OUTPUT                 = 0x00800000;
constexpr uint32_t MCI_SEQ_SET_OFFSET              = 0x01000000;
constexpr uint32_t MCI_WAVE_SET_ANYINPUT           = 0x04000000;
constexpr uint32_t MCI_WAVE_SET_ANYOUTPUT          = 0x08000000;

// ========================================================================================
// MMDDK
// ========================================================================================

// Driver-side messages and MCI command tables. From the driver kit; needed only by driver-level
// emulation.
constexpr uint16_t DCB_NULL                   = 0x0000;
constexpr uint16_t DCB_WINDOW                 = 0x0001;
constexpr uint16_t DCB_TASK                   = 0x0002;
constexpr uint16_t DCB_FUNCTION               = 0x0003;
constexpr uint16_t DCB_TYPEMASK               = 0x0007;
constexpr uint16_t DCB_NOSWITCH               = 0x0008;
constexpr uint16_t VADMAD_Device_ID           = 0x0444;
constexpr uint16_t MAXWAVEDRIVERS             = 0x000A;
constexpr uint16_t MAXMIDIDRIVERS             = 0x000A;
constexpr uint16_t MAXAUXDRIVERS              = 0x000A;
constexpr uint16_t DRVM_INIT                  = 0x0064;
constexpr uint16_t DRVM_USER                  = 0x4000;
constexpr uint16_t WODM_GETNUMDEVS            = 0x0003;
constexpr uint16_t WODM_GETDEVCAPS            = 0x0004;
constexpr uint16_t WODM_OPEN                  = 0x0005;
constexpr uint16_t WODM_CLOSE                 = 0x0006;
constexpr uint16_t WODM_PREPARE               = 0x0007;
constexpr uint16_t WODM_UNPREPARE             = 0x0008;
constexpr uint16_t WODM_WRITE                 = 0x0009;
constexpr uint16_t WODM_PAUSE                 = 0x000A;
constexpr uint16_t WODM_RESTART               = 0x000B;
constexpr uint16_t WODM_RESET                 = 0x000C;
constexpr uint16_t WODM_GETPOS                = 0x000D;
constexpr uint16_t WODM_GETPITCH              = 0x000E;
constexpr uint16_t WODM_SETPITCH              = 0x000F;
constexpr uint16_t WODM_GETVOLUME             = 0x0010;
constexpr uint16_t WODM_SETVOLUME             = 0x0011;
constexpr uint16_t WODM_GETPLAYBACKRATE       = 0x0012;
constexpr uint16_t WODM_SETPLAYBACKRATE       = 0x0013;
constexpr uint16_t WODM_BREAKLOOP             = 0x0014;
constexpr uint16_t WODM_INIT                  = 0x0064;
constexpr uint16_t WIDM_GETNUMDEVS            = 0x0032;
constexpr uint16_t WIDM_GETDEVCAPS            = 0x0033;
constexpr uint16_t WIDM_OPEN                  = 0x0034;
constexpr uint16_t WIDM_CLOSE                 = 0x0035;
constexpr uint16_t WIDM_PREPARE               = 0x0036;
constexpr uint16_t WIDM_UNPREPARE             = 0x0037;
constexpr uint16_t WIDM_ADDBUFFER             = 0x0038;
constexpr uint16_t WIDM_START                 = 0x0039;
constexpr uint16_t WIDM_STOP                  = 0x003A;
constexpr uint16_t WIDM_RESET                 = 0x003B;
constexpr uint16_t WIDM_GETPOS                = 0x003C;
constexpr uint16_t WIDM_INIT                  = 0x0064;
constexpr uint16_t MODM_GETNUMDEVS            = 0x0001;
constexpr uint16_t MODM_GETDEVCAPS            = 0x0002;
constexpr uint16_t MODM_OPEN                  = 0x0003;
constexpr uint16_t MODM_CLOSE                 = 0x0004;
constexpr uint16_t MODM_PREPARE               = 0x0005;
constexpr uint16_t MODM_UNPREPARE             = 0x0006;
constexpr uint16_t MODM_DATA                  = 0x0007;
constexpr uint16_t MODM_LONGDATA              = 0x0008;
constexpr uint16_t MODM_RESET                 = 0x0009;
constexpr uint16_t MODM_GETVOLUME             = 0x000A;
constexpr uint16_t MODM_SETVOLUME             = 0x000B;
constexpr uint16_t MODM_CACHEPATCHES          = 0x000C;
constexpr uint16_t MODM_CACHEDRUMPATCHES      = 0x000D;
constexpr uint16_t MODM_INIT                  = 0x0064;
constexpr uint16_t MIDM_GETNUMDEVS            = 0x0035;
constexpr uint16_t MIDM_GETDEVCAPS            = 0x0036;
constexpr uint16_t MIDM_OPEN                  = 0x0037;
constexpr uint16_t MIDM_CLOSE                 = 0x0038;
constexpr uint16_t MIDM_PREPARE               = 0x0039;
constexpr uint16_t MIDM_UNPREPARE             = 0x003A;
constexpr uint16_t MIDM_ADDBUFFER             = 0x003B;
constexpr uint16_t MIDM_START                 = 0x003C;
constexpr uint16_t MIDM_STOP                  = 0x003D;
constexpr uint16_t MIDM_RESET                 = 0x003E;
constexpr uint16_t MIDM_INIT                  = 0x0064;
constexpr uint16_t AUXM_INIT                  = 0x0064;
constexpr uint16_t AUXDM_GETNUMDEVS           = 0x0003;
constexpr uint16_t AUXDM_GETDEVCAPS           = 0x0004;
constexpr uint16_t AUXDM_GETVOLUME            = 0x0005;
constexpr uint16_t AUXDM_SETVOLUME            = 0x0006;
constexpr uint16_t TDD_KILLTIMEREVENT         = 0x0800;
constexpr uint16_t TDD_SETTIMEREVENT          = 0x0804;
constexpr uint16_t TDD_GETSYSTEMTIME          = 0x0808;
constexpr uint16_t TDD_GETDEVCAPS             = 0x080C;
constexpr uint16_t TDD_BEGINMINPERIOD         = 0x0810;
constexpr uint16_t TDD_ENDMINPERIOD           = 0x0814;
constexpr uint16_t JDD_GETNUMDEVS             = 0x0801;
constexpr uint16_t JDD_GETDEVCAPS             = 0x0802;
constexpr uint16_t JDD_GETPOS                 = 0x0901;
constexpr uint16_t JDD_SETCALIBRATION         = 0x0902;
constexpr uint16_t MCI_COMMAND_HEAD           = 0x0000;
constexpr uint16_t MCI_STRING                 = 0x0001;
constexpr uint16_t MCI_INTEGER                = 0x0002;
constexpr uint16_t MCI_END_COMMAND            = 0x0003;
constexpr uint16_t MCI_RETURN                 = 0x0004;
constexpr uint16_t MCI_FLAG                   = 0x0005;
constexpr uint16_t MCI_END_COMMAND_LIST       = 0x0006;
constexpr uint16_t MCI_RECT                   = 0x0007;
constexpr uint16_t MCI_CONSTANT               = 0x0008;
constexpr uint16_t MCI_END_CONSTANT           = 0x0009;
constexpr uint16_t MCI_MAX_DEVICE_TYPE_LENGTH = 0x0050;
constexpr uint16_t MCI_FALSE                  = 0x0213;
constexpr uint16_t MCI_TRUE                   = 0x0214;
constexpr uint16_t MCI_FORMAT_RETURN_BASE     = 0x0215;
constexpr uint16_t MCI_FORMAT_MILLISECONDS_S  = 0x0215;
constexpr uint16_t MCI_FORMAT_HMS_S           = 0x0216;
constexpr uint16_t MCI_FORMAT_MSF_S           = 0x0217;
constexpr uint16_t MCI_FORMAT_FRAMES_S        = 0x0218;
constexpr uint16_t MCI_FORMAT_SMPTE_24_S      = 0x0219;
constexpr uint16_t MCI_FORMAT_SMPTE_25_S      = 0x021A;
constexpr uint16_t MCI_FORMAT_SMPTE_30_S      = 0x021B;
constexpr uint16_t MCI_FORMAT_SMPTE_30DROP_S  = 0x021C;
constexpr uint16_t MCI_FORMAT_BYTES_S         = 0x021D;
constexpr uint16_t MCI_FORMAT_SAMPLES_S       = 0x021E;
constexpr uint16_t MCI_FORMAT_TMSF_S          = 0x021F;
constexpr uint16_t MCI_VD_FORMAT_TRACK_S      = 0x0405;
constexpr uint16_t MCI_SEQ_MAPPER_S           = 0x04C5;
constexpr uint16_t MCI_SEQ_FILE_S             = 0x04C6;
constexpr uint16_t MCI_SEQ_MIDI_S             = 0x04C7;
constexpr uint16_t MCI_SEQ_SMPTE_S            = 0x04C8;
constexpr uint16_t MCI_SEQ_FORMAT_SONGPTR_S   = 0x04C9;
constexpr uint16_t MCI_SEQ_NONE_S             = 0x04CA;
constexpr uint16_t MCI_OPEN_DRIVER            = 0x0801;
constexpr uint16_t MCI_CLOSE_DRIVER           = 0x0802;
constexpr uint16_t MCI_NO_COMMAND_TABLE       = 0xFFFF;
constexpr uint32_t MCI_RESOURCE_RETURNED      = 0x00010000;
constexpr uint32_t MCI_COLONIZED3_RETURN      = 0x00020000;
constexpr uint32_t MCI_COLONIZED4_RETURN      = 0x00040000;
constexpr uint32_t MCI_INTEGER_RETURNED       = 0x00080000;
constexpr uint32_t MCI_RESOURCE_DRIVER        = 0x00100000;
constexpr uint16_t WAVE_FORMAT_PCM_S          = 0x0480;
constexpr uint16_t WAVE_MAPPER_S              = 0x0481;
constexpr uint16_t MIDIMAPPER_S               = 0x04CB;
constexpr uint16_t TASKERR_NOTASKSUPPORT      = 0x0001;
constexpr uint16_t TASKERR_OUTOFMEMORY        = 0x0002;

}  // namespace win16
