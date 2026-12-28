# Win16 structures, resources, messages and constants

Reference for MacWin3 implementers. It describes the 16-bit layout an application sees in guest memory, not host types. The constants are also available to C++ in `src/common/win16_consts.h` (namespace `win16`); both lists are generated from the same data.

Contents: 1 conventions, 2 callbacks, 3 structures, 4 binary resource formats, 5 messages, 6 constants, 7 sources and confidence.

## 1. Conventions

| Type here | Bytes | Win16 types |
|---|--:|---|
| byte, char | 1 | BYTE, char |
| word | 2 | WORD, UINT, WPARAM, ATOM |
| sword | 2 | int, short (signed) |
| bool | 2 | BOOL, 0 or nonzero |
| handle | 2 | every USER, GDI, KERNEL and MMSYSTEM handle |
| dword | 4 | DWORD, LPARAM, COLORREF, FOURCC, DDEML handles |
| long | 4 | LONG (signed), LRESULT |
| segptr, procptr | 4 | far pointers: offset word first, then selector |
| nearptr | 2 | offset only |
| POINT | 4 | sword x, sword y |
| RECT | 8 | sword left, top, right, bottom |

- All structures are packed to one byte. Members can sit at odd offsets.
- Everything is little-endian. Offsets and sizes are decimal bytes, values with 0x are hexadecimal.
- A word result is returned in AX, a dword result in DX:AX (DX is the high word).
- COLORREF is 0x00BBGGRR. High byte 1 means a palette index in the low word (PALETTEINDEX), 2 means a palette-relative RGB value (PALETTERGB).
- MAKEINTRESOURCE and MAKEINTATOM values are far pointers with selector 0 and the integer as offset. Every "string" argument for a name or class can be one.
- Negative results of int functions are 16-bit values. Message results are 32-bit, so LB_ERR and CB_ERR must fill DX as well.

## 2. Callbacks

The guest procedures below are pascal: arguments are pushed left to right and the procedure removes them.

| Callback | Arguments | Bytes | Result |
|---|---|--:|---|
| window procedure | handle hwnd, word message, word wParam, dword lParam | 10 | dword |
| dialog procedure | same | 10 | word |
| common dialog hook | same | 10 | word |
| timer procedure | handle hwnd, word WM_TIMER, word id, dword time | 10 | none |
| hook procedure | sword code, word wParam, dword lParam | 8 | dword |
| EnumWindows, EnumChildWindows, EnumTaskWindows | handle hwnd, dword lParam | 6 | word |
| EnumProps | handle hwnd, segptr name, handle data | 8 | word |
| EnumFonts, EnumFontFamilies | segptr LOGFONT or ENUMLOGFONT, segptr metrics, sword type, dword lParam | 14 | word |
| EnumObjects | segptr LOGPEN or LOGBRUSH, dword lParam | 8 | word |
| EnumMetaFile | handle hdc, segptr HANDLETABLE, segptr METARECORD, sword count, dword lParam | 16 | word |
| LineDDA | sword x, sword y, dword lParam | 8 | none |
| GrayString | handle hdc, dword data, sword count | 8 | word |
| SetAbortProc | handle hdc, sword code | 4 | word |
| edit word break | segptr text, sword current, sword length, sword code | 10 | word |
| GlobalNotify | handle block | 2 | word |
| resource handler | handle block, handle instance, handle resource info | 6 | handle |
| installable driver | dword id, handle driver, word message, dword p1, dword p2 | 16 | dword |
| waveform and MIDI | handle device, word message, dword instance, dword p1, dword p2 | 16 | none |
| timeSetEvent | word id, word 0, dword user, dword 0, dword 0 | 16 | none |
| mmio procedure | segptr MMIOINFO, word message, dword p1, dword p2 | 14 | dword |
| MCI yield | word device, dword data | 6 | word |
| DDEML | word type, word format, dword conversation, dword hsz1, dword hsz2, dword data, dword d1, dword d2 | 28 | dword |
| ToolHelp notification | word id, dword data | 6 | word |
| CPlApplet | handle hwnd, word message, dword p1, dword p2 | 12 | dword |
| WEP | sword code | 2 | word |

When USER calls a window procedure it loads AX with the data segment of the window's instance, and sets DS and ES to the stack segment. Procedures exported without MakeProcInstance rely on AX, so a caller of guest callbacks should do the same. A MakeProcInstance thunk loads AX itself.

## 3. Structures

### Window management

#### MSG (18 bytes)

Filled by GetMessage and PeekMessage; passed to TranslateMessage, DispatchMessage and message hooks.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hwnd |  |
| 2 | 2 | word | message |  |
| 4 | 2 | word | wParam | 16 bits, not 32 |
| 6 | 4 | dword | lParam |  |
| 10 | 4 | dword | time | milliseconds, same clock as GetTickCount |
| 14 | 4 | POINT | pt | cursor position in screen coordinates when the message was posted |

#### WNDCLASS (26 bytes)

Argument of RegisterClass, which copies it, and of GetClassInfo.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | style | CS_ flags |
| 2 | 4 | segptr | lpfnWndProc | far procedure, 10 argument bytes |
| 6 | 2 | sword | cbClsExtra | extra bytes per class |
| 8 | 2 | sword | cbWndExtra | extra bytes per window; 30 (DLGWINDOWEXTRA) for a private dialog class |
| 10 | 2 | handle | hInstance |  |
| 12 | 2 | handle | hIcon |  |
| 14 | 2 | handle | hCursor |  |
| 16 | 2 | handle | hbrBackground | brush handle, or COLOR_ index + 1, or 0 |
| 18 | 4 | segptr | lpszMenuName | string, or integer id with selector 0 |
| 22 | 4 | segptr | lpszClassName | string, or atom with selector 0 |

#### CREATESTRUCT (34 bytes)

lParam of WM_CREATE and WM_NCCREATE. The members run in the reverse order of the CreateWindowEx arguments, because it is the pushed argument block.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | segptr | lpCreateParams | last CreateWindow argument; points to MDICREATESTRUCT for MDI children |
| 4 | 2 | handle | hInstance |  |
| 6 | 2 | handle | hMenu | menu handle, or child id |
| 8 | 2 | handle | hwndParent |  |
| 10 | 2 | sword | cy |  |
| 12 | 2 | sword | cx |  |
| 14 | 2 | sword | y |  |
| 16 | 2 | sword | x |  |
| 18 | 4 | long | style | WS_ and control styles |
| 22 | 4 | segptr | lpszName |  |
| 26 | 4 | segptr | lpszClass | string or atom with selector 0 |
| 30 | 4 | dword | dwExStyle |  |

#### PAINTSTRUCT (32 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hdc |  |
| 2 | 2 | bool | fErase | nonzero: the application must erase the background itself |
| 4 | 8 | RECT | rcPaint | client coordinates |
| 12 | 2 | bool | fRestore | reserved for USER |
| 14 | 2 | bool | fIncUpdate | reserved for USER |
| 16 | 16 | byte[16] | rgbReserved | reserved |

#### MINMAXINFO (20 bytes)

lParam of WM_GETMINMAXINFO: five points.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | POINT | ptReserved |  |
| 4 | 4 | POINT | ptMaxSize | maximized width and height |
| 8 | 4 | POINT | ptMaxPosition | maximized top left |
| 12 | 4 | POINT | ptMinTrackSize | smallest tracking size |
| 16 | 4 | POINT | ptMaxTrackSize | largest tracking size |

#### WINDOWPOS (14 bytes)

lParam of WM_WINDOWPOSCHANGING (writable) and WM_WINDOWPOSCHANGED.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hwnd |  |
| 2 | 2 | handle | hwndInsertAfter | window or HWND_ value |
| 4 | 2 | sword | x |  |
| 6 | 2 | sword | y |  |
| 8 | 2 | sword | cx |  |
| 10 | 2 | sword | cy |  |
| 12 | 2 | word | flags | SWP_ flags |

#### NCCALCSIZE_PARAMS (28 bytes)

lParam of WM_NCCALCSIZE. When wParam is 0 only rgrc[0] is valid.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 24 | RECT[3] | rgrc | [0] in: new window rectangle, out: new client rectangle; [1] old window rectangle; [2] old client rectangle |
| 24 | 4 | segptr | lppos | WINDOWPOS of the move |

#### WINDOWPLACEMENT (22 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | length | must be 22 on input |
| 2 | 2 | word | flags | WPF_ flags |
| 4 | 2 | word | showCmd | SW_ value |
| 6 | 4 | POINT | ptMinPosition | icon position |
| 10 | 4 | POINT | ptMaxPosition | maximized position |
| 14 | 8 | RECT | rcNormalPosition | restored rectangle; screen coordinates for top-level windows, parent client coordinates for children |

#### MDICREATESTRUCT (26 bytes)

lParam of WM_MDICREATE.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | segptr | szClass |  |
| 4 | 4 | segptr | szTitle |  |
| 8 | 2 | handle | hOwner |  |
| 10 | 2 | sword | x | CW_USEDEFAULT (0x8000) allowed, also for y, cx, cy |
| 12 | 2 | sword | y |  |
| 14 | 2 | sword | cx |  |
| 16 | 2 | sword | cy |  |
| 18 | 4 | dword | style |  |
| 22 | 4 | dword | lParam | application data |

#### CLIENTCREATESTRUCT (4 bytes)

CreateWindow parameter of an MDICLIENT window.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hWindowMenu | popup that receives the child window list |
| 2 | 2 | word | idFirstChild | command id of the first child window entry |

### Owner-draw controls

#### DRAWITEMSTRUCT (26 bytes)

lParam of WM_DRAWITEM.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | CtlType | ODT_ |
| 2 | 2 | word | CtlID | control id; 0 for menus |
| 4 | 2 | word | itemID | item index, or menu command id; 0xFFFF for an empty list |
| 6 | 2 | word | itemAction | ODA_ bits |
| 8 | 2 | word | itemState | ODS_ bits |
| 10 | 2 | handle | hwndItem | control window; the menu handle for menus |
| 12 | 2 | handle | hDC |  |
| 14 | 8 | RECT | rcItem |  |
| 22 | 4 | dword | itemData | value from LB_/CB_SETITEMDATA or the menu item |

#### MEASUREITEMSTRUCT (14 bytes)

lParam of WM_MEASUREITEM. The receiver fills itemWidth (menus only) and itemHeight. There is no window handle.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | CtlType |  |
| 2 | 2 | word | CtlID |  |
| 4 | 2 | word | itemID | index for variable-height lists, 0xFFFF for the edit part of a combo box |
| 6 | 2 | word | itemWidth |  |
| 8 | 2 | word | itemHeight | the original stores one byte per item, so stay below 256 |
| 10 | 4 | dword | itemData |  |

#### DELETEITEMSTRUCT (12 bytes)

lParam of WM_DELETEITEM.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | CtlType |  |
| 2 | 2 | word | CtlID |  |
| 4 | 2 | word | itemID |  |
| 6 | 2 | handle | hwndItem |  |
| 8 | 4 | dword | itemData |  |

#### COMPAREITEMSTRUCT (18 bytes)

lParam of WM_COMPAREITEM. The answer is -1, 0 or 1 for item 1 sorting before, equal to or after item 2.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | CtlType |  |
| 2 | 2 | word | CtlID |  |
| 4 | 2 | handle | hwndItem |  |
| 6 | 2 | word | itemID1 |  |
| 8 | 4 | dword | itemData1 |  |
| 12 | 2 | word | itemID2 |  |
| 14 | 4 | dword | itemData2 |  |

### Hooks

#### EVENTMSG (10 bytes)

lParam of the journal hooks. The parameters are two words, not one wParam and lParam.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | message | WM_ mouse or key message |
| 2 | 2 | word | paramL | mouse: x; key: virtual key in the low byte, scan code in the high byte |
| 4 | 2 | word | paramH | mouse: y; key: repeat count, bit 15 set for extended keys |
| 6 | 4 | dword | time | milliseconds |

#### MOUSEHOOKSTRUCT (12 bytes)

lParam of WH_MOUSE; wParam is the message.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | POINT | pt | screen coordinates |
| 4 | 2 | handle | hwnd |  |
| 6 | 2 | word | wHitTestCode | HT_ code |
| 8 | 4 | dword | dwExtraInfo |  |

#### CBT_CREATEWND (6 bytes)

lParam of HCBT_CREATEWND; wParam is the new window.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | segptr | lpcs | CREATESTRUCT, writable |
| 4 | 2 | handle | hwndInsertAfter |  |

#### CBTACTIVATESTRUCT (4 bytes)

lParam of HCBT_ACTIVATE; wParam is the window about to be activated.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | bool | fMouse | nonzero when a click caused it |
| 2 | 2 | handle | hWndActive |  |

#### HARDWAREHOOKSTRUCT (10 bytes)

lParam of WH_HARDWARE.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hWnd |  |
| 2 | 2 | word | wMessage |  |
| 4 | 2 | word | wParam |  |
| 6 | 4 | dword | lParam |  |

#### DEBUGHOOKINFO (14 bytes)

lParam of WH_DEBUG; wParam is the type of the hook about to run.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | handle | hModuleHook | task that installed the hook |
| 2 | 4 | dword | reserved | reserved |
| 6 | 4 | dword | lParam | what the hook will receive |
| 10 | 2 | word | wParam |  |
| 12 | 2 | sword | code |  |

**WH_CALLWNDPROC** passes the caller's pushed SendMessage arguments, lowest address first: lParam (dword, 0), wParam (word, 4), message (word, 6), hwnd (handle, 8). Total 10 bytes. In 3.1 the hook may change them.

| Hook | wParam | lParam |
|---|---|---|
| WH_GETMESSAGE | 0 | segptr MSG |
| WH_CALLWNDPROC | nonzero when sender and receiver are different tasks (see note) | segptr to the block above |
| WH_MSGFILTER, WH_SYSMSGFILTER | 0 | segptr MSG; the code is a MSGF_ value |
| WH_KEYBOARD | virtual key | key data as in WM_KEYDOWN |
| WH_MOUSE | message | segptr MOUSEHOOKSTRUCT |
| WH_JOURNALRECORD, WH_JOURNALPLAYBACK | 0 | segptr EVENTMSG |
| WH_SHELL | window | 0 |
| WH_CBT, HCBT_MOVESIZE | window | segptr RECT |
| WH_CBT, HCBT_MINMAX | window | LOWORD: SW_ value |
| WH_CBT, HCBT_CREATEWND | window | segptr CBT_CREATEWND |
| WH_CBT, HCBT_DESTROYWND | window | 0 |
| WH_CBT, HCBT_ACTIVATE | window | segptr CBTACTIVATESTRUCT |
| WH_CBT, HCBT_CLICKSKIPPED | mouse message | segptr MOUSEHOOKSTRUCT |
| WH_CBT, HCBT_KEYSKIPPED | virtual key | key data |
| WH_CBT, HCBT_SYSCOMMAND | SC_ value | LOWORD x, HIWORD y |
| WH_CBT, HCBT_SETFOCUS | window gaining focus | LOWORD: window losing focus |

Note on WH_CALLWNDPROC: SDK documentation describes wParam as nonzero when the current task sent the message. The original SendMessage code does the opposite: it passes 0 for a send inside one task and nonzero between tasks.

### GDI objects and text

#### LOGPEN (10 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | lopnStyle | PS_ style |
| 2 | 4 | POINT | lopnWidth | only x is used |
| 6 | 4 | dword | lopnColor | 0x00BBGGRR |

#### LOGBRUSH (8 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | lbStyle | BS_ style |
| 2 | 4 | dword | lbColor | colour; for BS_DIBPATTERN the low word is DIB_RGB_COLORS or DIB_PAL_COLORS |
| 6 | 2 | sword | lbHatch | HS_ style, bitmap handle, or global handle of a packed DIB |

#### LOGFONT (50 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | lfHeight | > 0 cell height, < 0 character height, 0 default |
| 2 | 2 | sword | lfWidth |  |
| 4 | 2 | sword | lfEscapement | tenths of a degree, counterclockwise |
| 6 | 2 | sword | lfOrientation |  |
| 8 | 2 | sword | lfWeight | FW_ |
| 10 | 1 | byte | lfItalic |  |
| 11 | 1 | byte | lfUnderline |  |
| 12 | 1 | byte | lfStrikeOut |  |
| 13 | 1 | byte | lfCharSet | _CHARSET |
| 14 | 1 | byte | lfOutPrecision |  |
| 15 | 1 | byte | lfClipPrecision |  |
| 16 | 1 | byte | lfQuality |  |
| 17 | 1 | byte | lfPitchAndFamily | pitch in bits 0-1, FF_ family in bits 4-7 |
| 18 | 32 | char[32] | lfFaceName | NUL-terminated; applications often pass a shorter block |

#### TEXTMETRIC (31 bytes)

31 bytes: the words after tmCharSet are at odd offsets.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | tmHeight |  |
| 2 | 2 | sword | tmAscent | tmHeight = tmAscent + tmDescent |
| 4 | 2 | sword | tmDescent |  |
| 6 | 2 | sword | tmInternalLeading |  |
| 8 | 2 | sword | tmExternalLeading |  |
| 10 | 2 | sword | tmAveCharWidth |  |
| 12 | 2 | sword | tmMaxCharWidth |  |
| 14 | 2 | sword | tmWeight |  |
| 16 | 1 | byte | tmItalic |  |
| 17 | 1 | byte | tmUnderlined |  |
| 18 | 1 | byte | tmStruckOut |  |
| 19 | 1 | byte | tmFirstChar |  |
| 20 | 1 | byte | tmLastChar |  |
| 21 | 1 | byte | tmDefaultChar |  |
| 22 | 1 | byte | tmBreakChar |  |
| 23 | 1 | byte | tmPitchAndFamily | TMPF_ bits plus FF_ family; TMPF_FIXED_PITCH set means variable pitch |
| 24 | 1 | byte | tmCharSet |  |
| 25 | 2 | sword | tmOverhang | extra width of synthesized bold or italic |
| 27 | 2 | sword | tmDigitizedAspectX |  |
| 29 | 2 | sword | tmDigitizedAspectY |  |

#### NEWTEXTMETRIC (41 bytes)

TEXTMETRIC plus four members. Passed to EnumFontFamilies callbacks for TrueType fonts; other fonts get a plain TEXTMETRIC there.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | tmHeight |  |
| 2 | 2 | sword | tmAscent |  |
| 4 | 2 | sword | tmDescent |  |
| 6 | 2 | sword | tmInternalLeading |  |
| 8 | 2 | sword | tmExternalLeading |  |
| 10 | 2 | sword | tmAveCharWidth |  |
| 12 | 2 | sword | tmMaxCharWidth |  |
| 14 | 2 | sword | tmWeight |  |
| 16 | 1 | byte | tmItalic |  |
| 17 | 1 | byte | tmUnderlined |  |
| 18 | 1 | byte | tmStruckOut |  |
| 19 | 1 | byte | tmFirstChar |  |
| 20 | 1 | byte | tmLastChar |  |
| 21 | 1 | byte | tmDefaultChar |  |
| 22 | 1 | byte | tmBreakChar |  |
| 23 | 1 | byte | tmPitchAndFamily |  |
| 24 | 1 | byte | tmCharSet |  |
| 25 | 2 | sword | tmOverhang |  |
| 27 | 2 | sword | tmDigitizedAspectX |  |
| 29 | 2 | sword | tmDigitizedAspectY |  |
| 31 | 4 | dword | ntmFlags | NTM_ flags |
| 35 | 2 | word | ntmSizeEM | em square in design units |
| 37 | 2 | word | ntmCellHeight | design units |
| 39 | 2 | word | ntmAvgWidth | design units |

#### OUTLINETEXTMETRIC (114 bytes)

The four name members are near values: 16-bit offsets from the start of the structure. The strings follow the structure, so callers ask for the size first.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | otmSize | total size including the strings |
| 2 | 31 | TEXTMETRIC | otmTextMetrics |  |
| 33 | 1 | byte | otmFiller | aligns the next member |
| 34 | 10 | PANOSE | otmPanoseNumber |  |
| 44 | 2 | word | otmfsSelection |  |
| 46 | 2 | word | otmfsType |  |
| 48 | 2 | sword | otmsCharSlopeRise |  |
| 50 | 2 | sword | otmsCharSlopeRun |  |
| 52 | 2 | sword | otmItalicAngle |  |
| 54 | 2 | word | otmEMSquare | design units |
| 56 | 2 | sword | otmAscent |  |
| 58 | 2 | sword | otmDescent |  |
| 60 | 2 | word | otmLineGap |  |
| 62 | 2 | word | otmsCapEmHeight |  |
| 64 | 2 | word | otmsXHeight |  |
| 66 | 8 | RECT | otmrcFontBox |  |
| 74 | 2 | sword | otmMacAscent |  |
| 76 | 2 | sword | otmMacDescent |  |
| 78 | 2 | word | otmMacLineGap |  |
| 80 | 2 | word | otmusMinimumPPEM |  |
| 82 | 4 | POINT | otmptSubscriptSize |  |
| 86 | 4 | POINT | otmptSubscriptOffset |  |
| 90 | 4 | POINT | otmptSuperscriptSize |  |
| 94 | 4 | POINT | otmptSuperscriptOffset |  |
| 98 | 2 | word | otmsStrikeoutSize |  |
| 100 | 2 | sword | otmsStrikeoutPosition |  |
| 102 | 2 | sword | otmsUnderscorePosition |  |
| 104 | 2 | sword | otmsUnderscoreSize |  |
| 106 | 2 | nearptr | otmpFamilyName | offset from the start of the structure |
| 108 | 2 | nearptr | otmpFaceName | same |
| 110 | 2 | nearptr | otmpStyleName | same |
| 112 | 2 | nearptr | otmpFullName | same |

#### ENUMLOGFONT (146 bytes)

First argument of EnumFontFamilies callbacks.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 50 | LOGFONT | elfLogFont |  |
| 50 | 64 | char[64] | elfFullName |  |
| 114 | 32 | char[32] | elfStyle |  |

- **PANOSE**, 10 bytes: 0 bFamilyType (byte), 1 bSerifStyle (byte), 2 bWeight (byte), 3 bProportion (byte), 4 bContrast (byte), 5 bStrokeVariation (byte), 6 bArmStyle (byte), 7 bLetterform (byte), 8 bMidline (byte), 9 bXHeight (byte).
- **POINT**, 4 bytes: 0 x (sword), 2 y (sword).
- **SIZE**, 4 bytes: 0 cx (sword), 2 cy (sword).
- **RECT**, 8 bytes: 0 left (sword), 2 top (sword), 4 right (sword), 6 bottom (sword). Right and bottom are exclusive.
- **ABC**, 6 bytes: 0 abcA (sword), 2 abcB (word), 4 abcC (sword).
- **KERNINGPAIR**, 6 bytes: 0 wFirst (word), 2 wSecond (word), 4 iKernAmount (sword).
- **RASTERIZER_STATUS**, 6 bytes: 0 nSize (sword), 2 wFlags (sword), 4 nLanguageID (sword). wFlags holds TT_AVAILABLE and TT_ENABLED.
- **FIXED**, 4 bytes: 0 fract (word), 2 value (sword). The fraction comes first.
- **MAT2**, 16 bytes: 0 eM11 (FIXED), 4 eM12 (FIXED), 8 eM21 (FIXED), 12 eM22 (FIXED).
- **GLYPHMETRICS**, 12 bytes: 0 gmBlackBoxX (word), 2 gmBlackBoxY (word), 4 gmptGlyphOrigin (POINT), 8 gmCellIncX (sword), 10 gmCellIncY (sword).
- **POINTFX**, 8 bytes: 0 x (FIXED), 4 y (FIXED).
- **TTPOLYCURVE**, 12 bytes: 0 wType (word), 2 cpfx (word), 4 apfx (POINTFX[1]). Followed by cpfx points.
- **TTPOLYGONHEADER**, 16 bytes: 0 cb (dword), 4 dwType (dword), 8 pfxStart (POINTFX).
- **PALETTEENTRY**, 4 bytes: 0 peRed (byte), 1 peGreen (byte), 2 peBlue (byte), 3 peFlags (byte). peFlags holds PC_ flags.
- **LOGPALETTE**, 8 bytes: 0 palVersion (word), 2 palNumEntries (word), 4 palPalEntry (PALETTEENTRY[1]). palVersion is 0x0300; palNumEntries entries follow.

### Bitmaps

#### BITMAP (14 bytes)

Device-dependent bitmap. Rows run top to bottom and are padded to 16 bits.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | bmType | 0 |
| 2 | 2 | sword | bmWidth |  |
| 4 | 2 | sword | bmHeight |  |
| 6 | 2 | sword | bmWidthBytes | even |
| 8 | 1 | byte | bmPlanes |  |
| 9 | 1 | byte | bmBitsPixel |  |
| 10 | 4 | segptr | bmBits | 0 from GetObject |

#### BITMAPINFOHEADER (40 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | biSize | 40; readers must accept other sizes and tell the core header apart by the value 12 |
| 4 | 4 | long | biWidth |  |
| 8 | 4 | long | biHeight | positive: rows run bottom to top |
| 12 | 2 | word | biPlanes |  |
| 14 | 2 | word | biBitCount | 1, 4, 8 or 24 |
| 16 | 4 | dword | biCompression | BI_RGB, BI_RLE8, BI_RLE4 |
| 20 | 4 | dword | biSizeImage | may be 0 for BI_RGB |
| 24 | 4 | long | biXPelsPerMeter |  |
| 28 | 4 | long | biYPelsPerMeter |  |
| 32 | 4 | dword | biClrUsed | 0 means 2^biBitCount entries, none for 24 bits |
| 36 | 4 | dword | biClrImportant |  |

#### BITMAPCOREHEADER (12 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | bcSize | 12 |
| 4 | 2 | sword | bcWidth | treat as unsigned |
| 6 | 2 | sword | bcHeight |  |
| 8 | 2 | word | bcPlanes |  |
| 10 | 2 | word | bcBitCount |  |

#### BITMAPFILEHEADER (14 bytes)

Only in .BMP files, never in resources.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | bfType | 0x4D42, "BM" |
| 2 | 4 | dword | bfSize |  |
| 6 | 2 | word | bfReserved1 |  |
| 8 | 2 | word | bfReserved2 |  |
| 10 | 4 | dword | bfOffBits | from the start of the file |

Colour tables: BITMAPINFO uses RGBQUAD (4 bytes: blue, green, red, 0), BITMAPCOREINFO uses RGBTRIPLE (3 bytes: blue, green, red). With DIB_PAL_COLORS the table is an array of words, each an index into the logical palette. DIB rows are padded to 32 bits: `((width * bits + 31) / 32) * 4`.

### Metafiles

#### METAFILEPICT (8 bytes)

Clipboard format CF_METAFILEPICT is a global handle to this.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | mm | mapping mode |
| 2 | 2 | sword | xExt | 0.01 mm for MM_ISOTROPIC and MM_ANISOTROPIC; negative values give only an aspect ratio |
| 4 | 2 | sword | yExt |  |
| 6 | 2 | handle | hMF | metafile handle |

#### METAHEADER (18 bytes)

Start of a metafile. All sizes are in 16-bit words.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | mtType | 1 memory, 2 disk |
| 2 | 2 | word | mtHeaderSize | 9 |
| 4 | 2 | word | mtVersion | 0x0300 (0x0100 without DIB records) |
| 6 | 4 | dword | mtSize | whole file |
| 10 | 2 | word | mtNoObjects | size of the handle table |
| 12 | 4 | dword | mtMaxRecord | largest record |
| 16 | 2 | word | mtNoParameters | 0 |

#### METARECORD (8 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | rdSize | record size in words, including these 3 words |
| 4 | 2 | word | rdFunction | META_ value |
| 6 | 2 | word[1] | rdParm | parameters, last argument of the GDI call first |

- The list ends with a record of size 3 and function 0.
- **HANDLETABLE** is an array of handles indexed by creation order; META_SELECTOBJECT and META_DELETEOBJECT refer to that index. A new object takes the lowest free slot.
- Aldus placeable files put a 22-byte header in front of METAHEADER: dword key 0x9AC6CDD7, word handle 0, RECT bounds, word units per inch, dword 0, word checksum (XOR of the ten words before it). This header is not part of the Windows API; the layout is from general knowledge, not from the reference headers.

### Printing

#### DEVMODE (68 bytes)

dmDriverExtra private bytes follow. Applications store and pass whole blocks, so keep dmSize and dmDriverExtra honest.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 32 | char[32] | dmDeviceName | printer name as in WIN.INI |
| 32 | 2 | word | dmSpecVersion | 0x030A |
| 34 | 2 | word | dmDriverVersion |  |
| 36 | 2 | word | dmSize | 68 |
| 38 | 2 | word | dmDriverExtra |  |
| 40 | 4 | dword | dmFields | DM_ bits of the valid members |
| 44 | 2 | sword | dmOrientation | DMORIENT_ |
| 46 | 2 | sword | dmPaperSize | DMPAPER_ |
| 48 | 2 | sword | dmPaperLength | 0.1 mm |
| 50 | 2 | sword | dmPaperWidth | 0.1 mm |
| 52 | 2 | sword | dmScale | percent |
| 54 | 2 | sword | dmCopies |  |
| 56 | 2 | sword | dmDefaultSource | DMBIN_ |
| 58 | 2 | sword | dmPrintQuality | DMRES_ value or dpi |
| 60 | 2 | sword | dmColor | DMCOLOR_ |
| 62 | 2 | sword | dmDuplex | DMDUP_ |
| 64 | 2 | sword | dmYResolution | dpi |
| 66 | 2 | sword | dmTTOption | DMTT_ |

#### DOCINFO (10 bytes)

Argument of StartDoc.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | cbSize | 10 |
| 2 | 4 | segptr | lpszDocName |  |
| 6 | 4 | segptr | lpszOutput | 0 for the port of the DC |

- **BANDINFOSTRUCT**, 12 bytes: 0 fGraphics (bool), 2 fText (bool), 4 rcGraphics (RECT). BANDINFO escape.

### Kernel and communications

#### OFSTRUCT (136 bytes)

Filled by OpenFile. The path is stored in the OEM character set.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 1 | byte | cBytes | 136 |
| 1 | 1 | byte | fFixedDisk | nonzero for a fixed disk |
| 2 | 2 | word | nErrCode | DOS error when OpenFile returns HFILE_ERROR |
| 4 | 4 | byte[4] | reserved | DOS date and time, used by OF_VERIFY |
| 8 | 128 | char[128] | szPathName | full path |

#### SEGINFO (16 bytes)

GetCodeInfo.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | offSegment |  |
| 2 | 2 | word | cbSegment |  |
| 4 | 2 | word | flags |  |
| 6 | 2 | word | cbAlloc |  |
| 8 | 2 | handle | h |  |
| 10 | 2 | word | alignShift |  |
| 12 | 4 | word[2] | reserved |  |

#### DCB (25 bytes)

25 bytes with odd offsets. Bit positions are listed as byte:bit range.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 1 | byte | Id | device id from OpenComm |
| 1 | 2 | word | BaudRate | rate, or a CBR_ value (0xFFxx) for high rates |
| 3 | 1 | byte | ByteSize |  |
| 4 | 1 | byte | Parity | 0-4: none, odd, even, mark, space |
| 5 | 1 | byte | StopBits | 0-2: 1, 1.5, 2 |
| 6 | 2 | word | RlsTimeout | milliseconds, 0 ignores |
| 8 | 2 | word | CtsTimeout |  |
| 10 | 2 | word | DsrTimeout |  |
| 12:0-0 | bits | word | fBinary |  |
| 12:1-1 | bits | word | fRtsDisable |  |
| 12:2-2 | bits | word | fParity |  |
| 12:3-3 | bits | word | fOutxCtsFlow |  |
| 12:4-4 | bits | word | fOutxDsrFlow |  |
| 12:5-6 | bits | word | fDummy |  |
| 12:7-7 | bits | word | fDtrDisable |  |
| 13:0-0 | bits | word | fOutX |  |
| 13:1-1 | bits | word | fInX |  |
| 13:2-2 | bits | word | fPeChar |  |
| 13:3-3 | bits | word | fNull |  |
| 13:4-4 | bits | word | fChEvt |  |
| 13:5-5 | bits | word | fDtrflow |  |
| 13:6-6 | bits | word | fRtsflow |  |
| 13:7-7 | bits | word | fDummy2 |  |
| 14 | 1 | char | XonChar |  |
| 15 | 1 | char | XoffChar |  |
| 16 | 2 | word | XonLim |  |
| 18 | 2 | word | XoffLim |  |
| 20 | 1 | char | PeChar |  |
| 21 | 1 | char | EofChar |  |
| 22 | 1 | char | EvtChar |  |
| 23 | 2 | word | TxDelay | unused |

#### COMSTAT (5 bytes)

GetCommError.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 1 | byte | status | CSTF_ bits |
| 1 | 2 | word | cbInQue | bytes waiting to be read |
| 3 | 2 | word | cbOutQue | bytes waiting to be sent |

#### WINDEBUGINFO (26 bytes)

GetWinDebugInfo, SetWinDebugInfo.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | flags |  |
| 2 | 4 | dword | dwOptions |  |
| 6 | 4 | dword | dwFilter |  |
| 10 | 8 | char[8] | achAllocModule |  |
| 18 | 4 | dword | dwAllocBreak |  |
| 22 | 4 | dword | dwAllocCount |  |

- **DRVCONFIGINFO**, 12 bytes: 0 dwDCISize (dword), 4 lpszDCISectionName (segptr), 8 lpszDCIAliasName (segptr). lParam2 of DRV_CONFIGURE and DRV_INSTALL.
- **DRIVERINFOSTRUCT**, 134 bytes: 0 length (word), 2 hDriver (handle), 4 hModule (handle), 6 szAliasName (char[128]). GetDriverInfo.
- **MULTIKEYHELP**, 4 bytes: 0 mkSize (word), 2 mkKeylist (byte), 3 szKeyphrase (byte[1]). WinHelp HELP_MULTIKEY; the keyword follows.
- **HELPWININFO**, 14 bytes: 0 wStructSize (sword), 2 x (sword), 4 y (sword), 6 dx (sword), 8 dy (sword), 10 wMax (sword), 12 rgchMember (char[2]). WinHelp HELP_SETWINPOS.

### Common dialogs

#### OPENFILENAME (72 bytes)

lStructSize must be 72, otherwise the call fails with CDERR_STRUCTSIZE.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | lStructSize |  |
| 4 | 2 | handle | hwndOwner |  |
| 6 | 2 | handle | hInstance |  |
| 8 | 4 | segptr | lpstrFilter | pairs of strings, ended by an empty string |
| 12 | 4 | segptr | lpstrCustomFilter | in and out: pair of strings |
| 16 | 4 | dword | nMaxCustFilter |  |
| 20 | 4 | dword | nFilterIndex | 1-based; 0 selects the custom filter |
| 24 | 4 | segptr | lpstrFile | in and out; with OFN_ALLOWMULTISELECT: directory and names separated by spaces |
| 28 | 4 | dword | nMaxFile |  |
| 32 | 4 | segptr | lpstrFileTitle | out: name without directory |
| 36 | 4 | dword | nMaxFileTitle |  |
| 40 | 4 | segptr | lpstrInitialDir |  |
| 44 | 4 | segptr | lpstrTitle |  |
| 48 | 4 | dword | Flags | OFN_, updated on return |
| 52 | 2 | word | nFileOffset | offset of the name in lpstrFile |
| 54 | 2 | word | nFileExtension | offset behind the dot, 0 without extension |
| 56 | 4 | segptr | lpstrDefExt | without the dot |
| 60 | 4 | dword | lCustData | passed to the hook in WM_INITDIALOG |
| 64 | 4 | procptr | lpfnHook |  |
| 68 | 4 | segptr | lpTemplateName | string or integer id |

#### CHOOSECOLOR (32 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | lStructSize |  |
| 4 | 2 | handle | hwndOwner |  |
| 6 | 2 | handle | hInstance | instance, or template handle with CC_ENABLETEMPLATEHANDLE |
| 8 | 4 | dword | rgbResult | in with CC_RGBINIT, and out |
| 12 | 4 | segptr | lpCustColors | 16 dwords, updated |
| 16 | 4 | dword | Flags | CC_ |
| 20 | 4 | dword | lCustData |  |
| 24 | 4 | procptr | lpfnHook |  |
| 28 | 4 | segptr | lpTemplateName |  |

#### CHOOSEFONT (46 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | lStructSize |  |
| 4 | 2 | handle | hwndOwner |  |
| 6 | 2 | handle | hDC | printer DC for CF_PRINTERFONTS |
| 8 | 4 | segptr | lpLogFont | in with CF_INITTOLOGFONTSTRUCT, and out |
| 12 | 2 | sword | iPointSize | out: tenths of a point |
| 14 | 4 | dword | Flags | CF_ |
| 18 | 4 | dword | rgbColors |  |
| 22 | 4 | dword | lCustData |  |
| 26 | 4 | procptr | lpfnHook |  |
| 30 | 4 | segptr | lpTemplateName |  |
| 34 | 2 | handle | hInstance |  |
| 36 | 4 | segptr | lpszStyle | at least 32 bytes; used with CF_USESTYLE |
| 40 | 2 | word | nFontType | out: _FONTTYPE bits |
| 42 | 2 | sword | nSizeMin | with CF_LIMITSIZE |
| 44 | 2 | sword | nSizeMax |  |

#### FINDREPLACE (36 bytes)

Must stay valid while the modeless dialog exists: the owner receives a far pointer to it in the registered message "commdlg_FindReplace".

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | lStructSize |  |
| 4 | 2 | handle | hwndOwner |  |
| 6 | 2 | handle | hInstance |  |
| 8 | 4 | dword | Flags | FR_, updated before each notification |
| 12 | 4 | segptr | lpstrFindWhat |  |
| 16 | 4 | segptr | lpstrReplaceWith |  |
| 20 | 2 | word | wFindWhatLen | buffer size, at least 80 |
| 22 | 2 | word | wReplaceWithLen | buffer size, at least 80 |
| 24 | 4 | dword | lCustData |  |
| 28 | 4 | procptr | lpfnHook |  |
| 32 | 4 | segptr | lpTemplateName |  |

#### PRINTDLG (52 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | lStructSize |  |
| 4 | 2 | handle | hwndOwner |  |
| 6 | 2 | handle | hDevMode | movable global block with DEVMODE, in and out |
| 8 | 2 | handle | hDevNames | movable global block with DEVNAMES, in and out |
| 10 | 2 | handle | hDC | out with PD_RETURNDC or PD_RETURNIC |
| 12 | 4 | dword | Flags | PD_ |
| 16 | 2 | word | nFromPage | 0xFFFF leaves the field empty |
| 18 | 2 | word | nToPage |  |
| 20 | 2 | word | nMinPage |  |
| 22 | 2 | word | nMaxPage |  |
| 24 | 2 | word | nCopies | 1 on return when the driver handles copies |
| 26 | 2 | handle | hInstance |  |
| 28 | 4 | dword | lCustData |  |
| 32 | 4 | procptr | lpfnPrintHook |  |
| 36 | 4 | procptr | lpfnSetupHook |  |
| 40 | 4 | segptr | lpPrintTemplateName |  |
| 44 | 4 | segptr | lpSetupTemplateName |  |
| 48 | 2 | handle | hPrintTemplate |  |
| 50 | 2 | handle | hSetupTemplate |  |

#### DEVNAMES (8 bytes)

Offsets are in bytes from the start of the block; the strings follow.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | wDriverOffset | driver name without extension |
| 2 | 2 | word | wDeviceOffset |  |
| 4 | 2 | word | wOutputOffset |  |
| 6 | 2 | word | wDefault | DN_DEFAULTPRN when it is the default printer |

Registered messages of the common dialogs: `commdlg_LBSelChangedNotify`, `commdlg_ShareViolation`, `commdlg_FileNameOK`, `commdlg_ColorOK`, `commdlg_SetRGBColor`, `commdlg_FindReplace`, `commdlg_help`.

### Shell and Control Panel

#### Drop handle (WM_DROPFILES) (8 bytes)

wParam of WM_DROPFILES is a global handle to this block. Applications should only use DragQueryFile and DragQueryPoint. File names follow at pFiles, each NUL-terminated, ended by an empty name.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | pFiles | offset of the first name |
| 2 | 4 | POINT | pt | client coordinates |
| 6 | 2 | bool | fNC | nonzero when dropped on the non-client area |

#### CPLINFO (10 bytes)

lParam2 of CPL_INQUIRE.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | sword | idIcon | resource ids in the applet |
| 2 | 2 | sword | idName |  |
| 4 | 2 | sword | idInfo |  |
| 6 | 4 | long | lData | application data |

#### NEWCPLINFO (242 bytes)

lParam2 of CPL_NEWINQUIRE.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize | 242 |
| 4 | 4 | dword | dwFlags |  |
| 8 | 4 | dword | dwHelpContext |  |
| 12 | 4 | long | lData |  |
| 16 | 2 | handle | hIcon |  |
| 18 | 32 | char[32] | szName |  |
| 50 | 64 | char[64] | szInfo |  |
| 114 | 128 | char[128] | szHelpFile |  |

### DDE and DDEML

DDE data blocks are global handles allocated with GMEM_DDESHARE. The first word holds flags, bit 15 last:

| Block | Used by | Flag word | Rest |
|---|---|---|---|
| DDEADVISE, 4 bytes | WM_DDE_ADVISE | 15 fAckReq, 14 fDeferUpd | 2: cfFormat |
| DDEDATA, 4 + data | WM_DDE_DATA | 15 fAckReq, 13 fRelease, 12 fResponse | 2: cfFormat, 4: data |
| DDEPOKE, 4 + data | WM_DDE_POKE | 13 fRelease | 2: cfFormat, 4: data |
| DDEACK, 2 (a word, no block) | WM_DDE_ACK | 15 fAck, 14 fBusy, 0-7 application code | |

wParam of every WM_DDE_ message is the sender's window. lParam packing:

| Message | LOWORD | HIWORD | Delivery |
|---|---|---|---|
| WM_DDE_INITIATE | application atom or 0 | topic atom or 0 | sent, usually broadcast |
| WM_DDE_ACK answering INITIATE | application atom | topic atom | sent |
| WM_DDE_ACK answering EXECUTE | status word | command handle | posted |
| WM_DDE_ACK, all others | status word | item atom | posted |
| WM_DDE_ADVISE | handle of DDEADVISE | item atom | posted |
| WM_DDE_UNADVISE | format or 0 for all | item atom or 0 for all | posted |
| WM_DDE_REQUEST | format | item atom | posted |
| WM_DDE_DATA | handle of DDEDATA or 0 (warm link) | item atom | posted |
| WM_DDE_POKE | handle of DDEPOKE | item atom | posted |
| WM_DDE_EXECUTE | 0 | handle of the command string | posted |
| WM_DDE_TERMINATE | 0 | 0 | posted |

- Atoms are global atoms. The receiver of a posted message deletes or reuses the item atom; the sender of WM_DDE_INITIATE deletes its own two atoms after the send returns.
- Everything fits in 32 bits, so there is no PackDDElParam as in Win32.
- System topic names: `System` with the items `Topics`, `SysItems`, `ReturnMessage`, `Status`, `Formats`, `Help`, and `TopicItemList`.
- DDEML handles (HCONV, HSZ, HDDEDATA, HCONVLIST) and instance ids are 32 bits, unlike all USER handles.

- **HSZPAIR**, 8 bytes: 0 hszSvc (dword), 4 hszTopic (dword).

#### CONVCONTEXT (16 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | cb | 16 |
| 2 | 2 | word | wFlags |  |
| 4 | 2 | word | wCountryID |  |
| 6 | 2 | sword | iCodePage | CP_WINANSI |
| 8 | 4 | dword | dwLangID |  |
| 12 | 4 | dword | dwSecurity |  |

#### CONVINFO (58 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | cb | 58 |
| 4 | 4 | dword | hUser |  |
| 8 | 4 | dword | hConvPartner |  |
| 12 | 4 | dword | hszSvcPartner |  |
| 16 | 4 | dword | hszServiceReq |  |
| 20 | 4 | dword | hszTopic |  |
| 24 | 4 | dword | hszItem |  |
| 28 | 2 | word | wFmt |  |
| 30 | 2 | word | wType | XTYP_ of the current transaction |
| 32 | 2 | word | wStatus | ST_ bits |
| 34 | 2 | word | wConvst | XST_ state |
| 36 | 2 | word | wLastError | DMLERR_ |
| 38 | 4 | dword | hConvList |  |
| 42 | 16 | CONVCONTEXT | ConvCtxt |  |

- **MONMSGSTRUCT**, 18 bytes: 0 cb (word), 2 hwndTo (handle), 4 dwTime (dword), 8 hTask (handle), 10 wMsg (word), 12 wParam (word), 14 lParam (dword).
- **MONCBSTRUCT**, 42 bytes: 0 cb (word), 2 wReserved (word), 4 dwTime (dword), 8 hTask (handle), 10 dwRet (dword), 14 wType (word), 16 wFmt (word), 18 hConv (dword), 22 hsz1 (dword), 26 hsz2 (dword), 30 hData (dword), 34 dwData1 (dword), 38 dwData2 (dword).
- **MONHSZSTRUCT**, 17 bytes: 0 cb (word), 2 fsAction (bool), 4 dwTime (dword), 8 hsz (dword), 12 hTask (handle), 14 wReserved (word), 16 str (char[1]).
- **MONERRSTRUCT**, 10 bytes: 0 cb (word), 2 wLastError (word), 4 dwTime (dword), 8 hTask (handle).
- **MONLINKSTRUCT**, 36 bytes: 0 cb (word), 2 dwTime (dword), 6 hTask (handle), 8 fEstablished (bool), 10 fNoData (bool), 12 hszSvc (dword), 16 hszTopic (dword), 20 hszItem (dword), 24 wFmt (word), 26 fServer (bool), 28 hConvServer (dword), 32 hConvClient (dword).
- **MONCONVSTRUCT**, 26 bytes: 0 cb (word), 2 fConnect (bool), 4 dwTime (dword), 8 hTask (handle), 10 hszSvc (dword), 14 hszTopic (dword), 18 hConvClient (dword), 22 hConvServer (dword).

### Multimedia

#### WAVEHDR (32 bytes)

Must stay locked until MM_WOM_DONE or MM_WIM_DATA.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | segptr | lpData | huge pointer: buffers may exceed 64 KB |
| 4 | 4 | dword | dwBufferLength |  |
| 8 | 4 | dword | dwBytesRecorded | input only |
| 12 | 4 | dword | dwUser | application data |
| 16 | 4 | dword | dwFlags | WHDR_ bits; the driver sets WHDR_DONE |
| 20 | 4 | dword | dwLoops | with WHDR_BEGINLOOP |
| 24 | 4 | segptr | lpNext | driver use |
| 28 | 4 | dword | reserved | driver use |

#### WAVEFORMAT (14 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | wFormatTag | WAVE_FORMAT_PCM |
| 2 | 2 | word | nChannels | 1 or 2 |
| 4 | 4 | dword | nSamplesPerSec |  |
| 8 | 4 | dword | nAvgBytesPerSec |  |
| 12 | 2 | word | nBlockAlign | channels * bytes per sample |

#### PCMWAVEFORMAT (16 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 14 | waveformat_tag | wf | WAVEFORMAT |
| 14 | 2 | word | wBitsPerSample | 8 (unsigned) or 16 (signed) |

#### WAVEOUTCAPS (48 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | wMid |  |
| 2 | 2 | word | wPid |  |
| 4 | 2 | word | vDriverVersion | major in the high byte |
| 6 | 32 | char[32] | szPname |  |
| 38 | 4 | dword | dwFormats | WAVE_FORMAT_ bits |
| 42 | 2 | word | wChannels |  |
| 44 | 4 | dword | dwSupport | WAVECAPS_ bits |

- **WAVEINCAPS**, 44 bytes: 0 wMid (word), 2 wPid (word), 4 vDriverVersion (word), 6 szPname (char[32]), 38 dwFormats (dword), 42 wChannels (word).

#### MIDIOUTCAPS (50 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | wMid |  |
| 2 | 2 | word | wPid |  |
| 4 | 2 | word | vDriverVersion |  |
| 6 | 32 | char[32] | szPname |  |
| 38 | 2 | word | wTechnology | MOD_ value |
| 40 | 2 | word | wVoices |  |
| 42 | 2 | word | wNotes |  |
| 44 | 2 | word | wChannelMask |  |
| 46 | 4 | dword | dwSupport | MIDICAPS_ bits |

#### MIDIHDR (28 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | segptr | lpData |  |
| 4 | 4 | dword | dwBufferLength |  |
| 8 | 4 | dword | dwBytesRecorded |  |
| 12 | 4 | dword | dwUser |  |
| 16 | 4 | dword | dwFlags | MHDR_ bits |
| 20 | 4 | segptr | lpNext |  |
| 24 | 4 | dword | reserved |  |

- **MIDIINCAPS**, 38 bytes: 0 wMid (word), 2 wPid (word), 4 vDriverVersion (word), 6 szPname (char[32]).
- **AUXCAPS**, 44 bytes: 0 wMid (word), 2 wPid (word), 4 vDriverVersion (word), 6 szPname (char[32]), 38 wTechnology (word), 40 dwSupport (dword).
- **TIMECAPS**, 4 bytes: 0 wPeriodMin (word), 2 wPeriodMax (word). Milliseconds.
- **JOYCAPS**, 54 bytes: 0 wMid (word), 2 wPid (word), 4 szPname (char[32]), 36 wXmin (word), 38 wXmax (word), 40 wYmin (word), 42 wYmax (word), 44 wZmin (word), 46 wZmax (word), 48 wNumButtons (word), 50 wPeriodMin (word), 52 wPeriodMax (word).
- **JOYINFO**, 8 bytes: 0 wXpos (word), 2 wYpos (word), 4 wZpos (word), 6 wButtons (word).

#### MMTIME (8 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 2 | word | wType | TIME_ value: on input the wanted format, on output the one supplied |
| 2 | 4 | dword | ms, sample, cb, midi.songptrpos | for TIME_MS, TIME_SAMPLES, TIME_BYTES, TIME_MIDI |
| 2 | 6 | byte[6] | smpte | hour, min, sec, frame, fps, dummy |

#### MMIOINFO (66 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwFlags |  |
| 4 | 4 | dword | fccIOProc | 0 with pIOProc 0 selects the DOS file handler |
| 8 | 4 | segptr | pIOProc |  |
| 12 | 2 | word | wErrorRet |  |
| 14 | 2 | handle | htask |  |
| 16 | 4 | long | cchBuffer |  |
| 20 | 4 | segptr | pchBuffer | huge pointer |
| 24 | 4 | segptr | pchNext |  |
| 28 | 4 | segptr | pchEndRead |  |
| 32 | 4 | segptr | pchEndWrite |  |
| 36 | 4 | long | lBufOffset |  |
| 40 | 4 | long | lDiskOffset |  |
| 44 | 12 | dword[3] | adwInfo | handler data; [0] is the DOS handle for the DOS handler |
| 56 | 4 | dword | dwReserved1 |  |
| 60 | 4 | dword | dwReserved2 |  |
| 64 | 2 | handle | hmmio |  |

#### MMCKINFO (20 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | ckid | FOURCC, first character in the low byte |
| 4 | 4 | dword | cksize | without the 8-byte header and the pad byte |
| 8 | 4 | dword | fccType | form or list type |
| 12 | 4 | dword | dwDataOffset | file offset of the chunk data |
| 16 | 4 | dword | dwFlags | MMIO_DIRTY |

#### MCI parameter blocks

lParam2 of mciSendCommand. Every block starts with dword dwCallback, whose low word is the window for MCI_NOTIFY.

- **MCI_GENERIC_PARMS**, 4 bytes: 0 dwCallback (dword).
- **MCI_OPEN_PARMS**, 20 bytes: 0 dwCallback (dword), 4 wDeviceID (word), 6 wReserved0 (word), 8 lpstrDeviceType (segptr), 12 lpstrElementName (segptr), 16 lpstrAlias (segptr). With MCI_OPEN_TYPE_ID the type field holds the MCI_DEVTYPE_ value in the low word and an ordinal in the high word.
- **MCI_PLAY_PARMS**, 12 bytes: 0 dwCallback (dword), 4 dwFrom (dword), 8 dwTo (dword).
- **MCI_SEEK_PARMS**, 8 bytes: 0 dwCallback (dword), 4 dwTo (dword).
- **MCI_STATUS_PARMS**, 16 bytes: 0 dwCallback (dword), 4 dwReturn (dword), 8 dwItem (dword), 12 dwTrack (dword).
- **MCI_INFO_PARMS**, 12 bytes: 0 dwCallback (dword), 4 lpstrReturn (segptr), 8 dwRetSize (dword). dwRetSize is the buffer size.
- **MCI_GETDEVCAPS_PARMS**, 12 bytes: 0 dwCallback (dword), 4 dwReturn (dword), 8 dwItem (dword).
- **MCI_SYSINFO_PARMS**, 20 bytes: 0 dwCallback (dword), 4 lpstrReturn (segptr), 8 dwRetSize (dword), 12 dwNumber (dword), 16 wDeviceType (word), 18 wReserved0 (word).
- **MCI_SET_PARMS**, 12 bytes: 0 dwCallback (dword), 4 dwTimeFormat (dword), 8 dwAudio (dword).
- **MCI_BREAK_PARMS**, 12 bytes: 0 dwCallback (dword), 4 nVirtKey (sword), 6 wReserved0 (word), 8 hwndBreak (handle), 10 wReserved1 (word).
- **MCI_SOUND_PARMS**, 8 bytes: 0 dwCallback (dword), 4 lpstrSoundName (segptr).
- **MCI_SAVE_PARMS**, 8 bytes: 0 dwCallback (dword), 4 lpfilename (segptr).
- **MCI_LOAD_PARMS**, 8 bytes: 0 dwCallback (dword), 4 lpfilename (segptr).
- **MCI_RECORD_PARMS**, 12 bytes: 0 dwCallback (dword), 4 dwFrom (dword), 8 dwTo (dword).
- **MCI_VD_PLAY_PARMS**, 16 bytes: 0 dwCallback (dword), 4 dwFrom (dword), 8 dwTo (dword), 12 dwSpeed (dword).
- **MCI_VD_STEP_PARMS**, 8 bytes: 0 dwCallback (dword), 4 dwFrames (dword).
- **MCI_VD_ESCAPE_PARMS**, 8 bytes: 0 dwCallback (dword), 4 lpstrCommand (segptr).
- **MCI_WAVE_OPEN_PARMS**, 24 bytes: 0 dwCallback (dword), 4 wDeviceID (word), 6 wReserved0 (word), 8 lpstrDeviceType (segptr), 12 lpstrElementName (segptr), 16 lpstrAlias (segptr), 20 dwBufferSeconds (dword).
- **MCI_WAVE_DELETE_PARMS**, 12 bytes: 0 dwCallback (dword), 4 dwFrom (dword), 8 dwTo (dword).
- **MCI_WAVE_SET_PARMS**, 44 bytes: 0 dwCallback (dword), 4 dwTimeFormat (dword), 8 dwAudio (dword), 12 wInput (word), 14 wReserved0 (word), 16 wOutput (word), 18 wReserved1 (word), 20 wFormatTag (word), 22 wReserved2 (word), 24 nChannels (word), 26 wReserved3 (word), 28 nSamplesPerSec (dword), 32 nAvgBytesPerSec (dword), 36 nBlockAlign (word), 38 wReserved4 (word), 40 wBitsPerSample (word), 42 wReserved5 (word).
- **MCI_SEQ_SET_PARMS**, 32 bytes: 0 dwCallback (dword), 4 dwTimeFormat (dword), 8 dwAudio (dword), 12 dwTempo (dword), 16 dwPort (dword), 20 dwSlave (dword), 24 dwMaster (dword), 28 dwOffset (dword).
- **MCI_ANIM_OPEN_PARMS**, 28 bytes: 0 dwCallback (dword), 4 wDeviceID (word), 6 wReserved0 (word), 8 lpstrDeviceType (segptr), 12 lpstrElementName (segptr), 16 lpstrAlias (segptr), 20 dwStyle (dword), 24 hWndParent (handle), 26 wReserved1 (word).
- **MCI_ANIM_PLAY_PARMS**, 16 bytes: 0 dwCallback (dword), 4 dwFrom (dword), 8 dwTo (dword), 12 dwSpeed (dword).
- **MCI_ANIM_STEP_PARMS**, 8 bytes: 0 dwCallback (dword), 4 dwFrames (dword).
- **MCI_ANIM_WINDOW_PARMS**, 16 bytes: 0 dwCallback (dword), 4 hWnd (handle), 6 wReserved1 (word), 8 nCmdShow (word), 10 wReserved2 (word), 12 lpstrText (segptr).
- **MCI_ANIM_RECT_PARMS**, 12 bytes: 0 dwCallback (dword), 4 rc (RECT).
- **MCI_ANIM_UPDATE_PARMS**, 14 bytes: 0 dwCallback (dword), 4 rc (RECT), 12 hDC (handle).
- **MCI_OVLY_OPEN_PARMS**, 28 bytes: 0 dwCallback (dword), 4 wDeviceID (word), 6 wReserved0 (word), 8 lpstrDeviceType (segptr), 12 lpstrElementName (segptr), 16 lpstrAlias (segptr), 20 dwStyle (dword), 24 hWndParent (handle), 26 wReserved1 (word).
- **MCI_OVLY_WINDOW_PARMS**, 16 bytes: 0 dwCallback (dword), 4 hWnd (handle), 6 wReserved1 (word), 8 nCmdShow (word), 10 wReserved2 (word), 12 lpstrText (segptr).
- **MCI_OVLY_RECT_PARMS**, 12 bytes: 0 dwCallback (dword), 4 rc (RECT).
- **MCI_OVLY_SAVE_PARMS**, 16 bytes: 0 dwCallback (dword), 4 lpfilename (segptr), 8 rc (RECT).
- **MCI_OVLY_LOAD_PARMS**, 16 bytes: 0 dwCallback (dword), 4 lpfilename (segptr), 8 rc (RECT).

### TOOLHELP

The caller sets dwSize to the structure size before the first call; a wrong value makes the function fail.

#### GLOBALENTRY (36 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 4 | dword | dwAddress | linear address |
| 8 | 4 | dword | dwBlockSize |  |
| 12 | 2 | handle | hBlock | handle, 0 when free |
| 14 | 2 | word | wcLock |  |
| 16 | 2 | word | wcPageLock | page lock count |
| 18 | 2 | word | wFlags | GF_PDB_OWNER |
| 20 | 2 | bool | wHeapPresent |  |
| 22 | 2 | handle | hOwner |  |
| 24 | 2 | word | wType | GT_ value |
| 26 | 2 | word | wData | GD_ value for resources, segment number for code |
| 28 | 4 | dword | dwNext | internal |
| 32 | 4 | dword | dwNextAlt | internal |

#### LOCALENTRY (22 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 2 | handle | hHandle |  |
| 6 | 2 | word | wAddress | offset in the heap segment |
| 8 | 2 | word | wSize |  |
| 10 | 2 | word | wFlags | LF_ value |
| 12 | 2 | word | wcLock |  |
| 14 | 2 | word | wType | LT_ value |
| 16 | 2 | word | hHeap |  |
| 18 | 2 | word | wHeapType | NORMAL_HEAP, USER_HEAP, GDI_HEAP |
| 20 | 2 | word | wNext | internal |

#### MODULEENTRY (276 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 10 | char[10] | szModule |  |
| 14 | 2 | handle | hModule |  |
| 16 | 2 | word | wcUsage | reference count |
| 18 | 256 | char[256] | szExePath |  |
| 274 | 2 | word | wNext | internal |

#### TASKENTRY (40 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 2 | handle | hTask |  |
| 6 | 2 | handle | hTaskParent |  |
| 8 | 2 | handle | hInst | instance (data segment) |
| 10 | 2 | handle | hModule |  |
| 12 | 2 | word | wSS |  |
| 14 | 2 | word | wSP |  |
| 16 | 2 | word | wStackTop | lowest offset the stack may reach |
| 18 | 2 | word | wStackMinimum | lowest offset reached so far |
| 20 | 2 | word | wStackBottom | initial stack pointer |
| 22 | 2 | word | wcEvents | pending events |
| 24 | 2 | handle | hQueue |  |
| 26 | 10 | char[10] | szModule |  |
| 36 | 2 | word | wPSPOffset | selector of the program segment prefix |
| 38 | 2 | handle | hNext | internal |

#### STACKTRACEENTRY (20 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 2 | handle | hTask |  |
| 6 | 2 | word | wSS |  |
| 8 | 2 | word | wBP |  |
| 10 | 2 | word | wCS |  |
| 12 | 2 | word | wIP |  |
| 14 | 2 | handle | hModule |  |
| 16 | 2 | word | wSegment | segment number in the module |
| 18 | 2 | word | wFlags | FRAME_FAR or FRAME_NEAR |

#### MEMMANINFO (42 bytes)

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSize |  |
| 4 | 4 | dword | dwLargestFreeBlock | bytes |
| 8 | 4 | dword | dwMaxPagesAvailable |  |
| 12 | 4 | dword | dwMaxPagesLockable |  |
| 16 | 4 | dword | dwTotalLinearSpace |  |
| 20 | 4 | dword | dwTotalUnlockedPages |  |
| 24 | 4 | dword | dwFreePages |  |
| 28 | 4 | dword | dwTotalPages |  |
| 32 | 4 | dword | dwFreeLinearSpace |  |
| 36 | 4 | dword | dwSwapFilePages |  |
| 40 | 2 | word | wPageSize | bytes |

- **GLOBALINFO**, 10 bytes: 0 dwSize (dword), 4 wcItems (word), 6 wcItemsFree (word), 8 wcItemsLRU (word).
- **LOCALINFO**, 6 bytes: 0 dwSize (dword), 4 wcItems (word).
- **CLASSENTRY**, 264 bytes: 0 dwSize (dword), 4 hInst (handle), 6 szClassName (char[256]), 262 wNext (word).
- **SYSHEAPINFO**, 12 bytes: 0 dwSize (dword), 4 wUserFreePercent (word), 6 wGDIFreePercent (word), 8 hUserSegment (handle), 10 hGDISegment (handle).
- **TIMERINFO**, 12 bytes: 0 dwSize (dword), 4 dwmsSinceStart (dword), 8 dwmsThisVM (dword).
- **NFYLOADSEG**, 16 bytes: 0 dwSize (dword), 4 wSelector (word), 6 wSegNum (word), 8 wType (word), 10 wcInstance (word), 12 lpstrModuleName (segptr).
- **NFYSTARTDLL**, 10 bytes: 0 dwSize (dword), 4 hModule (handle), 6 wCS (word), 8 wIP (word).
- **NFYRIP**, 14 bytes: 0 dwSize (dword), 4 wIP (word), 6 wCS (word), 8 wSS (word), 10 wBP (word), 12 wExitCode (word).
- **NFYLOGERROR**, 10 bytes: 0 dwSize (dword), 4 wErrCode (word), 6 lpInfo (segptr).
- **NFYLOGPARAMERROR**, 14 bytes: 0 dwSize (dword), 4 wErrCode (word), 6 lpfnErrorAddr (segptr), 10 lpBadParam (segptr).

### Version information

#### VS_FIXEDFILEINFO (52 bytes)

Value of the root block of a version resource; VerQueryValue with "\\" returns a pointer to it.

| Off | Size | Type | Field | Notes |
|--:|--:|---|---|---|
| 0 | 4 | dword | dwSignature | 0xFEEF04BD |
| 4 | 4 | dword | dwStrucVersion | 0x00010000; other values occur in old files |
| 8 | 4 | dword | dwFileVersionMS | high word major, low word minor |
| 12 | 4 | dword | dwFileVersionLS |  |
| 16 | 4 | dword | dwProductVersionMS |  |
| 20 | 4 | dword | dwProductVersionLS |  |
| 24 | 4 | dword | dwFileFlagsMask |  |
| 28 | 4 | dword | dwFileFlags | VS_FF_ |
| 32 | 4 | dword | dwFileOS | VOS_ |
| 36 | 4 | dword | dwFileType | VFT_ |
| 40 | 4 | dword | dwFileSubtype | VFT2_ |
| 44 | 4 | dword | dwFileDateMS |  |
| 48 | 4 | dword | dwFileDateLS |  |

### OLE 1.0 tables

All entries are far procedures. OLESTATUS and the other OLE enumerations are 16-bit values.

- **OLEOBJECTVTBL**, 156 bytes: 0 QueryProtocol, 4 Release, 8 Show, 12 DoVerb, 16 GetData, 20 SetData, 24 SetTargetDevice, 28 SetBounds, 32 EnumFormats, 36 SetColorScheme, 40 Delete, 44 SetHostNames, 48 SaveToStream, 52 Clone, 56 CopyFromLink, 60 Equal, 64 CopyToClipboard, 68 Draw, 72 Activate, 76 Execute, 80 Close, 84 Update, 88 Reconnect, 92 ObjectConvert, 96 GetLinkUpdateOptions, 100 SetLinkUpdateOptions, 104 Rename, 108 QueryName, 112 QueryType, 116 QueryBounds, 120 QuerySize, 124 QueryOpen, 128 QueryOutOfDate, 132 QueryReleaseStatus, 136 QueryReleaseError, 140 QueryReleaseMethod, 144 RequestData, 148 ObjectLong, 152 ChangeData. An object starts with a far pointer to this table.
- **OLECLIENTVTBL**, 4 bytes: 0 CallBack.
- **OLESTREAMVTBL**, 8 bytes: 0 Get, 4 Put.
- **OLESERVERVTBL**, 28 bytes: 0 Open, 4 Create, 8 CreateFromTemplate, 12 Edit, 16 Exit, 20 Release, 24 Execute.
- **OLESERVERDOCVTBL**, 32 bytes: 0 Save, 4 Close, 8 SetHostNames, 12 SetDocDimensions, 16 GetObject, 20 Release, 24 SetColorScheme, 28 Execute.
- **OLETARGETDEVICE**, 15 bytes: 0 otdDeviceNameOffset (word), 2 otdDriverNameOffset (word), 4 otdPortNameOffset (word), 6 otdExtDevmodeOffset (word), 8 otdExtDevmodeSize (word), 10 otdEnvironmentOffset (word), 12 otdEnvironmentSize (word), 14 otdData (byte[1]). Offsets are taken from the start of otdData (from general knowledge, the headers do not say).

## 4. Binary resource formats

All values little-endian, packed, no alignment unless stated. "sz" is a NUL-terminated string in the ANSI code page. NE resources are padded to the file alignment (1 << shift, at most 512), so the stored size is rounded up: always parse by content, never by size. Real files also carry non-zero garbage in the padding.

A resource type or name in the NE resource table is a word: bit 15 set means an integer (low 15 bits), otherwise it is an offset from the start of the resource table to a length-prefixed string (upper case).

| Type | Constant | Content |
|--:|---|---|
| 1 | RT_CURSOR | one cursor image, found through a group |
| 2 | RT_BITMAP | packed DIB |
| 3 | RT_ICON | one icon image, found through a group |
| 4 | RT_MENU | menu template |
| 5 | RT_DIALOG | dialog template |
| 6 | RT_STRING | block of 16 strings |
| 7 | RT_FONTDIR | font directory |
| 8 | RT_FONT | one font file (FNT) |
| 9 | RT_ACCELERATOR | accelerator table |
| 10 | RT_RCDATA | raw data |
| 12 | RT_GROUP_CURSOR | cursor directory (RT_CURSOR + 11) |
| 14 | RT_GROUP_ICON | icon directory (RT_ICON + 11) |
| 15 | name table | see below |
| 16 | version | see below |

### Menu

Header: word version (0), word header size (0, number of extra bytes to skip). Items follow:

| Part | Size | Present |
|---|--:|---|
| flags | word | always: MF_GRAYED, MF_DISABLED, MF_CHECKED, MF_POPUP, MF_MENUBARBREAK, MF_MENUBREAK, MF_HELP, and MF_END (0x80) on the last item of each level |
| id | word | only without MF_POPUP |
| text | sz | always; an ordinary item with empty text is a separator (compilers write flags 0, id 0) |

A popup item is followed directly by the items of its submenu, up to and including the one with MF_END. Applications made for Windows 2.x have no header and use one flag byte instead of the word. LoadMenuIndirect takes the same data.

### Dialog template (DLGTEMPLATE)

| Off | Size | Field |
|--:|--:|---|
| 0 | 4 | style (WS_ and DS_) |
| 4 | 1 | number of items |
| 5 | 2 | x (signed dialog units; 0x8000 = CW_USEDEFAULT, also for cx) |
| 7 | 2 | y |
| 9 | 2 | cx |
| 11 | 2 | cy |
| 13 | var | menu name: sz, empty for none, or 0xFF followed by a word id |
| | var | class name: sz, empty for the standard dialog class |
| | var | caption: sz |
| | 2 | point size, only with DS_SETFONT |
| | var | font face name: sz, only with DS_SETFONT |

Item (DLGITEMTEMPLATE), immediately after the header and after each other, **not** aligned as in Win32:

| Off | Size | Field |
|--:|--:|---|
| 0 | 2 | x |
| 2 | 2 | y |
| 4 | 2 | cx |
| 6 | 2 | cy |
| 8 | 2 | id |
| 10 | 4 | style, used unchanged (compilers add WS_CHILD) |
| 14 | var | class: one byte 0x80-0x85, or sz |
| | var | text: sz, or 0xFF followed by a word id (icon statics) |
| | 1 | number of bytes of creation data |
| | var | creation data |

CREATESTRUCT.lpCreateParams of a control points at the first byte behind the count, whether or not there are any. Controls are created with WS_EX_NOPARENTNOTIFY. Without DS_LOCALEDIT the edit controls get a separate data segment as hInstance, so EM_GETHANDLE is only useful with DS_LOCALEDIT.

Class bytes: 0x80 Button, 0x81 Edit, 0x82 Static, 0x83 ListBox, 0x84 ScrollBar, 0x85 ComboBox. Dialog units: x * base width / 4, y * base height / 8, with the base units of the dialog font.

Window extra bytes of a dialog: DWL_MSGRESULT 0 (dword), DWL_DLGPROC 4 (procptr), DWL_USER 8 (dword); 30 bytes in total, the rest is private.

### Accelerator table

Entries of 5 bytes. The last entry has bit 0x80 set in the flags.

| Off | Size | Field |
|--:|--:|---|
| 0 | 1 | flags: 0x01 virtual key (otherwise character), 0x02 no inversion, 0x04 Shift, 0x08 Control, 0x10 Alt, 0x80 last entry |
| 1 | 2 | virtual key or character |
| 3 | 2 | command id |

Shift and Control are compared only for virtual keys; Alt always. TranslateAccelerator sends WM_COMMAND, or WM_SYSCOMMAND for system menu items, with lParam = 0x00010000.

### String table

String `id` is entry `id & 15` of the resource named `(id >> 4) + 1`. A block always holds 16 entries: byte length, then that many characters without NUL. Length 0 means the string does not exist.

### Icon and cursor groups

Header of 6 bytes: word 0, word type (1 icon, 2 cursor), word count. Entries of 14 bytes:

| Off | Size | Icon entry | Cursor entry |
|--:|--:|---|---|
| 0 | 1 / 2 | width (byte) | width (word) |
| 1 | 1 | height (byte) | |
| 2 | 1 / 2 | number of colours (byte) | height (word), **twice** the real height |
| 3 | 1 | 0 | |
| 4 | 2 | planes | planes |
| 6 | 2 | bits per pixel | bits per pixel |
| 8 | 4 | bytes in the image resource | bytes in the image resource, with the hotspot |
| 12 | 2 | id of the RT_ICON resource | id of the RT_CURSOR resource |

An .ICO or .CUR file has the same header but 16-byte entries: width, height, colours, reserved (one byte each), planes (cursor: hotspot x), bits (cursor: hotspot y), dword size, dword file offset.

### Icon and cursor images

- RT_ICON: BITMAPINFOHEADER (or core header), colour table, XOR bitmap, AND bitmap. The header height is twice the icon height; both bitmaps have half of it. Rows are bottom-up and padded to 32 bits. The AND mask is always 1 bit per pixel.
- RT_CURSOR: word hotspot x, word hotspot y, then the same as an icon, normally monochrome.
- Icons and cursors in Windows 2.x format have no DIB header and are not covered here.

### Bitmap

BITMAPINFOHEADER or BITMAPCOREHEADER, colour table, bits. There is no BITMAPFILEHEADER. Core headers are common (64 of the 154 bitmaps checked).

### Name table (type 15)

Optional; written by old resource compilers. Entries: word entry length, word type, word id with bit 15 set, sz type name, sz resource name. A length of 0 ends the table. It maps names to ids when the resource table itself has only integers.

### Version resource (type 16, id 1)

A tree of blocks: word cbBlock (header, value and children, without the padding behind it), word cbValue, sz key, padding to 4 bytes, value, padding to 4 bytes, children. There is no type word as in Win32, and strings are ANSI.

- Root key `VS_VERSION_INFO`, value VS_FIXEDFILEINFO (52 bytes).
- Child `StringFileInfo`; its children are named by 8 hex digits, language then code page (`040904E4`); their children are the strings, with cbValue counting the NUL.
- Child `VarFileInfo` with child `Translation`: pairs of words, language and code page.

### Font directory (type 7)

Word count, then for each font: word id of the RT_FONT resource, the first 113 bytes of the FNT header (offsets 0-112 below), sz device name, sz face name.

### Font file (FNT 2.0 and 3.0)

| Off | Size | Field | Notes |
|--:|--:|---|---|
| 0 | 2 | dfVersion | 0x0200 for raster fonts, 0x0300 for the large format; 0x0100 for the vector fonts of Windows 3.1 and for printer metrics files |
| 2 | 4 | dfSize | size of the whole font; the file may be longer |
| 6 | 60 | dfCopyright | |
| 66 | 2 | dfType | low two bits: 0 raster, 1 vector, 3 TrueType (only in .FOT files); 0x04 bits at a fixed address; 0x80 in printer metrics files |
| 68 | 2 | dfPoints | |
| 70 | 2 | dfVertRes | dpi the font was designed for |
| 72 | 2 | dfHorizRes | |
| 74 | 2 | dfAscent | |
| 76 | 2 | dfInternalLeading | |
| 78 | 2 | dfExternalLeading | |
| 80 | 1 | dfItalic | |
| 81 | 1 | dfUnderline | |
| 82 | 1 | dfStrikeOut | |
| 83 | 2 | dfWeight | |
| 85 | 1 | dfCharSet | |
| 86 | 2 | dfPixWidth | 0 for proportional fonts |
| 88 | 2 | dfPixHeight | |
| 90 | 1 | dfPitchAndFamily | bit 0 set: proportional; family in the high nibble |
| 91 | 2 | dfAvgWidth | |
| 93 | 2 | dfMaxWidth | |
| 95 | 1 | dfFirstChar | |
| 96 | 1 | dfLastChar | |
| 97 | 1 | dfDefaultChar | relative to dfFirstChar |
| 98 | 1 | dfBreakChar | relative to dfFirstChar |
| 99 | 2 | dfWidthBytes | bytes per scan line of the whole strike |
| 101 | 4 | dfDevice | file offset of the device name, or 0 |
| 105 | 4 | dfFace | file offset of the face name |
| 109 | 4 | dfBitsPointer | 0 in files |
| 113 | 4 | dfBitsOffset | file offset of the glyph data |
| 117 | 1 | dfReserved | raster fonts only |
| 118 | | glyph table | raster 2.0; **vector fonts have it at 117**, without the reserved byte |

Version 3.0 continues with: 118 dword dfFlags, 122 word dfAspace, 124 word dfBspace, 126 word dfCspace, 128 dword dfColorPointer, 132 16 reserved bytes, 148 glyph table. dfFlags: 1 fixed, 2 proportional, 4 ABC fixed, 8 ABC proportional, 0x10 1 colour, 0x20 16 colours, 0x40 256 colours, 0x80 RGB.

- Default character: a character outside dfFirstChar..dfLastChar is shown as dfFirstChar + dfDefaultChar.
- The glyph table has dfLastChar - dfFirstChar + 2 entries; the last one is an empty sentinel glyph.
- Raster entry 2.0: word width in pixels, word file offset. Raster entry 3.0: word width, dword file offset.
- Raster glyphs are stored by columns: ceil(width / 8) columns of 8 pixels, each dfPixHeight bytes from top to bottom, most significant bit left. A glyph takes ceil(width / 8) * dfPixHeight bytes.
- Vector entry, proportional (dfPitchAndFamily bit 0 set): word offset, word width, in this order. Fixed pitch: only the word offset, and the width is dfPixWidth. Offsets are relative to dfBitsOffset. The strokes of a glyph end where the next glyph starts.
- Vector strokes are pairs of signed bytes, dx and dy, relative to the previous point. The first point is relative to the top left corner of the character cell, y grows downwards. The byte 0x80 before a pair lifts the pen: move there without drawing. When dfPixHeight or dfMaxWidth is above 128, all of these are words and the marker is 0x8000. Example, "H" of MODERN.FON (ascent 25): up, 4 4, 0 21, up, 14 -21, 0 21, up, -14 -11, 14 0.
- The device name offset is 0 when there is no name; the font directory then has an empty string.

A .FON file is an NE library with one FONTDIR (named "FONTDIR") and one or more FONT resources. The ids in the directory match the FONT resources; fonts of one file can have different sizes, but look up each id, do not assume 1, 2, 3.

A .FOT file, made by CreateScalableFontResource, is an NE library without FONT resources. It has a FONTDIR with one entry (id 0) and a resource of type 204 (0xCC), id 1, 128 bytes: the name of the .TTF file, padded with zeros. The header in the directory has dfType 3 in the low byte and the style in the high byte (0x40 regular, 0x20 bold, 0x01 italic, as in the NTM_ flags), and its metrics are in font design units (dfPoints 2048 for the Windows fonts).

## 5. Messages

wParam is one word and lParam one dword. "lo" and "hi" are LOWORD and HIWORD of lParam, "-" is unused and 0. A result is an LRESULT in DX:AX; "0" in the result column means zero when processed. Numbers are in the constant lists.

### Packings that differ from Win32

| Message | Win16 | Win32 (for comparison) |
|---|---|---|
| WM_ACTIVATE | wParam state; lo other window; hi minimized flag | wParam lo state, hi minimized; lParam window |
| WM_CHARTOITEM, WM_VKEYTOITEM | wParam key; lo list box; hi caret index | wParam lo key, hi index; lParam list box |
| WM_COMMAND | wParam id; lo control window; hi notification code | wParam lo id, hi code; lParam window |
| WM_CTLCOLOR | wParam DC; lo control window; hi CTLCOLOR_ type | seven WM_CTLCOLORxxx messages |
| WM_HSCROLL, WM_VSCROLL | wParam code; lo position; hi scroll bar window or 0 | wParam lo code, hi position; lParam window |
| WM_MDIACTIVATE to the client | wParam child; lParam 0 | same |
| WM_MDIACTIVATE to a child | wParam activation flag; lo window activated; hi window deactivated | wParam deactivated; lParam activated |
| WM_MDIGETACTIVE | result lo child window; hi maximized flag | result window; lParam points to the flag |
| WM_MDISETMENU | wParam refresh flag; lo frame menu; hi window menu | wParam frame menu; lParam window menu |
| WM_MENUCHAR | wParam character; lo MF_POPUP or MF_SYSMENU; hi menu | wParam lo character, hi flag; lParam menu |
| WM_MENUSELECT | wParam id or popup handle; lo MF_ flags; hi menu | wParam lo item, hi flags; lParam menu |
| WM_PARENTNOTIFY | wParam event; lo child; hi child id (or x, y) | wParam lo event, hi id; lParam child |
| EM_GETSEL | result lo start; hi end; no pointers | optional pointers |
| EM_SETSEL | wParam 0 scrolls the caret into view, 1 does not; lo start; hi end | wParam start; lParam end |
| EM_LINESCROLL | lo lines; hi characters | wParam characters; lParam lines |
| CB_GETEDITSEL | result lo start; hi end | optional pointers |
| LB_SETSEL | wParam select flag; lo index, 0xFFFF for all | lParam is the full index |
| WM_PAINTCLIPBOARD, WM_SIZECLIPBOARD | lo is a global handle to PAINTSTRUCT or RECT | lParam is the handle |
| WM_CHANGECBCHAIN | wParam removed; lo next | lParam is the next window |
| WM_DDE_ messages | two words in lParam, see section 3 | packed handles for ADVISE, DATA, POKE, ACK |

EM_, BM_, STM_, LB_, CB_ and DM_ numbers start at WM_USER (0x0400), so they overlap each other and private application messages. The meaning depends on the window class of the receiver.

### Complete reference

| Message | wParam | lParam | Result and remarks |
|---|---|---|---|
| WM_NULL | - | - | ignored |
| WM_CREATE | - | segptr CREATESTRUCT | 0, or -1 to cancel the creation |
| WM_NCCREATE | - | segptr CREATESTRUCT | nonzero to continue |
| WM_DESTROY | - | - | 0; sent before the children are destroyed |
| WM_NCDESTROY | - | - | last message of a window |
| WM_MOVE | - | lo x, hi y of the client area | 0 |
| WM_SIZE | SIZE_ type | lo client width, hi height | 0 |
| WM_ACTIVATE | WA_ state | lo window losing or gaining, hi minimized flag | 0 |
| WM_ACTIVATEAPP | activation flag | lo task handle of the other application | 0 |
| WM_SETFOCUS | window losing focus | - | 0 |
| WM_KILLFOCUS | window gaining focus | - | 0 |
| WM_ENABLE | enabled flag | - | 0 |
| WM_SETREDRAW | redraw flag | - | 0; does not invalidate |
| WM_SETTEXT | - | segptr string | for list and combo boxes an error code may be returned |
| WM_GETTEXT | buffer size with NUL | segptr buffer | characters copied |
| WM_GETTEXTLENGTH | - | - | length without NUL |
| WM_PAINT | - (sometimes a DC) | - | 0; generated when the queue is empty and an update region exists |
| WM_CLOSE | - | - | 0; the default destroys the window |
| WM_QUERYENDSESSION | - | - | nonzero agrees to end the session |
| WM_ENDSESSION | session is ending | - | 0 |
| WM_QUIT | exit code | - | never dispatched; GetMessage returns 0 |
| WM_QUERYOPEN | - | - | nonzero allows restoring an icon |
| WM_ERASEBKGND | DC | - | nonzero if erased |
| WM_ICONERASEBKGND | DC | - | as above, for icons with a class icon |
| WM_PAINTICON | see remark | - | undocumented; default draws the class icon |
| WM_SYNCPAINT | flags | lo clip region | undocumented; SetWindowPos uses it to repaint windows of another task |
| WM_SYSCOLORCHANGE | - | - | 0 |
| WM_SYSTEMERROR | error code | - |  |
| WM_SHOWWINDOW | show flag | lo SW_PARENTCLOSING, SW_PARENTOPENING or 0 | 0 |
| WM_CTLCOLOR | DC | lo control, hi CTLCOLOR_ type | background brush handle, or default handling |
| WM_WININICHANGE | - | segptr section name, or 0 | 0 |
| WM_DEVMODECHANGE | - | segptr device name | 0 |
| WM_FONTCHANGE | - | - | 0 |
| WM_TIMECHANGE | - | - | 0 |
| WM_SPOOLERSTATUS | PR_JOBSTATUS | lo jobs left | 0 |
| WM_COMPACTING | share of time spent compacting (0xFFFF = 100%) | - | 0 |
| WM_POWER | PWR_ event | - | PWR_OK or PWR_FAIL |
| WM_CANCELMODE | - | - | 0; release capture, close menus |
| WM_SETCURSOR | window with the cursor | lo HT_ code, hi mouse message | nonzero stops further processing |
| WM_MOUSEACTIVATE | top-level parent | lo HT_ code, hi mouse message | MA_ value |
| WM_CHILDACTIVATE | - | - | 0 |
| WM_QUEUESYNC | - | - | 0 |
| WM_GETMINMAXINFO | - | segptr MINMAXINFO | 0 |
| WM_WINDOWPOSCHANGING | - | segptr WINDOWPOS (writable) | 0 |
| WM_WINDOWPOSCHANGED | - | segptr WINDOWPOS | 0; the default sends WM_MOVE and WM_SIZE |
| WM_NCCALCSIZE | 1 when old rectangles are valid | segptr NCCALCSIZE_PARAMS | 0 or WVR_ flags |
| WM_NCHITTEST | - | lo x, hi y in screen coordinates | HT_ code |
| WM_NCPAINT | update region, or 1 for the whole frame | - | 0 |
| WM_NCACTIVATE | active flag | lo other window, hi minimized flag | nonzero allows the change when deactivating |
| WM_QUERYDRAGICON | - | - | lo cursor or icon handle |
| WM_DROPFILES | drop handle | - | 0; end with DragFinish |
| WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP | virtual key | key data, see below | 0 |
| WM_CHAR, WM_DEADCHAR, WM_SYSCHAR, WM_SYSDEADCHAR | ANSI character | key data | 0 |
| WM_MOUSEMOVE, WM_xBUTTONDOWN, UP, DBLCLK | MK_ flags | lo x, hi y in client coordinates, signed | 0 |
| WM_NCMOUSEMOVE, WM_NCxBUTTONDOWN, UP, DBLCLK | HT_ code | lo x, hi y in screen coordinates | 0 |
| WM_TIMER | timer id | segptr timer procedure or 0 | 0 |
| WM_COMMAND from a menu | command id | 0 | 0 |
| WM_COMMAND from an accelerator | command id | lo 0, hi 1 | 0 |
| WM_COMMAND from a control | control id | lo control window, hi notification code | 0 |
| WM_SYSCOMMAND | SC_ value; low 4 bits are internal | mouse: lo x, hi y; SC_KEYMENU: lo character; accelerator: hi 1 | 0 |
| WM_HSCROLL, WM_VSCROLL | SB_ code | lo position for SB_THUMBTRACK and SB_THUMBPOSITION, hi scroll bar or 0 | 0 |
| WM_INITMENU | menu | - | 0 |
| WM_INITMENUPOPUP | popup menu | lo index in the parent menu, hi system menu flag | 0 |
| WM_MENUSELECT | item id, or popup handle with MF_POPUP | lo MF_ flags, hi menu; when the menu closes lo 0xFFFF, hi 0 | 0 |
| WM_MENUCHAR | character | lo MF_POPUP or MF_SYSMENU, hi menu | hi 0 beep, 1 close the menu, 2 select the item with index lo |
| WM_ENTERIDLE | MSGF_DIALOGBOX or MSGF_MENU | lo dialog or menu owner window | 0 |
| WM_INITDIALOG | first control | value from DialogBoxParam or CreateDialogParam | nonzero lets the dialog manager set the focus |
| WM_GETDLGCODE | virtual key or 0 | segptr MSG or 0 | DLGC_ flags |
| WM_NEXTDLGCTL | 0 next, 1 previous, or a control window | lo nonzero: wParam is a window | 0 |
| WM_SETFONT | font, 0 for the system font | lo redraw flag | 0 |
| WM_GETFONT | - | - | font, 0 for the system font |
| WM_DRAWITEM | control id, 0 for menus | segptr DRAWITEMSTRUCT | nonzero when processed |
| WM_MEASUREITEM | control id, 0 for menus | segptr MEASUREITEMSTRUCT | nonzero when processed |
| WM_DELETEITEM | control id | segptr DELETEITEMSTRUCT | nonzero when processed |
| WM_COMPAREITEM | control id | segptr COMPAREITEMSTRUCT | -1, 0, 1 |
| WM_VKEYTOITEM | virtual key | lo list box, hi caret index | -2 done, -1 default action, or an index |
| WM_CHARTOITEM | character | lo list box, hi caret index | as above |
| WM_PARENTNOTIFY | WM_CREATE or WM_DESTROY | lo child, hi child id | 0 |
| WM_PARENTNOTIFY | WM_LBUTTONDOWN, WM_MBUTTONDOWN, WM_RBUTTONDOWN | lo x, hi y | 0 |
| WM_MDICREATE | - | segptr MDICREATESTRUCT | lo child window |
| WM_MDIDESTROY, WM_MDIRESTORE, WM_MDIMAXIMIZE | child | - | 0 |
| WM_MDIACTIVATE to the client | child | - | 0 |
| WM_MDIACTIVATE to a child | 1 activated, 0 deactivated | lo child activated, hi child deactivated | 0 |
| WM_MDINEXT | child, or 0 for the active one | lo 0 next, 1 previous | 0 |
| WM_MDITILE | MDITILE_ flags | - |  |
| WM_MDICASCADE | MDITILE_SKIPDISABLED or 0 | - |  |
| WM_MDIICONARRANGE | - | - |  |
| WM_MDIGETACTIVE | - | - | lo child, hi 1 when maximized |
| WM_MDISETMENU | 1 refreshes only | lo frame menu, hi window menu (0 keeps the current one) | lo old frame menu; call DrawMenuBar afterwards |
| WM_CUT, WM_COPY, WM_PASTE, WM_CLEAR, WM_UNDO | - | - | for edit controls and combo boxes |
| WM_RENDERFORMAT | format | - | 0; the owner calls SetClipboardData without opening the clipboard |
| WM_RENDERALLFORMATS | - | - | 0 |
| WM_DESTROYCLIPBOARD | - | - | 0 |
| WM_DRAWCLIPBOARD | clipboard owner | - | 0; pass on along the chain |
| WM_PAINTCLIPBOARD | viewer window | lo global handle of a PAINTSTRUCT | 0 |
| WM_SIZECLIPBOARD | viewer window | lo global handle of a RECT | 0 |
| WM_HSCROLLCLIPBOARD, WM_VSCROLLCLIPBOARD | viewer window | lo SB_ code, hi position | 0 |
| WM_ASKCBFORMATNAME | buffer size | segptr buffer | 0 |
| WM_CHANGECBCHAIN | window leaving | lo window after it | 0 |
| WM_QUERYNEWPALETTE | - | - | nonzero when a palette was realized |
| WM_PALETTEISCHANGING, WM_PALETTECHANGED | window that realizes its palette | - | 0 |
| WM_COMMNOTIFY | device id | lo CN_ flags | 0 |
| MM_WOM_OPEN, MM_WOM_CLOSE | wave output handle | - |  |
| MM_WOM_DONE | wave output handle | segptr WAVEHDR |  |
| MM_WIM_DATA | wave input handle | segptr WAVEHDR |  |
| MM_MOM_DONE | MIDI output handle | segptr MIDIHDR |  |
| MM_MIM_DATA, MM_MIM_ERROR | MIDI input handle | short message, status in the low byte |  |
| MM_MIM_LONGDATA, MM_MIM_LONGERROR | MIDI input handle | segptr MIDIHDR |  |
| MM_MCINOTIFY | MCI_NOTIFY_ value | lo device id |  |
| MM_JOY1MOVE, MM_JOY2MOVE | JOY_BUTTON flags | lo x, hi y |  |
| MM_JOY1ZMOVE, MM_JOY2ZMOVE | JOY_BUTTON flags | lo z |  |
| MM_JOYxBUTTONDOWN, UP | JOY_BUTTONnCHG and pressed flags | lo x, hi y |  |
| DM_GETDEFID | - | - | lo id, hi DC_HASDEFID (0x534B), or 0 |
| DM_SETDEFID | id | - | nonzero |
| STM_SETICON | icon | - | previous icon |
| STM_GETICON | - | - | icon |
| BM_GETCHECK | - | - | 0, 1, 2 (grayed) |
| BM_SETCHECK | 0, 1, 2 | - | 0 |
| BM_GETSTATE | - | - | bits 0-1 check, 2 highlight, 3 focus |
| BM_SETSTATE | highlight flag | - | 0 |
| BM_SETSTYLE | BS_ style | lo redraw flag | 0 |
| EM_GETSEL | - | - | lo start, hi end (first character not selected) |
| EM_SETSEL | 0 scroll the caret into view, 1 do not (3.1 applications, multiline) | lo start, hi end; 0, -1 selects all | nonzero |
| EM_GETRECT | - | segptr RECT |  |
| EM_SETRECT, EM_SETRECTNP | - | segptr RECT | NP does not repaint |
| EM_SCROLL | SB_LINEUP, SB_LINEDOWN, SB_PAGEUP, SB_PAGEDOWN | - | undocumented |
| EM_LINESCROLL | - | lo lines, hi characters | nonzero for multiline |
| EM_GETMODIFY | - | - | modified flag |
| EM_SETMODIFY | flag | - |  |
| EM_GETLINECOUNT | - | - | lines |
| EM_LINEINDEX | line, -1 for the caret line | - | index of the first character |
| EM_SETHANDLE | local handle in the application's data segment | - |  |
| EM_GETHANDLE | - | - | local handle |
| EM_LINELENGTH | character index, -1 for the caret line without its selection | - | length |
| EM_REPLACESEL | - | segptr string |  |
| EM_GETLINE | line | segptr buffer; its first word holds the size | characters copied, no NUL added |
| EM_LIMITTEXT | limit, 0 for the maximum | - |  |
| EM_CANUNDO, EM_UNDO | - | - | nonzero on success |
| EM_EMPTYUNDOBUFFER | - | - |  |
| EM_FMTLINES | 1 inserts soft line breaks (CR CR LF) | - | the flag |
| EM_LINEFROMCHAR | character index, -1 for the caret or the start of the selection | - | line |
| EM_SETTABSTOPS | count | segptr array of words in dialog units | nonzero when set |
| EM_SETFONT | - | - | unused; send WM_SETFONT |
| EM_SETWORDBREAK | - | procptr | 3.0 form of EM_SETWORDBREAKPROC |
| EM_SETPASSWORDCHAR | character, 0 shows text | - |  |
| EM_GETPASSWORDCHAR | - | - | character |
| EM_GETFIRSTVISIBLELINE | - | - | line |
| EM_SETREADONLY | flag | - | nonzero |
| EM_SETWORDBREAKPROC | - | procptr |  |
| EM_GETWORDBREAKPROC | - | - | procptr |
| LB_ADDSTRING | - | segptr string, or item data without LBS_HASSTRINGS | index, LB_ERR, LB_ERRSPACE |
| LB_INSERTSTRING | index, -1 for the end | as above | as above |
| LB_DELETESTRING | index | - | items left |
| LB_RESETCONTENT | - | - | 0 |
| LB_SETSEL | select flag | lo index, 0xFFFF for all | LB_ERR on error |
| LB_SETCURSEL | index, -1 for none | - | LB_ERR on error or for -1 |
| LB_GETSEL | index | - | nonzero when selected |
| LB_GETCURSEL | - | - | index or LB_ERR |
| LB_GETTEXT | index | segptr buffer (dword for item data) | length |
| LB_GETTEXTLEN | index | - | length without NUL |
| LB_GETCOUNT | - | - | items |
| LB_SELECTSTRING | index before the first to search, -1 for all | segptr prefix | index or LB_ERR |
| LB_FINDSTRING | as above | segptr prefix | index or LB_ERR |
| LB_FINDSTRINGEXACT | as above | segptr string | index or LB_ERR |
| LB_DIR | DDL_ attributes | segptr file specification | index of the last name, LB_ERR |
| LB_GETTOPINDEX | - | - | index |
| LB_SETTOPINDEX | index | - | LB_ERR on error |
| LB_GETSELCOUNT | - | - | count, LB_ERR for single selection |
| LB_GETSELITEMS | array size | segptr array of words | items stored |
| LB_SELITEMRANGE | select flag | lo first, hi last | LB_ERR on error |
| LB_SETTABSTOPS | count | segptr array of words in dialog units | nonzero when set |
| LB_GETHORIZONTALEXTENT | - | - | pixels |
| LB_SETHORIZONTALEXTENT | pixels | - |  |
| LB_SETCOLUMNWIDTH | pixels | - |  |
| LB_GETITEMRECT | index | segptr RECT | LB_ERR on error |
| LB_GETITEMDATA | index | - | dword |
| LB_SETITEMDATA | index | dword | LB_ERR on error |
| LB_SETCARETINDEX | index | lo nonzero: partly visible is enough, do not scroll | LB_ERR on error |
| LB_GETCARETINDEX | - | - | index |
| LB_SETITEMHEIGHT | index, 0 unless variable height | lo height | LB_ERR on error |
| LB_GETITEMHEIGHT | index, 0 unless variable height | - | height |
| CB_ADDSTRING, CB_INSERTSTRING, CB_DELETESTRING, CB_RESETCONTENT, CB_GETCOUNT, CB_GETCURSEL, CB_SETCURSEL, CB_FINDSTRING, CB_FINDSTRINGEXACT, CB_SELECTSTRING, CB_DIR, CB_GETITEMDATA, CB_SETITEMDATA | as LB_ | as LB_ | CB_ERR, CB_ERRSPACE |
| CB_GETLBTEXT, CB_GETLBTEXTLEN | index | as LB_GETTEXT, LB_GETTEXTLEN | length |
| CB_GETEDITSEL | - | - | lo start, hi end; CB_ERR for CBS_DROPDOWNLIST |
| CB_SETEDITSEL | - | lo start, hi end |  |
| CB_LIMITTEXT | limit | - |  |
| CB_SHOWDROPDOWN | flag | - |  |
| CB_GETDROPPEDSTATE | - | - | nonzero while open |
| CB_GETDROPPEDCONTROLRECT | - | segptr RECT, screen coordinates |  |
| CB_SETITEMHEIGHT | index, -1 for the edit part | lo height | CB_ERR on error |
| CB_GETITEMHEIGHT | index, -1 for the edit part | - | height |
| CB_SETEXTENDEDUI | flag | - |  |
| CB_GETEXTENDEDUI | - | - | flag |

Key data (lParam of the keyboard messages):

| Bits | Meaning |
|---|---|
| 0-15 | repeat count |
| 16-23 | scan code |
| 24 | extended key |
| 29 | Alt held down (1 for WM_SYS messages caused by Alt, 0 when no window has the focus) |
| 30 | key was already down |
| 31 | key is being released |

KF_ constants give the same flags for the high word.

Dialog procedures return a flag that says whether they handled the message; the result itself goes to DWL_MSGRESULT. For these messages the dialog manager returns the value of the dialog procedure directly: WM_CTLCOLOR, WM_COMPAREITEM, WM_VKEYTOITEM, WM_CHARTOITEM, WM_QUERYDRAGICON, WM_INITDIALOG.

## 6. Constants

Values are hexadecimal without prefix. An asterisk marks values that are not part of the public SDK. Negative 16-bit values are shown as bit patterns (FFFF is -1). Driver kit values, debug flags, task compatibility flags and the custom control interface are only in `win16_consts.h`.

### Messages

#### Window messages, general and undocumented

wParam is 16 bits, lParam 32; packings that differ from Win32 are in section 5.

```
0000 WM_NULL                      0048 WM_POWER                     0212 WM_EXITMENULOOP*
0001 WM_CREATE                    0081 WM_NCCREATE                  0213 WM_NEXTMENU*
0002 WM_DESTROY                   0082 WM_NCDESTROY                 0220 WM_MDICREATE
0003 WM_MOVE                      0083 WM_NCCALCSIZE                0221 WM_MDIDESTROY
0004 WM_SIZEWAIT*                 0084 WM_NCHITTEST                 0222 WM_MDIACTIVATE
0005 WM_SIZE                      0085 WM_NCPAINT                   0223 WM_MDIRESTORE
0006 WM_ACTIVATE                  0086 WM_NCACTIVATE                0224 WM_MDINEXT
0007 WM_SETFOCUS                  0087 WM_GETDLGCODE                0225 WM_MDIMAXIMIZE
0008 WM_KILLFOCUS                 0088 WM_SYNCPAINT*                0226 WM_MDITILE
0009 WM_SETVISIBLE*               0089 WM_SYNCTASK*                 0227 WM_MDICASCADE
000A WM_ENABLE                    00A0 WM_NCMOUSEMOVE               0228 WM_MDIICONARRANGE
000B WM_SETREDRAW                 00A1 WM_NCLBUTTONDOWN             0229 WM_MDIGETACTIVE
000C WM_SETTEXT                   00A2 WM_NCLBUTTONUP               022A WM_DROPOBJECT*
000D WM_GETTEXT                   00A3 WM_NCLBUTTONDBLCLK           022B WM_QUERYDROPOBJECT*
000E WM_GETTEXTLENGTH             00A4 WM_NCRBUTTONDOWN             022C WM_BEGINDRAG*
000F WM_PAINT                     00A5 WM_NCRBUTTONUP               022D WM_DRAGLOOP*
0010 WM_CLOSE                     00A6 WM_NCRBUTTONDBLCLK           022E WM_DRAGSELECT*
0011 WM_QUERYENDSESSION           00A7 WM_NCMBUTTONDOWN             022F WM_DRAGMOVE*
0012 WM_QUIT                      00A8 WM_NCMBUTTONUP               0230 WM_MDISETMENU
0013 WM_QUERYOPEN                 00A9 WM_NCMBUTTONDBLCLK           0231 WM_ENTERSIZEMOVE*
0014 WM_ERASEBKGND                0100 WM_KEYDOWN                   0232 WM_EXITSIZEMOVE*
0015 WM_SYSCOLORCHANGE            0100 WM_KEYFIRST                  0233 WM_DROPFILES
0016 WM_ENDSESSION                0101 WM_KEYUP                     0280 WM_KANJIFIRST*
0017 WM_SYSTEMERROR               0102 WM_CHAR                      0280 WM_HANGEULFIRST*
0018 WM_SHOWWINDOW                0103 WM_DEADCHAR                  029F WM_KANJILAST*
0019 WM_CTLCOLOR                  0104 WM_SYSKEYDOWN                029F WM_HANGEULLAST*
001A WM_WININICHANGE              0105 WM_SYSKEYUP                  0300 WM_CUT
001B WM_DEVMODECHANGE             0106 WM_SYSCHAR                   0301 WM_COPY
001C WM_ACTIVATEAPP               0107 WM_SYSDEADCHAR               0302 WM_PASTE
001D WM_FONTCHANGE                0108 WM_YOMICHAR*                 0303 WM_CLEAR
001E WM_TIMECHANGE                0108 WM_KEYLAST                   0304 WM_UNDO
001F WM_CANCELMODE                010A WM_CONVERTREQUEST*           0305 WM_RENDERFORMAT
0020 WM_SETCURSOR                 010B WM_CONVERTRESULT*            0306 WM_RENDERALLFORMATS
0021 WM_MOUSEACTIVATE             010C WM_INTERIM*                  0307 WM_DESTROYCLIPBOARD
0022 WM_CHILDACTIVATE             0110 WM_INITDIALOG                0308 WM_DRAWCLIPBOARD
0023 WM_QUEUESYNC                 0111 WM_COMMAND                   0309 WM_PAINTCLIPBOARD
0024 WM_GETMINMAXINFO             0112 WM_SYSCOMMAND                030A WM_VSCROLLCLIPBOARD
0026 WM_PAINTICON*                0113 WM_TIMER                     030B WM_SIZECLIPBOARD
0027 WM_ICONERASEBKGND            0114 WM_HSCROLL                   030C WM_ASKCBFORMATNAME
0028 WM_NEXTDLGCTL                0115 WM_VSCROLL                   030D WM_CHANGECBCHAIN
0029 WM_ALTTABACTIVE*             0116 WM_INITMENU                  030E WM_HSCROLLCLIPBOARD
002A WM_SPOOLERSTATUS             0117 WM_INITMENUPOPUP             030F WM_QUERYNEWPALETTE
002B WM_DRAWITEM                  0118 WM_SYSTIMER*                 0310 WM_PALETTEISCHANGING
002C WM_MEASUREITEM               011F WM_MENUSELECT                0310 WM_PALETTEGONNACHANGE*
002D WM_DELETEITEM                0120 WM_MENUCHAR                  0311 WM_PALETTECHANGED
002E WM_VKEYTOITEM                0121 WM_ENTERIDLE                 0311 WM_CHANGEPALETTE*
002F WM_CHARTOITEM                0131 WM_LBTRACKPOINT*             0380 WM_PENWINFIRST
0030 WM_SETFONT                   0200 WM_MOUSEMOVE                 038F WM_PENWINLAST
0031 WM_GETFONT                   0200 WM_MOUSEFIRST                0390 WM_COALESCE_FIRST
0032 WM_SETHOTKEY*                0201 WM_LBUTTONDOWN               0390 WM_INTERNAL_COALESCE_FIRST*
0033 WM_GETHOTKEY*                0202 WM_LBUTTONUP                 039F WM_COALESCE_LAST
0034 WM_FILESYSCHANGE*            0203 WM_LBUTTONDBLCLK             03A0 WM_MM_RESERVED_FIRST*
0035 WM_ISACTIVEICON*             0204 WM_RBUTTONDOWN               03B0 WM_INTERNAL_COALESCE_LAST*
0036 WM_UNUSED0036*               0205 WM_RBUTTONUP                 03DF WM_MM_RESERVED_LAST*
0037 WM_QUERYDRAGICON             0206 WM_RBUTTONDBLCLK             03E0 WM_INTERNAL_DDE_FIRST*
0039 WM_COMPAREITEM               0207 WM_MBUTTONDOWN               03EF WM_INTERNAL_DDE_LAST*
0040 WM_TESTING*                  0208 WM_MBUTTONUP                 03F0 WM_CBT_RESERVED_FIRST*
0041 WM_COMPACTING                0209 WM_MBUTTONDBLCLK             03FF WM_CBT_RESERVED_LAST*
0044 WM_COMMNOTIFY                0209 WM_MOUSELAST                 0400 WM_USER
0046 WM_WINDOWPOSCHANGING         0210 WM_PARENTNOTIFY
0047 WM_WINDOWPOSCHANGED          0211 WM_ENTERMENULOOP*
```

#### DDE messages

```
03E0 WM_DDE_FIRST      03E2 WM_DDE_ADVISE     03E5 WM_DDE_DATA       03E8 WM_DDE_EXECUTE
03E0 WM_DDE_INITIATE   03E3 WM_DDE_UNADVISE   03E6 WM_DDE_REQUEST    03E8 WM_DDE_LAST
03E1 WM_DDE_TERMINATE  03E4 WM_DDE_ACK        03E7 WM_DDE_POKE
```

#### Multimedia window messages

```
03A0 MM_JOY1MOVE           03B8 MM_JOY2BUTTONUP       03C0 MM_WIM_DATA           03C7 MM_MOM_OPEN
03A1 MM_JOY2MOVE           03B9 MM_MCINOTIFY          03C1 MM_MIM_OPEN           03C8 MM_MOM_CLOSE
03A2 MM_JOY1ZMOVE          03BB MM_WOM_OPEN           03C2 MM_MIM_CLOSE          03C9 MM_MOM_DONE
03A3 MM_JOY2ZMOVE          03BC MM_WOM_CLOSE          03C3 MM_MIM_DATA           03CA MM_MCISYSTEM_STRING*
03B5 MM_JOY1BUTTONDOWN     03BD MM_WOM_DONE           03C4 MM_MIM_LONGDATA
03B6 MM_JOY2BUTTONDOWN     03BE MM_WIM_OPEN           03C5 MM_MIM_ERROR
03B7 MM_JOY1BUTTONUP       03BF MM_WIM_CLOSE          03C6 MM_MIM_LONGERROR
```

#### Other message numbers

```
0401 WM_CHOOSEFONT_GETLOGFONT  07E8 WM_CPL_LAUNCH             07E9 WM_CPL_LAUNCHED
```

#### WM_ACTIVATE state (wParam)

```
0000 WA_INACTIVE     0001 WA_ACTIVE       0002 WA_CLICKACTIVE
```

#### WM_MOUSEACTIVATE results

```
0001 MA_ACTIVATE          0002 MA_ACTIVATEANDEAT    0003 MA_NOACTIVATE        0004 MA_NOACTIVATEANDEAT
```

#### WM_SIZE type (wParam)

```
0000 SIZE_RESTORED   0001 SIZEICONIC      0003 SIZE_MAXSHOW    0004 SIZEZOOMHIDE
0000 SIZENORMAL      0002 SIZE_MAXIMIZED  0003 SIZEZOOMSHOW    0068 SIZEPALETTE
0001 SIZE_MINIMIZED  0002 SIZEFULLSCREEN  0004 SIZE_MAXHIDE
```

#### WM_SHOWWINDOW status (LOWORD lParam)

```
0001 SW_PARENTCLOSING   0002 SW_OTHERZOOM       0004 SW_OTHERRESTORED
0002 SW_OTHERMAXIMIZED  0003 SW_PARENTOPENING   0004 SW_OTHERUNZOOM
```

#### WM_POWER events and result

PWR_FAIL is a message result, so it is kept as a 32-bit -1.

```
0001 PWR_OK              0002 PWR_SUSPENDRESUME   FFFFFFFF PWR_FAIL
0001 PWR_SUSPENDREQUEST  0003 PWR_CRITICALRESUME
```

#### WM_NCHITTEST codes

16-bit patterns: HTERROR is -2, HTTRANSPARENT is -1. A window procedure returns them sign-extended in DX:AX.

```
0000 HTNOWHERE      0006 HTHSCROLL      000A HTSIZEFIRST*   0011 HTBOTTOMRIGHT
0001 HTCLIENT       0007 HTVSCROLL      000B HTRIGHT        0011 HTSIZELAST*
0002 HTCAPTION      0008 HTMINBUTTON    000C HTTOP          0012 HTBORDER
0003 HTSYSMENU      0008 HTREDUCE       000D HTTOPLEFT      FFFE HTERROR
0004 HTSIZE         0009 HTMAXBUTTON    000E HTTOPRIGHT     FFFF HTTRANSPARENT
0004 HTGROWBOX      0009 HTZOOM         000F HTBOTTOM
0005 HTMENU         000A HTLEFT         0010 HTBOTTOMLEFT
```

#### WM_NCCALCSIZE results

```
0010 WVR_ALIGNTOP     0040 WVR_ALIGNBOTTOM  0200 WVR_VREDRAW      0400 WVR_MAXVALID*
0010 WVR_MINVALID*    0080 WVR_ALIGNRIGHT   0300 WVR_REDRAW
0020 WVR_ALIGNLEFT    0100 WVR_HREDRAW      0400 WVR_VALIDRECTS
```

#### WM_CTLCOLOR control type (HIWORD lParam)

```
0000 CTLCOLOR_MSGBOX     0002 CTLCOLOR_LISTBOX    0004 CTLCOLOR_DLG        0006 CTLCOLOR_STATIC
0001 CTLCOLOR_EDIT       0003 CTLCOLOR_BTN        0005 CTLCOLOR_SCROLLBAR  0008 CTLCOLOR_MAX*
```

#### WM_GETDLGCODE results

```
0001 DLGC_WANTARROWS       0004 DLGC_WANTMESSAGE      0020 DLGC_UNDEFPUSHBUTTON  0100 DLGC_STATIC
0002 DLGC_WANTTAB          0008 DLGC_HASSETSEL        0040 DLGC_RADIOBUTTON      2000 DLGC_BUTTON
0004 DLGC_WANTALLKEYS      0010 DLGC_DEFPUSHBUTTON    0080 DLGC_WANTCHARS
```

#### Mouse key state (wParam)

```
0001 MK_LBUTTON  0004 MK_SHIFT    0010 MK_MBUTTON
0002 MK_RBUTTON  0008 MK_CONTROL
```

#### Keystroke flags (HIWORD lParam)

```
0100 KF_EXTENDED  1000 KF_MENUMODE  4000 KF_REPEAT
0800 KF_DLGMODE   2000 KF_ALTDOWN   8000 KF_UP
```

#### WM_MDITILE flags and MDI client styles

```
0000 MDITILE_VERTICAL      0001 MDIS_ALLCHILDSTYLES   0001 MDITILE_HORIZONTAL    0002 MDITILE_SKIPDISABLED
```

#### PeekMessage and queue status

```
0000 PM_NOREMOVE     0002 QS_MOUSEMOVE    0008 QS_POSTMESSAGE  007F QS_ALLINPUT
0001 PM_REMOVE       0003 PM_VALID*       0010 QS_TIMER        007F QS_VALID*
0001 QS_KEY          0004 QS_MOUSEBUTTON  0020 QS_PAINT
0002 PM_NOYIELD      0006 QS_MOUSE        0040 QS_SENDMESSAGE
```

### Windows

#### Special window handles

```
0000 HWND_DESKTOP      0001 HWND_BOTTOM       FFFF HWND_BROADCAST    FFFF HWND_GROUPTOTOP*
0000 HWND_TOP          FFFE HWND_NOTOPMOST    FFFF HWND_TOPMOST
```

#### Window styles

```
00000000 WS_OVERLAPPED        00200000 WS_VSCROLL           10000000 WS_VISIBLE
00000000 WS_TILED             00400000 WS_DLGFRAME          20000000 WS_MINIMIZE
00010000 WS_MAXIMIZEBOX       00800000 WS_BORDER            20000000 WS_ICONIC
00010000 WS_TABSTOP           00C00000 WS_CAPTION           40000000 WS_CHILD
00020000 WS_MINIMIZEBOX       00CF0000 WS_OVERLAPPEDWINDOW  40000000 WS_CHILDWINDOW
00020000 WS_GROUP             00CF0000 WS_TILEDWINDOW       80000000 WS_POPUP
00040000 WS_THICKFRAME        01000000 WS_MAXIMIZE          80880000 WS_POPUPWINDOW
00040000 WS_SIZEBOX           02000000 WS_CLIPCHILDREN      FFFF0000 WS_VALID*
00080000 WS_SYSMENU           04000000 WS_CLIPSIBLINGS
00100000 WS_HSCROLL           08000000 WS_DISABLED
```

#### Extended window styles

```
00000001 WS_EX_DLGMODALFRAME   00000008 WS_EX_TOPMOST         0000003F WS_EX_VALID*
00000002 WS_EX_DRAGOBJECT*     00000010 WS_EX_ACCEPTFILES
00000004 WS_EX_NOPARENTNOTIFY  00000020 WS_EX_TRANSPARENT
```

#### Window classes

WC_DIALOG is the atom of the dialog class.

```
0001 CS_VREDRAW          001E DLGWINDOWEXTRA      0100 CS_NOKEYCVT         2000 CS_BYTEALIGNWINDOW
0002 CS_HREDRAW          0020 CS_OWNDC            0200 CS_NOCLOSE          4000 CS_GLOBALCLASS
0004 CS_KEYCVTWINDOW     0040 CS_CLASSDC          0800 CS_SAVEBITS         7FEF CS_VALID*
0008 CS_DBLCLKS          0080 CS_PARENTDC         1000 CS_BYTEALIGNCLIENT  8002 WC_DIALOG
```

#### CreateWindow default position

```
8000 CW_USEDEFAULT
```

#### GetWindowLong / GetWindowWord offsets

Negative offsets as 16-bit patterns; cast to int16_t before comparing.

```
FFEC GWL_EXSTYLE     FFF4 GWW_ID          FFFA GWW_HINSTANCE
FFF0 GWL_STYLE       FFF8 GWW_HWNDPARENT  FFFC GWL_WNDPROC
```

#### GetClassLong / GetClassWord offsets

Negative offsets as 16-bit patterns.

```
FFE0 GCW_ATOM           FFEC GCW_CBCLSEXTRA     FFF2 GCW_HICON          FFF8 GCL_MENUNAME
FFE6 GCW_STYLE          FFEE GCW_CBWNDEXTRA     FFF4 GCW_HCURSOR
FFE8 GCL_WNDPROC        FFF0 GCW_HMODULE        FFF6 GCW_HBRBACKGROUND
```

#### Dialog window extra bytes

```
0000 DWL_MSGRESULT  0004 DWL_DLGPROC    0008 DWL_USER
```

#### GetWindow relations

```
0000 GW_HWNDFIRST  0002 GW_HWNDNEXT   0004 GW_OWNER      0005 GW_MAX*
0001 GW_HWNDLAST   0003 GW_HWNDPREV   0005 GW_CHILD
```

#### ShowWindow commands

```
0000 SW_HIDE              0002 SW_SHOWMINIMIZED     0004 SW_SHOWNOACTIVATE    0008 SW_SHOWNA
0000 HIDE_WINDOW          0002 SHOW_ICONWINDOW      0004 SHOW_OPENNOACTIVATE  0009 SW_RESTORE
0001 SW_SHOWNORMAL        0003 SW_SHOWMAXIMIZED     0005 SW_SHOW              0009 SW_MAX*
0001 SW_NORMAL            0003 SW_MAXIMIZE          0006 SW_MINIMIZE
0001 SHOW_OPENWINDOW      0003 SHOW_FULLSCREEN      0007 SW_SHOWMINNOACTIVE
```

#### ScrollWindowEx flags

```
0001 SW_SCROLLCHILDREN  0004 SW_ERASE           8007 SW_VALID*
0002 SW_INVALIDATE      8000 SW_SCROLLWINDOW*
```

#### SetWindowPos flags

```
0001 SWP_NOSIZE          0020 SWP_FRAMECHANGED    0200 SWP_NOOWNERZORDER   1807 SWP_NOCHANGE*
0002 SWP_NOMOVE          0020 SWP_DRAWFRAME       0200 SWP_NOREPOSITION    18E7 SWP_CHANGEMASK*
0004 SWP_NOZORDER        0040 SWP_SHOWWINDOW      0400 SWP_NOSENDCHANGING  2000 SWP_DEFERERASE
0008 SWP_NOREDRAW        0080 SWP_HIDEWINDOW      0800 SWP_NOCLIENTSIZE*   2000 SWP_DEFERDRAWING*
0010 SWP_NOACTIVATE      0100 SWP_NOCOPYBITS      1000 SWP_NOCLIENTMOVE*   27FF SWP_VALID*
```

#### WINDOWPLACEMENT flags

```
0001 WPF_SETMINPOSITION      0002 WPF_RESTORETOMAXIMIZED  0003 WPF_VALID*
```

#### RedrawWindow flags

```
0001 RDW_INVALIDATE       0010 RDW_NOINTERNALPAINT  0100 RDW_UPDATENOW        0FFF RDW_VALID*
0002 RDW_INTERNALPAINT    0020 RDW_NOERASE          0200 RDW_ERASENOW         1000 RDW_REDRAWWINDOW*
0004 RDW_ERASE            0040 RDW_NOCHILDREN       0400 RDW_FRAME            2000 RDW_SUBTRACTSELF*
0008 RDW_VALIDATE         0080 RDW_ALLCHILDREN      0800 RDW_NOFRAME          4000 RDW_COPYRGN*
```

#### GetDCEx flags

```
00000001 DCX_WINDOW            00000100 DCX_EXCLUDEUPDATE*    000104FB DCX_VALID*
00000002 DCX_CACHE             00000200 DCX_INTERSECTUPDATE*  00020000 DCX_NEEDFONT*
00000004 DCX_NORESETATTRS*     00000400 DCX_LOCKWINDOWUPDATE  00040000 DCX_NODELETERGN*
00000008 DCX_CLIPCHILDREN      0000041B DCX_MATCHMASK*        00080000 DCX_NOCLIPCHILDREN*
00000010 DCX_CLIPSIBLINGS      00000800 DCX_INVALID*          00100000 DCX_NORECOMPUTE*
00000020 DCX_PARENTCLIP        00001000 DCX_INUSE*            00200000 DCX_VALIDATE*
00000040 DCX_EXCLUDERGN        00002000 DCX_SAVEDRGNINVALID*
00000080 DCX_INTERSECTRGN      00010000 DCX_USESTYLE
```

#### System commands (WM_SYSCOMMAND wParam)

The low four bits are used by the system: mask with 0xFFF0.

```
F000 SC_SIZE        F030 SC_ZOOM        F080 SC_HSCROLL     F130 SC_TASKLIST
F010 SC_MOVE        F040 SC_NEXTWINDOW  F090 SC_MOUSEMENU   F140 SC_SCREENSAVE
F020 SC_MINIMIZE    F050 SC_PREVWINDOW  F100 SC_KEYMENU     F150 SC_HOTKEY
F020 SC_ICON        F060 SC_CLOSE       F110 SC_ARRANGE
F030 SC_MAXIMIZE    F070 SC_VSCROLL     F120 SC_RESTORE
```

#### System metrics

```
0000 SM_CXSCREEN           000C SM_CYICON             0018 SM_RESERVED1          0024 SM_CXDOUBLECLK
0001 SM_CYSCREEN           000D SM_CXCURSOR           0019 SM_RESERVED2          0025 SM_CYDOUBLECLK
0002 SM_CXVSCROLL          000E SM_CYCURSOR           001A SM_RESERVED3          0026 SM_CXICONSPACING
0003 SM_CYHSCROLL          000F SM_CYMENU             001B SM_RESERVED4          0027 SM_CYICONSPACING
0004 SM_CYCAPTION          0010 SM_CXFULLSCREEN       001C SM_CXMIN              0028 SM_MENUDROPALIGNMENT
0005 SM_CXBORDER           0011 SM_CYFULLSCREEN       001D SM_CYMIN              0029 SM_PENWINDOWS
0006 SM_CYBORDER           0012 SM_CYKANJIWINDOW      001E SM_CXSIZE             002A SM_DBCSENABLED
0007 SM_CXDLGFRAME         0013 SM_MOUSEPRESENT       001F SM_CYSIZE             002A SM_MAX*
0008 SM_CYDLGFRAME         0014 SM_CYVSCROLL          0020 SM_CXFRAME            002B SM_CMETRICS
0009 SM_CYVTHUMB           0015 SM_CXHSCROLL          0021 SM_CYFRAME
000A SM_CXHTHUMB           0016 SM_DEBUG              0022 SM_CXMINTRACK
000B SM_CXICON             0017 SM_SWAPBUTTON         0023 SM_CYMINTRACK
```

#### System colours

```
0000 COLOR_SCROLLBAR            0008 COLOR_WINDOWTEXT           0010 COLOR_BTNSHADOW
0001 COLOR_BACKGROUND           0009 COLOR_CAPTIONTEXT          0011 COLOR_GRAYTEXT
0002 COLOR_ACTIVECAPTION        000A COLOR_ACTIVEBORDER         0012 COLOR_BTNTEXT
0003 COLOR_INACTIVECAPTION      000B COLOR_INACTIVEBORDER       0013 COLOR_INACTIVECAPTIONTEXT
0004 COLOR_MENU                 000C COLOR_APPWORKSPACE         0014 COLOR_BTNHIGHLIGHT
0005 COLOR_WINDOW               000D COLOR_HIGHLIGHT            0014 COLOR_MAX*
0006 COLOR_WINDOWFRAME          000E COLOR_HIGHLIGHTTEXT        0014 COLOR_ENDCOLORS*
0007 COLOR_MENUTEXT             000F COLOR_BTNFACE
```

#### SystemParametersInfo

```
0001 SPI_GETBEEP                000C SPI_LANGDRIVER             0019 SPI_GETICONTITLEWRAP
0001 SPIF_UPDATEINIFILE         000D SPI_ICONHORIZONTALSPACING  001A SPI_SETICONTITLEWRAP
0002 SPI_SETBEEP                000E SPI_GETSCREENSAVETIMEOUT   001B SPI_GETMENUDROPALIGNMENT
0002 SPIF_SENDWININICHANGE      000F SPI_SETSCREENSAVETIMEOUT   001C SPI_SETMENUDROPALIGNMENT
0003 SPI_GETMOUSE               0010 SPI_GETSCREENSAVEACTIVE    001D SPI_SETDOUBLECLKWIDTH
0003 SPIF_VALID*                0011 SPI_SETSCREENSAVEACTIVE    001E SPI_SETDOUBLECLKHEIGHT
0004 SPI_SETMOUSE               0012 SPI_GETGRIDGRANULARITY     001F SPI_GETICONTITLELOGFONT
0005 SPI_GETBORDER              0013 SPI_SETGRIDGRANULARITY     0020 SPI_SETDOUBLECLICKTIME
0006 SPI_SETBORDER              0014 SPI_SETDESKWALLPAPER       0021 SPI_SETMOUSEBUTTONSWAP
0007 SPI_TIMEOUTS*              0015 SPI_SETDESKPATTERN         0022 SPI_SETICONTITLELOGFONT
0008 SPI_KANJIMENU*             0016 SPI_GETKEYBOARDDELAY       0023 SPI_GETFASTTASKSWITCH
000A SPI_GETKEYBOARDSPEED       0017 SPI_SETKEYBOARDDELAY       0024 SPI_SETFASTTASKSWITCH
000B SPI_SETKEYBOARDSPEED       0018 SPI_ICONVERTICALSPACING    0024 SPI_MAX*
```

#### Virtual keys

Letters and digits use their ASCII codes.

```
0001 VK_LBUTTON    0021 VK_PRIOR      0065 VK_NUMPAD5    0079 VK_F10
0002 VK_RBUTTON    0022 VK_NEXT       0066 VK_NUMPAD6    007A VK_F11
0003 VK_CANCEL     0023 VK_END        0067 VK_NUMPAD7    007B VK_F12
0004 VK_MBUTTON    0024 VK_HOME       0068 VK_NUMPAD8    007C VK_F13
0008 VK_BACK       0025 VK_LEFT       0069 VK_NUMPAD9    007D VK_F14
0009 VK_TAB        0026 VK_UP         006A VK_MULTIPLY   007E VK_F15
000C VK_CLEAR      0027 VK_RIGHT      006B VK_ADD        007F VK_F16
000D VK_RETURN     0028 VK_DOWN       006C VK_SEPARATOR  0080 VK_F17
0010 VK_SHIFT      0029 VK_SELECT     006D VK_SUBTRACT   0081 VK_F18
0011 VK_CONTROL    002A VK_PRINT      006E VK_DECIMAL    0082 VK_F19
0012 VK_MENU       002B VK_EXECUTE    006F VK_DIVIDE     0083 VK_F20
0013 VK_PAUSE      002C VK_SNAPSHOT   0070 VK_F1         0084 VK_F21
0014 VK_CAPITAL    002D VK_INSERT     0071 VK_F2         0085 VK_F22
0015 VK_KANA*      002E VK_DELETE     0072 VK_F3         0086 VK_F23
0015 VK_HANGEUL*   002F VK_HELP       0073 VK_F4         0087 VK_F24
0017 VK_JUNJA*     0060 VK_NUMPAD0    0074 VK_F5         0090 VK_NUMLOCK
0019 VK_KANJI*     0061 VK_NUMPAD1    0075 VK_F6         0091 VK_SCROLL
0019 VK_HANJA*     0062 VK_NUMPAD2    0076 VK_F7
001B VK_ESCAPE     0063 VK_NUMPAD3    0077 VK_F8
0020 VK_SPACE      0064 VK_NUMPAD4    0078 VK_F9
```

#### Menu flags

MF_END only appears in menu resources.

```
0000 MF_INSERT           0002 MF_DISABLED         0080 MF_HILITE           0800 MF_SEPARATOR
0000 MF_BYCOMMAND        0004 MF_BITMAP           0080 MF_END              1000 MF_REMOVE
0000 MF_ENABLED          0008 MF_CHECKED          0100 MF_APPEND           2000 MF_SYSMENU
0000 MF_UNCHECKED        0010 MF_POPUP            0100 MF_OWNERDRAW        4000 MF_HELP
0000 MF_STRING           0020 MF_MENUBARBREAK     0200 MF_DELETE           4FFF MF_VALID*
0000 MF_UNHILITE         0040 MF_MENUBREAK        0200 MF_USECHECKBITMAPS  5FFF MF_CHANGE_VALID*
0001 MF_GRAYED           0080 MF_CHANGE           0400 MF_BYPOSITION       8000 MF_MOUSESELECT
```

#### TrackPopupMenu flags

```
0000 TPM_LEFTBUTTON   0002 TPM_RIGHTBUTTON  0008 TPM_RIGHTALIGN
0000 TPM_LEFTALIGN    0004 TPM_CENTERALIGN  000F TPM_VALID*
```

#### Scroll bar codes and selectors

```
0000 SB_LINEUP         0002 SB_PAGEUP         0003 SB_MAX*           0007 SB_BOTTOM
0000 SB_LINELEFT       0002 SB_PAGELEFT       0003 SB_DISABLE_MASK*  0007 SB_RIGHT
0000 SB_HORZ           0002 SB_CTL            0004 SB_THUMBPOSITION  0008 SB_ENDSCROLL
0001 SB_LINEDOWN       0003 SB_PAGEDOWN       0005 SB_THUMBTRACK     0008 SB_MSGCMD_MAX*
0001 SB_LINERIGHT      0003 SB_PAGERIGHT      0006 SB_TOP
0001 SB_VERT           0003 SB_BOTH           0006 SB_LEFT
```

#### EnableScrollBar flags

```
0000 ESB_ENABLE_BOTH    0001 ESB_DISABLE_LTUP   0002 ESB_DISABLE_RTDN
0001 ESB_DISABLE_LEFT   0002 ESB_DISABLE_RIGHT  0003 ESB_DISABLE_BOTH
0001 ESB_DISABLE_UP     0002 ESB_DISABLE_DOWN   0003 ESB_MAX*
```

#### MessageBox

```
0000 MB_OK                0005 MB_RETRYCANCEL       0040 MB_ICONINFORMATION   3000 MB_MODEMASK*
0000 MB_DEFBUTTON1        000F MB_TYPEMASK          00F0 MB_ICONMASK          8000 MB_NOFOCUS
0000 MB_APPLMODAL         0010 MB_ICONHAND          0100 MB_DEFBUTTON2        B377 MB_VALID*
0001 MB_OKCANCEL          0010 MB_ICONSTOP          0200 MB_DEFBUTTON3        C000 MB_MISCMASK*
0002 MB_ABORTRETRYIGNORE  0020 MB_ICONQUESTION      0F00 MB_DEFMASK
0003 MB_YESNOCANCEL       0030 MB_ICONEXCLAMATION   1000 MB_SYSTEMMODAL
0004 MB_YESNO             0040 MB_ICONASTERISK      2000 MB_TASKMODAL
```

#### Standard dialog button ids

```
0001 IDOK      0003 IDABORT   0005 IDIGNORE  0007 IDNO
0002 IDCANCEL  0004 IDRETRY   0006 IDYES
```

#### Predefined cursors (integer resource names in USER)

```
7F00 IDC_ARROW     7F03 IDC_CROSS     7F81 IDC_ICON      7F84 IDC_SIZEWE
7F01 IDC_IBEAM     7F04 IDC_UPARROW   7F82 IDC_SIZENWSE  7F85 IDC_SIZENS
7F02 IDC_WAIT      7F80 IDC_SIZE      7F83 IDC_SIZENESW
```

#### Predefined icons (integer resource names in USER)

```
7F00 IDI_APPLICATION  7F02 IDI_QUESTION     7F04 IDI_ASTERISK
7F01 IDI_HAND         7F03 IDI_EXCLAMATION
```

#### OEM bitmap, cursor and icon ids

```
7F00 OCR_NORMAL       7F83 OCR_SIZENESW     7FE6 OBM_DNARROWD     7FF3 OBM_OLD_RESTORE
7F00 OIC_SAMPLE       7F84 OCR_SIZEWE       7FE7 OBM_UPARROWD     7FF4 OBM_OLD_ZOOM
7F01 OCR_IBEAM        7F85 OCR_SIZENS       7FE8 OBM_RESTORED     7FF5 OBM_OLD_REDUCE
7F01 OIC_HAND         7F86 OCR_SIZEALL      7FE9 OBM_ZOOMD        7FF6 OBM_BTNCORNERS
7F02 OCR_WAIT         7F87 OCR_ICOCUR       7FEA OBM_REDUCED      7FF7 OBM_CHECKBOXES
7F02 OIC_QUES         7FDE OBM_LFARROWI     7FEB OBM_RESTORE      7FF8 OBM_CHECK
7F03 OCR_CROSS        7FDF OBM_RGARROWI     7FEC OBM_ZOOM         7FF9 OBM_BTSIZE
7F03 OIC_BANG         7FE0 OBM_DNARROWI     7FED OBM_REDUCE       7FFA OBM_OLD_LFARROW
7F04 OCR_UP           7FE1 OBM_UPARROWI     7FEE OBM_LFARROW      7FFB OBM_OLD_RGARROW
7F04 OIC_NOTE         7FE2 OBM_COMBO        7FEF OBM_RGARROW      7FFC OBM_OLD_DNARROW
7F80 OCR_SIZE         7FE3 OBM_MNARROW      7FF0 OBM_DNARROW      7FFD OBM_OLD_UPARROW
7F81 OCR_ICON         7FE4 OBM_LFARROWD     7FF1 OBM_UPARROW      7FFE OBM_SIZE
7F82 OCR_SIZENWSE     7FE5 OBM_RGARROWD     7FF2 OBM_CLOSE        7FFF OBM_OLD_CLOSE
```

#### Clipboard formats

```
0001 CF_TEXT             0006 CF_TIFF             000B CF_RIFF             0083 CF_DSPMETAFILEPICT
0002 CF_BITMAP           0007 CF_OEMTEXT          000C CF_WAVE             0200 CF_PRIVATEFIRST
0003 CF_METAFILEPICT     0008 CF_DIB              0080 CF_OWNERDISPLAY     02FF CF_PRIVATELAST
0004 CF_SYLK             0009 CF_PALETTE          0081 CF_DSPTEXT          0300 CF_GDIOBJFIRST
0005 CF_DIF              000A CF_PENDATA          0082 CF_DSPBITMAP        03FF CF_GDIOBJLAST
```

#### WinHelp commands

```
0001 HELP_CONTEXT       0004 HELP_HELPONHELP    0009 HELP_FORCEFILE     0201 HELP_MULTIKEY
0002 HELP_QUIT          0005 HELP_SETINDEX      0101 HELP_KEY           0203 HELP_SETWINPOS
0003 HELP_INDEX         0005 HELP_SETCONTENTS   0102 HELP_COMMAND
0003 HELP_CONTENTS      0008 HELP_CONTEXTPOPUP  0105 HELP_PARTIALKEY
```

#### ExitWindows

```
0042 EW_RESTARTWINDOWS   0043 EW_REBOOTSYSTEM     0044 EW_EXITANDEXECAPP*
```

### Hooks

#### Hook types

WH_MSGFILTER is -1 as a 16-bit pattern.

```
0000 WH_JOURNALRECORD    0005 WH_CBT              000A WH_MAX*             FFFF WH_MIN*
0001 WH_JOURNALPLAYBACK  0006 WH_SYSMSGFILTER     000A WH_MAXHOOK*         FFFF WH_MINHOOK*
0002 WH_KEYBOARD         0007 WH_MOUSE            000A WH_SHELL
0003 WH_GETMESSAGE       0008 WH_HARDWARE         000C WH_CHOOKS*
0004 WH_CALLWNDPROC      0009 WH_DEBUG            FFFF WH_MSGFILTER
```

#### Hook procedure codes

```
0000 MSGF_DIALOGBOX              0003 MSGF_MOVE                   0006 MSGF_NEXTWINDOW
0000 HC_ACTION                   0003 HCBT_CREATEWND              0006 HCBT_CLICKSKIPPED
0000 HCBT_MOVESIZE               0003 HSHELL_ACTIVATESHELLWINDOW  0007 MSGF_CBTHOSEBAGSUSEDTHIS*
0001 MSGF_MESSAGEBOX*            0003 HC_NOREMOVE                 0007 HCBT_KEYSKIPPED
0001 HCBT_MINMAX                 0003 HC_NOREM                    0008 MSGF_MAINLOOP
0001 HSHELL_WINDOWCREATED        0004 MSGF_SIZE                   0008 HCBT_SYSCOMMAND
0001 HC_GETNEXT                  0004 HCBT_DESTROYWND             0009 HCBT_SETFOCUS
0002 MSGF_MENU                   0004 HC_SYSMODALON               1000 MSGF_USER
0002 HCBT_QS                     0005 MSGF_SCROLLBAR              FFFD HC_GETLPLPFN
0002 HSHELL_WINDOWDESTROYED      0005 HCBT_ACTIVATE               FFFE HC_LPLPFNNEXT
0002 HC_SKIP                     0005 HC_SYSMODALOFF              FFFF HC_LPFNNEXT
```

#### Hook procedure codes from DDEML

```
8001 MSGF_DDEMGR
```

### Controls

#### Dialog styles and messages

```
00000001 DS_ABSALIGN    00000020 DS_LOCALEDIT   00000080 DS_MODALFRAME
00000002 DS_SYSMODAL    00000040 DS_SETFONT     00000100 DS_NOIDLEMSG
```

#### Dialog manager messages

```
0400 DM_GETDEFID  0401 DM_SETDEFID  534B DC_HASDEFID
```

#### Static control styles

```
00000000 SS_LEFT            00000005 SS_GRAYRECT        0000000A SS_USERITEM*
00000001 SS_CENTER          00000006 SS_WHITERECT       0000000B SS_SIMPLE
00000002 SS_RIGHT           00000007 SS_BLACKFRAME      0000000C SS_LEFTNOWORDWRAP
00000003 SS_ICON            00000008 SS_GRAYFRAME       00000080 SS_NOPREFIX
00000004 SS_BLACKRECT       00000009 SS_WHITEFRAME
```

#### Static control messages

```
0400 STM_SETICON  0401 STM_GETICON  0402 STM_MSGMAX*
```

#### Button styles

```
00000000 BS_PUSHBUTTON       00000005 BS_3STATE           0000000A BS_PUSHBOX*
00000001 BS_DEFPUSHBUTTON    00000006 BS_AUTO3STATE       0000000B BS_OWNERDRAW
00000002 BS_CHECKBOX         00000007 BS_GROUPBOX         00000020 BS_LEFTTEXT
00000003 BS_AUTOCHECKBOX     00000008 BS_USERBUTTON
00000004 BS_RADIOBUTTON      00000009 BS_AUTORADIOBUTTON
```

#### Button messages

```
0400 BM_GETCHECK  0402 BM_GETSTATE  0404 BM_SETSTYLE
0401 BM_SETCHECK  0403 BM_SETSTATE
```

#### Button notifications (HIWORD lParam of WM_COMMAND)

```
0000 BN_CLICKED        0002 BN_HILITE         0004 BN_DISABLE
0001 BN_PAINT          0003 BN_UNHILITE       0005 BN_DOUBLECLICKED
```

#### Edit control styles

```
00000000 ES_LEFT         00000008 ES_UPPERCASE    00000080 ES_AUTOHSCROLL  00001000 ES_WANTRETURN
00000001 ES_CENTER       00000010 ES_LOWERCASE    00000100 ES_NOHIDESEL
00000002 ES_RIGHT        00000020 ES_PASSWORD     00000400 ES_OEMCONVERT
00000004 ES_MULTILINE    00000040 ES_AUTOVSCROLL  00000800 ES_READONLY
```

#### Edit control messages (WM_USER based, unlike Win32)

```
0400 EM_GETSEL               040C EM_SETHANDLE            0419 EM_LINEFROMCHAR
0401 EM_SETSEL               040D EM_GETHANDLE            041A EM_SETWORDBREAK
0402 EM_GETRECT              040E EM_GETTHUMB*            041B EM_SETTABSTOPS
0403 EM_SETRECT              0411 EM_LINELENGTH           041C EM_SETPASSWORDCHAR
0404 EM_SETRECTNP            0412 EM_REPLACESEL           041D EM_EMPTYUNDOBUFFER
0405 EM_SCROLL*              0413 EM_SETFONT              041E EM_GETFIRSTVISIBLELINE
0406 EM_LINESCROLL           0414 EM_GETLINE              041F EM_SETREADONLY
0408 EM_GETMODIFY            0415 EM_LIMITTEXT            0420 EM_SETWORDBREAKPROC
0409 EM_SETMODIFY            0416 EM_CANUNDO              0421 EM_GETWORDBREAKPROC
040A EM_GETLINECOUNT         0417 EM_UNDO                 0422 EM_GETPASSWORDCHAR
040B EM_LINEINDEX            0418 EM_FMTLINES             0423 EM_MSGMAX*
```

#### Edit control word-break codes

```
0000 WB_LEFT         0001 WB_RIGHT        0002 WB_ISDELIMITER
```

#### Edit control notifications

```
0100 EN_SETFOCUS   0300 EN_CHANGE     0500 EN_ERRSPACE   0601 EN_HSCROLL
0200 EN_KILLFOCUS  0400 EN_UPDATE     0501 EN_MAXTEXT    0602 EN_VSCROLL
```

#### Scroll bar control styles

```
00000000 SBS_HORZ                     00000004 SBS_BOTTOMALIGN
00000001 SBS_VERT                     00000004 SBS_RIGHTALIGN
00000002 SBS_TOPALIGN                 00000004 SBS_SIZEBOXBOTTOMRIGHTALIGN
00000002 SBS_LEFTALIGN                00000008 SBS_SIZEBOX
00000002 SBS_SIZEBOXTOPLEFTALIGN
```

#### List box styles

```
00000001 LBS_NOTIFY             00000020 LBS_OWNERDRAWVARIABLE  00000400 LBS_WANTKEYBOARDINPUT
00000002 LBS_SORT               00000040 LBS_HASSTRINGS         00000800 LBS_EXTENDEDSEL
00000004 LBS_NOREDRAW           00000080 LBS_USETABSTOPS        00001000 LBS_DISABLENOSCROLL
00000008 LBS_MULTIPLESEL        00000100 LBS_NOINTEGRALHEIGHT   00A00003 LBS_STANDARD
00000010 LBS_OWNERDRAWFIXED     00000200 LBS_MULTICOLUMN
```

#### List box messages (WM_USER based, unlike Win32) and results

LB_ERR and LB_ERRSPACE are message results, so they are 32-bit -1 and -2.

```
0000 LB_OKAY                 040E LB_DIR                  041C LB_SELITEMRANGE
0000 LB_CTLCODE              040F LB_GETTOPINDEX          041D LB_SETANCHORINDEX*
0401 LB_ADDSTRING            0410 LB_FINDSTRING           041E LB_GETANCHORINDEX*
0402 LB_INSERTSTRING         0411 LB_GETSELCOUNT          041F LB_SETCARETINDEX
0403 LB_DELETESTRING         0412 LB_GETSELITEMS          0420 LB_GETCARETINDEX
0405 LB_RESETCONTENT         0413 LB_SETTABSTOPS          0421 LB_SETITEMHEIGHT
0406 LB_SETSEL               0414 LB_GETHORIZONTALEXTENT  0422 LB_GETITEMHEIGHT
0407 LB_SETCURSEL            0415 LB_SETHORIZONTALEXTENT  0423 LB_FINDSTRINGEXACT
0408 LB_GETSEL               0416 LB_SETCOLUMNWIDTH       0424 LBCB_CARETON*
0409 LB_GETCURSEL            0417 LB_ADDFILE*             0425 LBCB_CARETOFF*
040A LB_GETTEXT              0418 LB_SETTOPINDEX          0426 LB_MSGMAX*
040B LB_GETTEXTLEN           0419 LB_GETITEMRECT          FFFFFFFE LB_ERRSPACE
040C LB_GETCOUNT             041A LB_GETITEMDATA          FFFFFFFF LB_ERR
040D LB_SELECTSTRING         041B LB_SETITEMDATA
```

#### List box notifications

```
0001 LBN_SELCHANGE  0003 LBN_SELCANCEL  0005 LBN_KILLFOCUS
0002 LBN_DBLCLK     0004 LBN_SETFOCUS   FFFE LBN_ERRSPACE
```

#### Directory listing attributes (LB_DIR, CB_DIR, DlgDirList)

```
0000 DDL_READWRITE     0020 DDL_ARCHIVE       8002 LBD_SIZE*         8020 LBD_SENDDETAILS*
0001 DDL_READONLY      2000 DDL_POSTMSGS      8004 LBD_DATE*         E03F DDL_VALID*
0002 DDL_HIDDEN        4000 DDL_DRIVES        8008 LBD_TIME*
0004 DDL_SYSTEM        8000 DDL_EXCLUSIVE     8010 LBD_ATTRIBUTE*
0010 DDL_DIRECTORY     8001 LBD_UPPERCASE*    801E LBD_FULLDETAILS*
```

#### Combo box styles

```
00000001 CBS_SIMPLE             00000020 CBS_OWNERDRAWVARIABLE  00000200 CBS_HASSTRINGS
00000002 CBS_DROPDOWN           00000040 CBS_AUTOHSCROLL        00000400 CBS_NOINTEGRALHEIGHT
00000003 CBS_DROPDOWNLIST       00000080 CBS_OEMCONVERT         00000800 CBS_DISABLENOSCROLL
00000010 CBS_OWNERDRAWFIXED     00000100 CBS_SORT
```

#### Combo box messages (WM_USER based, unlike Win32) and results

CB_ERR and CB_ERRSPACE are message results, so they are 32-bit -1 and -2.

```
0000 CB_OKAY                   0409 CB_GETLBTEXTLEN           0413 CB_SETITEMHEIGHT
0400 CB_GETEDITSEL             040A CB_INSERTSTRING           0414 CB_GETITEMHEIGHT
0401 CB_LIMITTEXT              040B CB_RESETCONTENT           0415 CB_SETEXTENDEDUI
0402 CB_SETEDITSEL             040C CB_FINDSTRING             0416 CB_GETEXTENDEDUI
0403 CB_ADDSTRING              040D CB_SELECTSTRING           0417 CB_GETDROPPEDSTATE
0404 CB_DELETESTRING           040E CB_SETCURSEL              0418 CB_FINDSTRINGEXACT
0405 CB_DIR                    040F CB_SHOWDROPDOWN           0419 CB_MSGMAX*
0406 CB_GETCOUNT               0410 CB_GETITEMDATA            FFFFFFFE CB_ERRSPACE
0407 CB_GETCURSEL              0411 CB_SETITEMDATA            FFFFFFFF CB_ERR
0408 CB_GETLBTEXT              0412 CB_GETDROPPEDCONTROLRECT
```

#### Combo box notifications

```
0001 CBN_SELCHANGE     0004 CBN_KILLFOCUS     0007 CBN_DROPDOWN      000A CBN_SELENDCANCEL
0002 CBN_DBLCLK        0005 CBN_EDITCHANGE    0008 CBN_CLOSEUP       FFFF CBN_ERRSPACE
0003 CBN_SETFOCUS      0006 CBN_EDITUPDATE    0009 CBN_SELENDOK
```

#### Owner-draw types, actions and states

```
0001 ODT_MENU        0002 ODT_LISTBOX     0003 ODT_COMBOBOX    0004 ODS_DISABLED
0001 ODA_DRAWENTIRE  0002 ODA_SELECT      0004 ODT_BUTTON      0008 ODS_CHECKED
0001 ODS_SELECTED    0002 ODS_GRAYED      0004 ODA_FOCUS       0010 ODS_FOCUS
```

### GDI

#### Region results and combine modes

ERROR is the failing region result.

```
0000 ERROR                  0003 COMPLEXREGION          012C META_SELECTCLIPREGION
0001 NULLREGION             0003 RGN_XOR                0228 META_FILLREGION
0001 RGN_AND                0004 RGN_DIFF               0429 META_FRAMEREGION
0002 CP_REGION              0005 RGN_COPY               06FF META_CREATEREGION
0002 SIMPLEREGION           012A META_INVERTREGION
0002 RGN_OR                 012B META_PAINTREGION
```

#### Mapping modes

```
0001 MM_TEXT         0003 MM_HIMETRIC     0005 MM_HIENGLISH    0007 MM_ISOTROPIC
0002 MM_LOMETRIC     0004 MM_LOENGLISH    0006 MM_TWIPS        0008 MM_ANISOTROPIC
```

#### Coordinate modes

```
0001 ABSOLUTE  0002 RELATIVE
```

#### Binary raster operations

```
0001 R2_BLACK        0005 R2_MASKPENNOT   0009 R2_MASKPEN      000D R2_COPYPEN
0002 R2_NOTMERGEPEN  0006 R2_NOT          000A R2_NOTXORPEN    000E R2_MERGEPENNOT
0003 R2_MASKNOTPEN   0007 R2_XORPEN       000B R2_NOP          000F R2_MERGEPEN
0004 R2_NOTCOPYPEN   0008 R2_NOTMASKPEN   000C R2_MERGENOTPEN  0010 R2_WHITE
```

#### Ternary raster operations

```
00000042 BLACKNESS    00550009 DSTINVERT    00BB0226 MERGEPAINT   00F00021 PATCOPY
001100A6 NOTSRCERASE  005A0049 PATINVERT    00C000CA MERGECOPY    00FB0A09 PATPAINT
00330008 NOTSRCCOPY   00660046 SRCINVERT    00CC0020 SRCCOPY      00FF0062 WHITENESS
00440328 SRCERASE     008800C6 SRCAND       00EE0086 SRCPAINT
```

#### StretchBlt modes

```
0001 BLACKONWHITE         0002 WHITEONBLACK         0003 COLORONCOLOR
0001 STRETCH_ANDSCANS     0002 STRETCH_ORSCANS      0003 STRETCH_DELETESCANS
```

#### Polygon fill modes

```
0001 ALTERNATE  0002 WINDING
```

#### Flood fill modes

```
0000 FLOODFILLBORDER   0001 FLOODFILLSURFACE
```

#### Pen styles

```
0000 PS_SOLID        0002 PS_DOT          0004 PS_DASHDOTDOT   0006 PS_INSIDEFRAME
0001 PS_DASH         0003 PS_DASHDOT      0005 PS_NULL
```

#### Brush styles

```
0000 BS_SOLID       0001 BS_HOLLOW      0003 BS_PATTERN     0005 BS_DIBPATTERN
0001 BS_NULL        0002 BS_HATCHED     0004 BS_INDEXED
```

#### Hatch styles

```
0000 HS_HORIZONTAL  0002 HS_FDIAGONAL   0004 HS_CROSS
0001 HS_VERTICAL    0003 HS_BDIAGONAL   0005 HS_DIAGCROSS
```

#### Object types for EnumObjects

```
0001 OBJ_PEN    0002 OBJ_BRUSH
```

#### Stock objects

```
0000 WHITE_BRUSH          0003 DKGRAY_BRUSH         0008 RT_FONT              000E DEVICE_DEFAULT_FONT
0001 GDIOBJ_PEN*          0004 BLACK_BRUSH          0008 NULL_PEN             000F DEFAULT_PALETTE
0001 LTGRAY_BRUSH         0005 NULL_BRUSH           000A OEM_FIXED_FONT       0010 SYSTEM_FIXED_FONT
0002 GDIOBJ_BRUSH*        0005 HOLLOW_BRUSH         000B ANSI_FIXED_FONT
0002 GRAY_BRUSH           0006 WHITE_PEN            000C ANSI_VAR_FONT
0003 GDIOBJ_FONT*         0007 BLACK_PEN            000D SYSTEM_FONT
```

#### Text output

```
0001 ETO_GRAYED   0002 ETO_OPAQUE   0004 ETO_CLIPPED
```

#### DrawText formats

```
0000 DT_TOP              0004 DT_VCENTER          0040 DT_EXPANDTABS       0400 DT_CALCRECT
0000 DT_LEFT             0008 DT_BOTTOM           0080 DT_TABSTOP          0800 DT_NOPREFIX
0001 DT_CENTER           0010 DT_WORDBREAK        0100 DT_NOCLIP           1000 DT_INTERNAL
0002 DT_RIGHT            0020 DT_SINGLELINE       0200 DT_EXTERNALLEADING  1FFF DT_VALID*
```

#### Background modes

```
0001 TRANSPARENT    0002 OPAQUE         0003 TRANSPARENT1*
```

#### Text alignment

```
0000 TA_NOUPDATECP  0000 TA_TOP         0002 TA_RIGHT       0008 TA_BOTTOM
0000 TA_LEFT        0001 TA_UPDATECP    0006 TA_CENTER      0018 TA_BASELINE
```

#### Mapper flags

```
0001 ASPECT_FILTERING
```

#### LOGFONT: sizes, weight

```
0020 LF_FACESIZE      00C8 FW_ULTRALIGHT    0258 FW_SEMIBOLD      0384 FW_HEAVY
0040 LF_FULLFACESIZE  012C FW_LIGHT         0258 FW_DEMIBOLD      0384 FW_BLACK
0000 FW_DONTCARE      0190 FW_NORMAL        02BC FW_BOLD
0064 FW_THIN          0190 FW_REGULAR       0320 FW_EXTRABOLD
00C8 FW_EXTRALIGHT    01F4 FW_MEDIUM        0320 FW_ULTRABOLD
```

#### LOGFONT: character sets

```
0000 ANSI_CHARSET         0002 SYMBOL_CHARSET       0081 HANGEUL_CHARSET      00FF OEM_CHARSET
0001 DEFAULT_CHARSET      0080 SHIFTJIS_CHARSET     0088 CHINESEBIG5_CHARSET
```

#### LOGFONT: output precision, clipping, quality

```
0000 OUT_DEFAULT_PRECIS     0007 OUT_TT_ONLY_PRECIS     0080 CLIP_EMBEDDED
0001 OUT_STRING_PRECIS      0000 CLIP_DEFAULT_PRECIS    1001 CLIP_TO_PATH
0002 OUT_CHARACTER_PRECIS   0001 CLIP_CHARACTER_PRECIS  0000 DEFAULT_QUALITY
0003 OUT_STROKE_PRECIS      0002 CLIP_STROKE_PRECIS     0001 DRAFT_QUALITY
0004 OUT_TT_PRECIS          000F CLIP_MASK              0002 PROOF_QUALITY
0005 OUT_DEVICE_PRECIS      0010 CLIP_LH_ANGLES
0006 OUT_RASTER_PRECIS      0020 CLIP_TT_ALWAYS
```

#### LOGFONT: pitch and family

```
0000 DEFAULT_PITCH     0000 FF_DONTCARE       0030 FF_MODERN         0001 TMPF_FIXED_PITCH
0001 FIXED_PITCH       0010 FF_ROMAN          0040 FF_SCRIPT
0002 VARIABLE_PITCH    0020 FF_SWISS          0050 FF_DECORATIVE
```

#### TEXTMETRIC pitch bits and NEWTEXTMETRIC flags

TMPF_FIXED_PITCH set means the font is NOT fixed pitch.

```
0002 TMPF_VECTOR    0004 TMPF_TRUETYPE  0008 TMPF_DEVICE
```

#### NEWTEXTMETRIC ntmFlags

```
00000001 NTM_ITALIC   00000020 NTM_BOLD     00000040 NTM_REGULAR
```

#### Font enumeration types

```
0001 RASTER_FONTTYPE    0002 DEVICE_FONTTYPE    0004 TRUETYPE_FONTTYPE
```

#### Glyph outlines and TrueType status

```
0000 GGO_METRICS      0001 TT_PRIM_LINE     0002 GGO_NATIVE       0002 TT_ENABLED
0001 GGO_BITMAP       0001 TT_AVAILABLE     0002 TT_PRIM_QSPLINE  0018 TT_POLYGON_TYPE
```

#### DIB compression, colour use, creation

```
00000000 BI_RGB    00000001 BI_RLE8   00000002 BI_RLE4   00000004 CBM_INIT
```

#### DIB colour table use

```
0000 DIB_RGB_COLORS  0001 DIB_PAL_COLORS
```

#### Palettes

```
0001 PC_RESERVED      0002 PC_EXPLICIT      0004 PC_NOCOLLAPSE
0001 SYSPAL_STATIC    0002 SYSPAL_NOSTATIC
```

#### SetBoundsRect flags

```
0001 DCB_RESET       0002 DCB_DIRTY       0004 DCB_ENABLE      8000 DCB_WINDOWMGR*
0002 DCB_ACCUMULATE  0003 DCB_SET         0008 DCB_DISABLE
```

#### GetDeviceCaps indexes

```
0000 DRIVERVERSION    000E PLANES           001C CURVECAPS        002A ASPECTY
0002 TECHNOLOGY       0010 NUMBRUSHES       001E LINECAPS         002C ASPECTXY
0004 HORZSIZE         0012 NUMPENS          0020 POLYGONALCAPS    0058 LOGPIXELSX
0006 VERTSIZE         0014 NUMMARKERS       0022 TEXTCAPS         005A LOGPIXELSY
0008 HORZRES          0016 NUMFONTS         0024 CLIPCAPS         006A NUMRESERVED
000A VERTRES          0018 NUMCOLORS        0026 RASTERCAPS       006C COLORRES
000C BITSPIXEL        001A PDEVICESIZE      0028 ASPECTX          1003 EXT_DEVICE_CAPS
```

#### GetDeviceCaps: driver transparency index and values

```
0003 NEWTRANSPARENT   0029 SELECTDIB        0001 C1_TRANSPARENT
0028 QUERYROPSUPPORT  005E CAPS1
```

#### TECHNOLOGY values

```
0000 DT_PLOTTER     0002 DT_RASPRINTER  0004 DT_CHARSTREAM  0006 DT_DISPFILE
0001 DT_RASDISPLAY  0003 DT_RASCAMERA   0005 DT_METAFILE
```

#### CURVECAPS bits

```
0000 CC_NONE        0004 CC_CHORD       0020 CC_STYLED      0100 CC_ROUNDRECT
0001 CC_CIRCLES     0008 CC_ELLIPSES    0040 CC_WIDESTYLED
0002 CC_PIE         0010 CC_WIDE        0080 CC_INTERIORS
```

#### LINECAPS bits

```
0000 LC_NONE        0004 LC_MARKER      0010 LC_WIDE        0040 LC_WIDESTYLED
0002 LC_POLYLINE    0008 LC_POLYMARKER  0020 LC_STYLED      0080 LC_INTERIORS
```

#### POLYGONALCAPS bits

```
0000 PC_NONE         0004 PC_WINDPOLYGON  0020 PC_STYLED
0001 PC_POLYGON      0008 PC_SCANLINE     0040 PC_WIDESTYLED
0002 PC_RECTANGLE    0010 PC_WIDE         0080 PC_INTERIORS
```

#### TEXTCAPS bits

```
0001 TC_OP_CHARACTER  0010 TC_CR_ANY        0100 TC_SA_CONTIN     1000 TC_SO_ABLE
0002 TC_OP_STROKE     0020 TC_SF_X_YINDEP   0200 TC_EA_DOUBLE     2000 TC_RA_ABLE
0004 TC_CP_STROKE     0040 TC_SA_DOUBLE     0400 TC_IA_ABLE       4000 TC_VA_ABLE
0008 TC_CR_90         0080 TC_SA_INTEGER    0800 TC_UA_ABLE       8000 TC_RESERVED
```

#### CLIPCAPS bits

```
0000 CP_NONE       0001 CP_RECTANGLE
```

#### RASTERCAPS bits

```
0001 RC_BITBLT        0010 RC_GDI20_OUTPUT  0100 RC_PALETTE       1000 RC_FLOODFILL
0002 RC_BANDING       0020 RC_GDI20_STATE   0200 RC_DIBTODEV      2000 RC_STRETCHDIB
0004 RC_SCALING       0040 RC_SAVEBITMAP    0400 RC_BIGFONT       4000 RC_OP_DX_OUTPUT
0008 RC_BITMAP64      0080 RC_DI_BITMAP     0800 RC_STRETCHBLT    8000 RC_DEVBITS
```

#### Metafile record functions

The high byte is the parameter word count for the fixed-size records.

```
001E META_SAVEDC                 01F9 META_CREATEPATTERNBRUSH     0416 META_INTERSECTCLIPRECT
0035 META_REALIZEPALETTE         0201 META_SETBKCOLOR             0418 META_ELLIPSE
0037 META_SETPALENTRIES          0209 META_SETTEXTCOLOR           0419 META_FLOODFILL
004F META_STARTPAGE              020A META_SETTEXTJUSTIFICATION   041B META_RECTANGLE
0050 META_ENDPAGE                020B META_SETWINDOWORG           041F META_SETPIXEL
0052 META_ABORTDOC               020C META_SETWINDOWEXT           0436 META_ANIMATEPALETTE
005E META_ENDDOC                 020D META_SETVIEWPORTORG         0521 META_TEXTOUT
00F7 META_CREATEPALETTE          020E META_SETVIEWPORTEXT         0538 META_POLYPOLYGON
00F8 META_CREATEBRUSH            020F META_OFFSETWINDOWORG        0548 META_EXTFLOODFILL
0102 META_SETBKMODE              0211 META_OFFSETVIEWPORTORG      061C META_ROUNDRECT
0103 META_SETMAPMODE             0213 META_LINETO                 061D META_PATBLT
0104 META_SETROP2                0214 META_MOVETO                 0626 META_ESCAPE
0105 META_SETRELABS              0220 META_OFFSETCLIPRGN          062F META_DRAWTEXT
0106 META_SETPOLYFILLMODE        0231 META_SETMAPPERFLAGS         06FE META_CREATEBITMAP
0107 META_SETSTRETCHBLTMODE      0234 META_SELECTPALETTE          0817 META_ARC
0108 META_SETTEXTCHAREXTRA       02FA META_CREATEPENINDIRECT      081A META_PIE
0127 META_RESTOREDC              02FB META_CREATEFONTINDIRECT     0830 META_CHORD
012D META_SELECTOBJECT           02FC META_CREATEBRUSHINDIRECT    0922 META_BITBLT
012E META_SETTEXTALIGN           02FD META_CREATEBITMAPINDIRECT   0940 META_DIBBITBLT
0139 META_RESIZEPALETTE          0324 META_POLYGON                0A32 META_EXTTEXTOUT
0142 META_DIBCREATEPATTERNBRUSH  0325 META_POLYLINE               0B23 META_STRETCHBLT
014C META_RESETDC                0410 META_SCALEWINDOWEXT         0B41 META_DIBSTRETCHBLT
014D META_STARTDOC               0412 META_SCALEVIEWPORTEXT       0D33 META_SETDIBTODEV
01F0 META_DELETEOBJECT           0415 META_EXCLUDECLIPRECT        0F43 META_STRETCHDIB
```

### Printing

#### Escape functions

```
0001 NEWFRAME                0015 SETLINECAP              0200 EXTTEXTOUT
0002 ABORTDOC                0016 SETLINEJOIN             0201 GETFACENAME
0003 NEXTBAND                0017 SETMITERLIMIT           0300 ENABLERELATIVEWIDTHS
0004 SETCOLORTABLE           0018 BANDINFO                0301 ENABLEPAIRKERNING
0005 GETCOLORTABLE           0019 DRAWPATTERNRECT         0302 SETKERNTRACK
0006 FLUSHOUTPUT             001A GETVECTORPENSIZE        0303 SETALLJUSTVALUES
0007 DRAFTMODE               001B GETVECTORBRUSHSIZE      0304 SETCHARSET
0008 QUERYESCSUPPORT         001C ENABLEDUPLEX            0800 STRETCHBLT
0009 SETABORTPROC            001D GETSETPAPERBINS         0C00 GETSETSCREENPARAMS
000A STARTDOC                001E GETSETPRINTORIENT       1000 BEGIN_PATH
000B ENDDOC                  001F ENUMPAPERBINS           1002 END_PATH
000C GETPHYSPAGESIZE         0020 SETDIBSCALING           1004 RESTORE_CTM
000D GETPRINTINGOFFSET       0021 EPSPRINTING             1005 SAVE_CTM
000E GETSCALINGFACTOR        0022 ENUMPAPERMETRICS        1006 SET_ARC_DIRECTION
000F MFCOMMENT               0023 GETSETPAPERMETRICS      1007 SET_BACKGROUND_COLOR
0010 GETPENWIDTH             0025 POSTSCRIPT_DATA         1008 SET_POLY_MODE
0011 SETCOPYCOUNT            0026 POSTSCRIPT_IGNORE       1009 SET_SCREEN_ANGLE
0012 SELECTPAPERSOURCE       0027 MOUSETRAILS             100A SET_SPREAD
0013 DEVICEDATA              0100 GETEXTENDEDTEXTMETRICS  100B TRANSFORM_CTM
0013 PASSTHROUGH             0101 GETEXTENTTABLE          100C SET_CLIP_BOX
0014 GETTECHNOLGY            0102 GETPAIRKERNTABLE        100D SET_BOUNDS
0014 GETTECHNOLOGY           0103 GETTRACKKERNTABLE
```

#### Spooler results

Negative results as 16-bit patterns.

```
0000 PR_JOBSTATUS    FFFB SP_OUTOFMEMORY  FFFD SP_USERABORT    FFFF SP_ERROR
4000 SP_NOTREPORTED  FFFC SP_OUTOFDISK    FFFE SP_APPABORT
```

#### Printer driver interface and DEVMODE

```
0001 USA_COUNTRYCODE             000F DMPAPER_QUARTO              000B DMBIN_LARGECAPACITY
0020 CCHDEVICENAME               0010 DMPAPER_10X14               000E DMBIN_CASSETTE
0040 CCHPAPERNAME                0011 DMPAPER_11X17               000E DMBIN_LAST
0001 DM_ORIENTATION              0012 DMPAPER_NOTE                0100 DMBIN_USER
0001 DM_UPDATE                   0013 DMPAPER_ENV_9               FFFC DMRES_HIGH
0001 DM_OUT_DEFAULT              0014 DMPAPER_ENV_10              FFFD DMRES_MEDIUM
0002 DM_PAPERSIZE                0015 DMPAPER_ENV_11              FFFE DMRES_LOW
0002 DM_COPY                     0016 DMPAPER_ENV_12              FFFF DMRES_DRAFT
0002 DM_OUT_BUFFER               0017 DMPAPER_ENV_14              0001 DMCOLOR_MONOCHROME
0004 DM_PAPERLENGTH              0018 DMPAPER_CSHEET              0002 DMCOLOR_COLOR
0004 DM_PROMPT                   0019 DMPAPER_DSHEET              0001 DMDUP_SIMPLEX
0004 DM_IN_PROMPT                001A DMPAPER_ESHEET              0002 DMDUP_VERTICAL
0008 DM_PAPERWIDTH               001B DMPAPER_ENV_DL              0003 DMDUP_HORIZONTAL
0008 DM_MODIFY                   001C DMPAPER_ENV_C5              0001 DMTT_BITMAP
0008 DM_IN_BUFFER                001D DMPAPER_ENV_C3              0002 DMTT_DOWNLOAD
0010 DM_SCALE                    001E DMPAPER_ENV_C4              0003 DMTT_SUBDEV
0100 DM_COPIES                   001F DMPAPER_ENV_C6              0001 DC_FIELDS
0200 DM_DEFAULTSOURCE            0020 DMPAPER_ENV_C65             0002 DC_PAPERS
030A DM_SPECVERSION              0021 DMPAPER_ENV_B4              0003 DC_PAPERSIZE
0400 DM_PRINTQUALITY             0022 DMPAPER_ENV_B5              0004 DC_MINEXTENT
0800 DM_COLOR                    0023 DMPAPER_ENV_B6              0005 DC_MAXEXTENT
1000 DM_DUPLEX                   0024 DMPAPER_ENV_ITALY           0006 DC_BINS
2000 DM_YRESOLUTION              0025 DMPAPER_ENV_MONARCH         0007 DC_DUPLEX
4000 DM_TTOPTION                 0026 DMPAPER_ENV_PERSONAL        0008 DC_SIZE
0001 DMORIENT_PORTRAIT           0027 DMPAPER_FANFOLD_US          0009 DC_EXTRA
0002 DMORIENT_LANDSCAPE          0028 DMPAPER_FANFOLD_STD_GERMAN  000A DC_VERSION
0001 DMPAPER_FIRST               0029 DMPAPER_FANFOLD_LGL_GERMAN  000B DC_DRIVER
0001 DMPAPER_LETTER              0029 DMPAPER_LAST                000C DC_BINNAMES
0002 DMPAPER_LETTERSMALL         0100 DMPAPER_USER                000D DC_ENUMRESOLUTIONS
0003 DMPAPER_TABLOID             0001 DMBIN_FIRST                 000E DC_FILEDEPENDENCIES
0004 DMPAPER_LEDGER              0001 DMBIN_UPPER                 000F DC_TRUETYPE
0005 DMPAPER_LEGAL               0001 DMBIN_ONLYONE               0010 DC_PAPERNAMES
0006 DMPAPER_STATEMENT           0002 DMBIN_LOWER                 0011 DC_ORIENTATION
0007 DMPAPER_EXECUTIVE           0003 DMBIN_MIDDLE                0012 DC_COPIES
0008 DMPAPER_A3                  0004 DMBIN_MANUAL                0001 DCTT_BITMAP
0009 DMPAPER_A4                  0005 DMBIN_ENVELOPE              0002 DCTT_DOWNLOAD
000A DMPAPER_A4SMALL             0006 DMBIN_ENVMANUAL             0004 DCTT_SUBDEV
000B DMPAPER_A5                  0007 DMBIN_AUTO                  000D PROC_OLDDEVICEMODE
000C DMPAPER_B4                  0008 DMBIN_TRACTOR               005A PROC_EXTDEVICEMODE
000D DMPAPER_B5                  0009 DMBIN_SMALLFMT              005B PROC_DEVICECAPABILITIES
000E DMPAPER_FOLIO               000A DMBIN_LARGEFMT
```

### Kernel

#### GetWinFlags bits

```
0001 WF_PMODE       0010 WF_STANDARD    0040 WF_CPU086      0400 WF_80x87
0002 WF_CPU286      0010 WF_WIN286      0080 WF_CPU186      0800 WF_PAGING
0004 WF_CPU386      0020 WF_ENHANCED    0100 WF_LARGEFRAME  8000 WF_WLO
0008 WF_CPU486      0020 WF_WIN386      0200 WF_SMALLFRAME
```

#### GetFreeSystemResources selectors

```
0000 GFSR_SYSTEMRESOURCES  0001 GFSR_GDIRESOURCES     0002 GFSR_USERRESOURCES    0002 GFSR_VALID*
```

#### Global memory flags

```
0000 GMEM_FIXED        0040 GMEM_ZEROINIT     00FF GMEM_LOCKCOUNT    2000 GMEM_SHARE
0002 GMEM_MOVEABLE     0040 GPTR              0100 GMEM_DISCARDABLE  2000 GMEM_DDESHARE
0010 GMEM_NOCOMPACT    0042 GHND              1000 GMEM_NOT_BANKED   4000 GMEM_NOTIFY
0020 GMEM_NODISCARD    0080 GMEM_MODIFY       1000 GMEM_LOWER        4000 GMEM_DISCARDED
```

#### Local memory flags

```
0000 LMEM_FIXED         0002 LMEM_MOVEABLE      0020 LMEM_NODISCARD     0080 LMEM_MODIFY
0000 NONZEROLPTR        0002 NONZEROLHND        0040 LMEM_ZEROINIT      00FF LMEM_LOCKCOUNT
0000 LNOTIFY_OUTOFMEM*  0002 LNOTIFY_DISCARD*   0040 LPTR               0F00 LMEM_DISCARDABLE
0001 LNOTIFY_MOVE*      0010 LMEM_NOCOMPACT     0042 LHND               4000 LMEM_DISCARDED
```

#### File access

```
0000 OF_READ              0002 DRIVE_REMOVABLE      0080 TF_FORCEDRIVE        2000 OF_PROMPT
0000 OF_SHARE_COMPAT      0003 DRIVE_FIXED          0100 OF_PARSE             4000 OF_EXIST
0000 READ                 0004 DRIVE_REMOTE         0200 OF_DELETE            8000 OF_REOPEN
0001 OF_WRITE             0010 OF_SHARE_EXCLUSIVE   0400 OF_VERIFY            FFFF HFILE_ERROR
0001 WRITE                0020 OF_SHARE_DENY_WRITE  0400 OF_SEARCH
0002 OF_READWRITE         0030 OF_SHARE_DENY_READ   0800 OF_CANCEL
0002 READ_WRITE           0040 OF_SHARE_DENY_NONE   1000 OF_CREATE
```

#### Resource types

```
0001 RT_CURSOR        0004 RT_MENU          0009 RT_ACCELERATOR   000E RT_GROUP_ICON
0001 ORD_LANGDRIVER*  0005 RT_DIALOG        000A RT_RCDATA
0002 RT_BITMAP        0006 RT_STRING        000B DIFFERENCE*
0003 RT_ICON          0007 RT_FONTDIR       000C RT_GROUP_CURSOR
```

#### Error mode and instance errors

```
0000 WEP_FREE_DLL            0001 WEP_SYSTEM_EXIT         0020 HINSTANCE_ERROR
0001 SEM_FAILCRITICALERRORS  0002 SEM_NOGPFAULTERRORBOX   8000 SEM_NOOPENFILEERRORBOX
```

#### Parameter validation and fatal error codes

```
0001 ERO_PARAM_ERROR_BREAK*  0080 ERR_CREATEDC            6042 ERR_BAD_HCURSOR
0001 ERR_GALLOC              0081 ERR_CREATEMETA          6043 ERR_BAD_HICON
0002 ERO_BUFFER_FILL*        0082 ERR_DELOBJSELECTED      6044 ERR_BAD_HDWP
0002 ERR_GREALLOC            0083 ERR_SELBITMAP           6045 ERR_BAD_CID
0003 ERR_GLOCK               0FFF ERR_TYPE_MASK*          6046 ERR_BAD_HDRVR
0004 ERR_LALLOC              1000 ERR_BYTE                6061 ERR_BAD_GDI_OBJECT
0005 ERR_LREALLOC            2000 ERR_WORD                6062 ERR_BAD_HDC
0006 ERR_LLOCK               3000 ERR_SIZE_MASK           6063 ERR_BAD_HPEN
0007 ERR_ALLOCRES            3000 ERR_DWORD               6064 ERR_BAD_HFONT
0008 ERR_LOCKRES             4000 ERR_PARAM               6065 ERR_BAD_HBRUSH
0009 ERR_LOADMODULE          6001 ERR_BAD_VALUE           6066 ERR_BAD_HBITMAP
000C ERR_SIZE_SHIFT*         6002 ERR_BAD_FLAGS           6067 ERR_BAD_HRGN
0040 ERR_CREATEDLG           6003 ERR_BAD_INDEX           6068 ERR_BAD_HPALETTE
0041 ERR_CREATEDLG2          6009 ERR_BAD_SELECTOR        6069 ERR_BAD_HMETAFILE
0042 ERR_REGISTERCLASS       600B ERR_BAD_HANDLE          7004 ERR_BAD_DVALUE
0043 ERR_DCBUSY              6020 ERR_BAD_HINSTANCE       7005 ERR_BAD_DFLAGS
0044 ERR_CREATEWND           6021 ERR_BAD_HMODULE         7006 ERR_BAD_DINDEX
0045 ERR_STRUCEXTRA          6022 ERR_BAD_GLOBAL_HANDLE   7007 ERR_BAD_PTR
0046 ERR_LOADSTR             6023 ERR_BAD_LOCAL_HANDLE    7008 ERR_BAD_FUNC_PTR
0047 ERR_LOADMENU            6024 ERR_BAD_ATOM            700A ERR_BAD_STRING_PTR
0048 ERR_NESTEDBEGINPAINT    6025 ERR_BAD_HFILE           7060 ERR_BAD_COORDS
0049 ERR_BADINDEX            6040 ERR_BAD_HWND            8000 ERR_WARNING
004A ERR_CREATEMENU          6041 ERR_BAD_HMENU           C000 ERR_FLAGS_MASK*
```

#### Network (WNet) results

```
0000 WN_SUCCESS            0006 WN_BAD_PASSWORD       000C WN_CANCEL             0034 WN_ALREADY_CONNECTED
0001 WN_NOT_SUPPORTED      0007 WN_ACCESS_DENIED      000D WN_CONTINUE           0035 WN_DEVICE_ERROR
0002 WN_NET_ERROR          0008 WN_FUNCTION_BUSY      0030 WN_NOT_CONNECTED      0036 WN_CONNECTION_CLOSED
0003 WN_MORE_DATA          0009 WN_WINDOWS_ERROR      0031 WN_OPEN_FILES
0004 WN_BAD_POINTER        000A WN_BAD_USER           0032 WN_BAD_NETNAME
0005 WN_BAD_VALUE          000B WN_OUT_OF_MEMORY      0033 WN_BAD_LOCALNAME
```

#### System modal and task queue states

```
0001 SDS_MENU         0004 SDS_NOTASKQUEUE  0010 SDS_TASKLOCKED
0002 SDS_SYSMODAL     0008 SDS_DIALOG
```

#### Installable drivers

```
0000 DRVCNF_CANCEL          0002 DRVEA_ABNORMALEXIT     0008 DRV_QUERYCONFIGURE
0000 GND_FORWARD            0002 GND_REVERSE            0009 DRV_INSTALL
0001 DRV_LOAD               0003 DRV_OPEN               000A DRV_REMOVE
0001 DRVCNF_OK              0003 GND_VALID*             000B DRV_EXITSESSION
0001 DRVEA_NORMALEXIT       0004 DRV_CLOSE              000C DRV_EXITAPPLICATION
0001 GND_FIRSTINSTANCEONLY  0005 DRV_DISABLE            000F DRV_POWER
0002 DRV_ENABLE             0006 DRV_FREE               0800 DRV_RESERVED
0002 DRVCNF_RESTART         0007 DRV_CONFIGURE          4000 DRV_USER
```

### Comm

#### Parity and stop bits

```
0000 NOPARITY      0001 ODDPARITY     0002 TWOSTOPBITS   0004 CE_RXPARITY
0000 ONESTOPBIT    0001 ONE5STOPBITS  0003 MARKPARITY    FFFF INFINITE
0000 IGNORE        0002 EVENPARITY    0004 SPACEPARITY
```

#### Baud rate indexes

```
FF10 CBR_110     FF14 CBR_2400    FF18 CBR_19200   FF27 CBR_256000
FF11 CBR_300     FF15 CBR_4800    FF1B CBR_38400
FF12 CBR_600     FF16 CBR_9600    FF1F CBR_56000
FF13 CBR_1200    FF17 CBR_14400   FF23 CBR_128000
```

#### Line errors (GetCommError)

```
0001 CE_RXOVER   0020 CE_CTSTO    0200 CE_PTO      8000 CE_MODE
0002 CE_OVERRUN  0040 CE_DSRTO    0400 CE_IOE
0008 CE_FRAME    0080 CE_RLSDTO   0800 CE_DNS
0010 CE_BREAK    0100 CE_TXFULL   1000 CE_OOP
```

#### OpenComm errors

Negative results as 16-bit patterns.

```
FFF4 IE_BAUDRATE  FFF6 IE_HARDWARE  FFFC IE_MEMORY    FFFE IE_OPEN
FFF5 IE_BYTESIZE  FFFB IE_DEFAULT   FFFD IE_NOPEN     FFFF IE_BADID
```

#### Events

```
0001 EV_RXCHAR   0010 EV_DSR      0100 EV_RING     1000 EV_RLSDS
0002 EV_RXFLAG   0020 EV_RLSD     0200 EV_PERR     2000 EV_RingTe
0004 EV_TXEMPTY  0040 EV_BREAK    0400 EV_CTSS     2000 EV_RINGTE
0008 EV_CTS      0080 EV_ERR      0800 EV_DSRS     3FFF EV_VALID*
```

#### WM_COMMNOTIFY codes

```
0001 CN_RECEIVE   0002 CN_TRANSMIT  0004 CN_EVENT
```

#### EscapeCommFunction codes

```
0001 SETXOFF     0004 CLRRTS      0007 RESETDEV    0009 GETMAXCOM
0002 SETXON      0005 SETDTR      0080 LPTx        000A GETBASEIRQ
0003 SETRTS      0006 CLRDTR      0008 GETMAXLPT
```

#### COMSTAT status bits

```
0001 CSTF_CTSHOLD   0004 CSTF_RLSDHOLD  0010 CSTF_XOFFSENT  0040 CSTF_TXIM
0002 CSTF_DSRHOLD   0008 CSTF_XOFFHOLD  0020 CSTF_EOF
```

### Sound

#### Old SOUND driver

Negative results as 16-bit patterns.

```
0000 S_PERIOD512     0002 S_STACCATO      FFF2 S_SERDDR        FFFA S_SERDLN
0000 S_QUEUEEMPTY    0003 S_PERIODVOICE   FFF3 S_SERDFQ        FFFB S_SERBDNT
0000 S_NORMAL        0004 S_WHITE512      FFF4 S_SERDPT        FFFC S_SERQFUL
0001 S_PERIOD1024    0005 S_WHITE1024     FFF5 S_SERDSH        FFFD S_SERMACT
0001 S_THRESHOLD     0006 S_WHITE2048     FFF6 S_SERDMD        FFFE S_SEROFM
0001 S_LEGATO        0007 S_WHITEVOICE    FFF7 S_SERDVL        FFFF S_SERDVNA
0002 S_PERIOD2048    FFF0 S_SERDST        FFF8 S_SERDTP
0002 S_ALLTHRESHOLD  FFF1 S_SERDSR        FFF9 S_SERDCC
```

### Loader and resource encodings

#### Values stored in NE files and binary resources

The headers have no public names for these; the names are MacWin3's own.

```
000F RESTYPE_NAMETABLE    0001 ACCEL_VIRTKEY        0080 DLGITEM_BUTTON       8000 CLASSATOM_MENU
0010 RESTYPE_VERSION      0002 ACCEL_NOINVERT       0081 DLGITEM_EDIT         8001 CLASSATOM_DESKTOP
0010 RESFLAG_MOVEABLE     0004 ACCEL_SHIFT          0082 DLGITEM_STATIC       8002 CLASSATOM_DIALOG
0020 RESFLAG_PURE         0008 ACCEL_CONTROL        0083 DLGITEM_LISTBOX      8003 CLASSATOM_SWITCH
0040 RESFLAG_PRELOAD      0010 ACCEL_ALT            0084 DLGITEM_SCROLLBAR    8004 CLASSATOM_ICONTITLE
1000 RESFLAG_DISCARDABLE  0080 ACCEL_LAST           0085 DLGITEM_COMBOBOX
```

#### WinExec, LoadLibrary and LoadModule failures

Any result below HINSTANCE_ERROR (32) is a failure. The names are MacWin3's own.

```
0000 LOADERR_OUT_OF_MEMORY                  000C LOADERR_OS2_APP
0002 LOADERR_FILE_NOT_FOUND                 000D LOADERR_DOS4_APP
0003 LOADERR_PATH_NOT_FOUND                 000E LOADERR_UNKNOWN_EXE_TYPE
0005 LOADERR_CANNOT_LINK_TASK               000F LOADERR_REAL_MODE_APP
0006 LOADERR_LIB_MULTIPLE_DATA              0010 LOADERR_SECOND_INSTANCE_MULTIPLE_DATA
0008 LOADERR_LOW_MEMORY                     0013 LOADERR_COMPRESSED_EXE
000A LOADERR_WRONG_WINDOWS_VERSION          0014 LOADERR_INVALID_DLL
000B LOADERR_INVALID_EXE                    0015 LOADERR_NEEDS_WIN32
```

### COMMDLG

#### File dialogs

```
00000000 OFN_SHAREWARN             00000010 OFN_SHOWHELP              00000800 OFN_PATHMUSTEXIST
00000001 OFN_READONLY              00000020 OFN_ENABLEHOOK            00001000 OFN_FILEMUSTEXIST
00000001 OFN_SHARENOWARN           00000040 OFN_ENABLETEMPLATE        00002000 OFN_CREATEPROMPT
00000002 OFN_OVERWRITEPROMPT       00000080 OFN_ENABLETEMPLATEHANDLE  00004000 OFN_SHAREAWARE
00000002 OFN_SHAREFALLTHROUGH      00000100 OFN_NOVALIDATE            00008000 OFN_NOREADONLYRETURN
00000004 OFN_HIDEREADONLY          00000200 OFN_ALLOWMULTISELECT      00010000 OFN_NOTESTFILECREATE
00000008 OFN_NOCHANGEDIR           00000400 OFN_EXTENSIONDIFFERENT
```

#### Colour dialog

```
00000001 CC_RGBINIT               00000008 CC_SHOWHELP              00000040 CC_ENABLETEMPLATEHANDLE
00000002 CC_FULLOPEN              00000010 CC_ENABLEHOOK
00000004 CC_PREVENTFULLOPEN       00000020 CC_ENABLETEMPLATE
```

#### Font dialog

```
00000001 CF_SCREENFONTS           00000080 CF_USESTYLE              00004000 CF_FIXEDPITCHONLY
00000002 CF_PRINTERFONTS          00000100 CF_EFFECTS               00008000 CF_WYSIWYG
00000003 CF_BOTH                  00000200 CF_APPLY                 00010000 CF_FORCEFONTEXIST
00000004 CF_SHOWHELP              00000400 CF_ANSIONLY              00020000 CF_SCALABLEONLY
00000008 CF_ENABLEHOOK            00000800 CF_NOVECTORFONTS         00040000 CF_TTONLY
00000010 CF_ENABLETEMPLATE        00000800 CF_NOOEMFONTS            00080000 CF_NOFACESEL
00000020 CF_ENABLETEMPLATEHANDLE  00001000 CF_NOSIMULATIONS         00100000 CF_NOSTYLESEL
00000040 CF_INITTOLOGFONTSTRUCT   00002000 CF_LIMITSIZE             00200000 CF_NOSIZESEL
```

#### Font types reported by the font dialog

```
8000 SIMULATED_FONTTYPE  2000 SCREEN_FONTTYPE     0200 ITALIC_FONTTYPE
4000 PRINTER_FONTTYPE    0100 BOLD_FONTTYPE       0400 REGULAR_FONTTYPE
```

#### Find and replace

```
00000001 FR_DOWN                  00000040 FR_DIALOGTERM            00001000 FR_NOWHOLEWORD
00000002 FR_WHOLEWORD             00000080 FR_SHOWHELP              00002000 FR_ENABLETEMPLATEHANDLE
00000004 FR_MATCHCASE             00000100 FR_ENABLEHOOK            00004000 FR_HIDEUPDOWN
00000008 FR_FINDNEXT              00000200 FR_ENABLETEMPLATE        00008000 FR_HIDEMATCHCASE
00000010 FR_REPLACE               00000400 FR_NOUPDOWN              00010000 FR_HIDEWHOLEWORD
00000020 FR_REPLACEALL            00000800 FR_NOMATCHCASE
```

#### Print dialog

```
00000000 PD_ALLPAGES                   00000400 PD_RETURNDEFAULT
00000001 PD_SELECTION                  00000800 PD_SHOWHELP
00000002 PD_PAGENUMS                   00001000 PD_ENABLEPRINTHOOK
00000004 PD_NOSELECTION                00002000 PD_ENABLESETUPHOOK
00000008 PD_NOPAGENUMS                 00004000 PD_ENABLEPRINTTEMPLATE
00000010 PD_COLLATE                    00008000 PD_ENABLESETUPTEMPLATE
00000020 PD_PRINTTOFILE                00010000 PD_ENABLEPRINTTEMPLATEHANDLE
00000040 PD_PRINTSETUP                 00020000 PD_ENABLESETUPTEMPLATEHANDLE
00000080 PD_NOWARNING                  00040000 PD_USEDEVMODECOPIES
00000100 PD_RETURNDC                   00080000 PD_DISABLEPRINTTOFILE
00000200 PD_RETURNIC                   00100000 PD_HIDEPRINTTOFILE
```

#### List box change codes and DEVNAMES flag

```
0000 CD_LBSELCHANGE   0002 CD_LBSELADD      0001 DN_DEFAULTPRN
0001 CD_LBSELSUB      FFFF CD_LBSELNOITEMS
```

#### CommDlgExtendedError results

```
0000 CDERR_GENERALCODES      FFFF CDERR_DIALOGFAILURE     100C PDERR_DEFAULTDIFFERENT
0001 CDERR_STRUCTSIZE        1000 PDERR_PRINTERCODES      2000 CFERR_CHOOSEFONTCODES
0002 CDERR_INITIALIZATION    1001 PDERR_SETUPFAILURE      2001 CFERR_NOFONTS
0003 CDERR_NOTEMPLATE        1002 PDERR_PARSEFAILURE      2002 CFERR_MAXLESSTHANMIN
0004 CDERR_NOHINSTANCE       1003 PDERR_RETDEFFAILURE     3000 FNERR_FILENAMECODES
0005 CDERR_LOADSTRFAILURE    1004 PDERR_LOADDRVFAILURE    3001 FNERR_SUBCLASSFAILURE
0006 CDERR_FINDRESFAILURE    1005 PDERR_GETDEVMODEFAIL    3002 FNERR_INVALIDFILENAME
0007 CDERR_LOADRESFAILURE    1006 PDERR_INITFAILURE       3003 FNERR_BUFFERTOOSMALL
0008 CDERR_LOCKRESFAILURE    1007 PDERR_NODEVICES         4000 FRERR_FINDREPLACECODES
0009 CDERR_MEMALLOCFAILURE   1008 PDERR_NODEFAULTPRN      4001 FRERR_BUFFERLENGTHZERO
000A CDERR_MEMLOCKFAILURE    1009 PDERR_DNDMMISMATCH      5000 CCERR_CHOOSECOLORCODES
000B CDERR_NOHOOK            100A PDERR_CREATEICFAILURE
000C CDERR_REGISTERMSGFAIL   100B PDERR_PRINTERNOTFOUND
```

#### Dialog template and control ids

Template ids in COMMDLG.DLL: FILEOPENORD 1536, MULTIFILEOPENORD 1537, PRINTDLGORD 1538, PRNSETUPDLGORD 1539, FINDDLGORD 1540, REPLACEDLGORD 1541, FONTDLGORD 1542, FORMATDLGORD31 1543, FORMATDLGORD30 1544 (decimal).

Control ids: psh1-psh16 0400-040F (pshHelp = psh15), chx1-chx16 0410-041F, rad1-rad16 0420-042F, grp1-grp4 0430-0433, frm1-frm4 0434-0437, rct1-rct4 0438-043B, ico1-ico4 043C-043F, stc1-stc32 0440-045F, lst1-lst16 0460-046F, cmb1-cmb16 0470-047F, edt1-edt16 0480-048F, scr1-scr8 0490-0497.

### SHELL

#### Registration database and ShellExecute

```
0000 ERROR_SUCCESS            0006 ERROR_OUTOFMEMORY        001B SE_ERR_ASSOCINCOMPLETE
0001 ERROR_BADDB              0007 ERROR_INVALID_PARAMETER  001C SE_ERR_DDETIMEOUT
0002 ERROR_BADKEY             0008 ERROR_ACCESS_DENIED      001D SE_ERR_DDEFAIL
0003 ERROR_CANTOPEN           0001 REG_SZ                   001E SE_ERR_DDEBUSY
0004 ERROR_CANTREAD           0001 HKEY_CLASSES_ROOT        001F SE_ERR_NOASSOC
0005 ERROR_CANTWRITE          001A SE_ERR_SHARE
```

### DDE

#### DDEML: conversation states and status

```
0000 XST_NULL            0007 XST_POKESENT        000E XST_UNADVACKRCVD    0008 ST_BLOCKED
0001 XST_INCOMPLETE      0008 XST_POKEACKRCVD     000F XST_ADVDATASENT     0010 ST_CLIENT
0002 XST_CONNECTED       0009 XST_EXECSENT        0010 XST_ADVDATAACKRCVD  0020 ST_TERMINATED
0003 XST_INIT1           000A XST_EXECACKRCVD     FFFF CADV_LATEACK        0040 ST_INLIST
0004 XST_INIT2           000B XST_ADVSENT         0001 ST_CONNECTED        0080 ST_BLOCKNEXT
0005 XST_REQSENT         000C XST_UNADVSENT       0002 ST_ADVISE           0100 ST_ISSELF
0006 XST_DATARCVD        000D XST_ADVACKRCVD      0004 ST_ISLOCAL
```

#### DDEML: DDE status word bits

```
0000 DDE_FNOTPROCESSED  2000 DDE_FRELEASE       4000 DDE_FBUSY          8000 DDE_FACK
00FF DDE_FAPPSTATUS     3FF0 DDE_FACKRESERVED   4000 DDE_FDEFERUPD      8000 DDE_FACKREQ
1000 DDE_FREQUESTED     3FFF DDE_FADVRESERVED   4FFF DDE_FDATRESERVED   DFFF DDE_FPOKRESERVED
```

#### DDEML: transactions

```
03EC CP_WINANSI            8000 XCLASS_NOTIFICATION   20B0 XTYP_REQUEST          8072 XTYP_CONNECT_CONFIRM
0002 XTYPF_NOBLOCK         FC00 XCLASS_MASK           20E2 XTYP_WILDCONNECT      8080 XTYP_XACT_COMPLETE
0004 XTYPF_NODATA          0004 XTYP_SHIFT            4010 XTYP_ADVDATA          80A2 XTYP_REGISTER
0008 XTYPF_ACKREQ          00F0 XTYP_MASK             4050 XTYP_EXECUTE          80C2 XTYP_DISCONNECT
1000 XCLASS_BOOL           1030 XTYP_ADVSTART         4090 XTYP_POKE             80D2 XTYP_UNREGISTER
2000 XCLASS_DATA           1062 XTYP_CONNECT          8002 XTYP_ERROR            80F2 XTYP_MONITOR
4000 XCLASS_FLAGS          2022 XTYP_ADVREQ           8040 XTYP_ADVSTOP
```

#### DDEML: special values

All of these are 32-bit.

```
FFFFFFFF TIMEOUT_ASYNC  FFFFFFFF QID_SYNC       FFFFFFFF CBR_BLOCK
```

#### DDEML: DdeInitialize flags

```
00001000 CBF_FAIL_SELFCONNECTIONS   0003F000 CBF_FAIL_ALLSVRXACTIONS    00000010 APPCMD_CLIENTONLY
00002000 CBF_FAIL_CONNECTIONS       00040000 CBF_SKIP_CONNECT_CONFIRMS  00000020 APPCMD_FILTERINITS
00004000 CBF_FAIL_ADVISES           00080000 CBF_SKIP_REGISTRATIONS     00000FF0 APPCMD_MASK
00008000 CBF_FAIL_EXECUTES          00100000 CBF_SKIP_UNREGISTRATIONS   00000000 APPCLASS_STANDARD
00010000 CBF_FAIL_POKES             00200000 CBF_SKIP_DISCONNECTS       00000001 APPCLASS_MONITOR
00020000 CBF_FAIL_REQUESTS          003C0000 CBF_SKIP_ALLNOTIFICATIONS  0000000F APPCLASS_MASK
```

#### DDEML: monitor flags

```
01000000 MF_HSZ_INFO   04000000 MF_POSTMSGS   10000000 MF_ERRORS     40000000 MF_CONV
02000000 MF_SENDMSGS   08000000 MF_CALLBACKS  20000000 MF_LINKS      FF000000 MF_MASK
```

#### DDEML: errors

```
0000 DMLERR_NO_ERROR             4005 DMLERR_EXECACKTIMEOUT       400C DMLERR_POSTMSG_FAILED
4000 DMLERR_FIRST                4006 DMLERR_INVALIDPARAMETER     400D DMLERR_REENTRANCY
4000 DMLERR_ADVACKTIMEOUT        4007 DMLERR_LOW_MEMORY           400E DMLERR_SERVER_DIED
4001 DMLERR_BUSY                 4008 DMLERR_MEMORY_ERROR         400F DMLERR_SYS_ERROR
4002 DMLERR_DATAACKTIMEOUT       4009 DMLERR_NOTPROCESSED         4010 DMLERR_UNADVACKTIMEOUT
4003 DMLERR_DLL_NOT_INITIALIZED  400A DMLERR_NO_CONV_ESTABLISHED  4011 DMLERR_UNFOUND_QUEUE_ID
4004 DMLERR_DLL_USAGE            400B DMLERR_POKEACKTIMEOUT       4011 DMLERR_LAST
```

#### DDEML: other

```
0000 EC_ENABLEALL     0001 DNS_REGISTER     0001 HDATA_APPOWNED   0004 MH_CLEANUP
0002 EC_QUERYWAITING  0002 DNS_UNREGISTER   0001 MH_CREATE        0004 MAX_MONITORS
0008 EC_DISABLE       0004 DNS_FILTERON     0002 MH_KEEP
0080 EC_ENABLEONE     0008 DNS_FILTEROFF    0003 MH_DELETE
```

### OLE

#### Status codes (OLESTATUS, a 16-bit enumeration)

```
0000 OLE_OK                          001D OLE_ERROR_NAME
0001 OLE_WAIT_FOR_RELEASE            001E OLE_ERROR_TEMPLATE
0002 OLE_BUSY                        001F OLE_ERROR_NEW
0003 OLE_ERROR_PROTECT_ONLY          0020 OLE_ERROR_EDIT
0004 OLE_ERROR_MEMORY                0021 OLE_ERROR_OPEN
0005 OLE_ERROR_STREAM                0022 OLE_ERROR_NOT_OPEN
0006 OLE_ERROR_STATIC                0023 OLE_ERROR_LAUNCH
0007 OLE_ERROR_BLANK                 0024 OLE_ERROR_COMM
0008 OLE_ERROR_DRAW                  0025 OLE_ERROR_TERMINATE
0009 OLE_ERROR_METAFILE              0026 OLE_ERROR_COMMAND
000A OLE_ERROR_ABORT                 0027 OLE_ERROR_SHOW
000B OLE_ERROR_CLIPBOARD             0028 OLE_ERROR_DOVERB
000C OLE_ERROR_FORMAT                0029 OLE_ERROR_ADVISE_NATIVE
000D OLE_ERROR_OBJECT                002A OLE_ERROR_ADVISE_PICT
000E OLE_ERROR_OPTION                002B OLE_ERROR_ADVISE_RENAME
000F OLE_ERROR_PROTOCOL              002C OLE_ERROR_POKE_NATIVE
0010 OLE_ERROR_ADDRESS               002D OLE_ERROR_REQUEST_NATIVE
0011 OLE_ERROR_NOT_EQUAL             002E OLE_ERROR_REQUEST_PICT
0012 OLE_ERROR_HANDLE                002F OLE_ERROR_SERVER_BLOCKED
0013 OLE_ERROR_GENERIC               0030 OLE_ERROR_REGISTRATION
0014 OLE_ERROR_CLASS                 0031 OLE_ERROR_ALREADY_REGISTERED
0015 OLE_ERROR_SYNTAX                0032 OLE_ERROR_TASK
0016 OLE_ERROR_DATATYPE              0033 OLE_ERROR_OUTOFDATE
0017 OLE_ERROR_PALETTE               0034 OLE_ERROR_CANT_UPDATE_CLIENT
0018 OLE_ERROR_NOT_LINK              0035 OLE_ERROR_UPDATE
0019 OLE_ERROR_NOT_EMPTY             0036 OLE_ERROR_SETDATA_FORMAT
001A OLE_ERROR_SIZE                  0037 OLE_ERROR_STATIC_FROM_OTHER_OS
001B OLE_ERROR_DRIVE                 03E8 OLE_WARN_DELETE_DATA
001C OLE_ERROR_NETWORK
```

#### Client notifications

```
0000 OLE_CHANGED      0002 OLE_CLOSED       0004 OLE_QUERY_PAINT  0006 OLE_QUERY_RETRY
0001 OLE_SAVED        0003 OLE_RENAMED      0005 OLE_RELEASE
```

#### Asynchronous operation codes

```
0000 OLE_NONE                0008 OLE_CLOSE               0010 OLE_CREATE
0001 OLE_DELETE              0009 OLE_RECONNECT           0011 OLE_CREATEFROMTEMPLATE
0002 OLE_LNKPASTE            000A OLE_SETUPDATEOPTIONS    0012 OLE_CREATELINKFROMFILE
0003 OLE_EMBPASTE            000B OLE_SERVERUNLAUNCH      0013 OLE_COPYFROMLNK
0004 OLE_SHOW                000C OLE_LOADFROMSTREAM      0014 OLE_CREATEFROMFILE
0005 OLE_RUN                 000D OLE_SETDATA             0015 OLE_CREATEINVISIBLE
0006 OLE_ACTIVATE            000E OLE_REQUESTDATA
0007 OLE_UPDATE              000F OLE_OTHER
```

#### Render options, update options, server use

```
0000 olerender_none     0002 olerender_format   0001 oleupdate_onsave   0000 OLE_SERVER_MULTI
0001 olerender_draw     0000 oleupdate_always   0002 oleupdate_oncall   0001 OLE_SERVER_SINGLE
```

#### Object types, verbs and target device flags

```
0001 OT_LINK          0003 OT_STATIC        0001 OF_SET           0004 OF_HANDLER
0002 OT_EMBEDDED      0000 OLEVERB_PRIMARY  0002 OF_GET
```

### TOOLHELP

#### Limits

```
0009 MAX_MODULE_NAME  000B MAX_DATA         00FF MAX_PATH         00FF MAX_CLASSNAME
```

#### Heap walking

```
0000 GLOBAL_ALL                  000B GD_ERRTABLE                 0007 LT_GDI_DC
0001 GLOBAL_LRU                  000C GD_CURSOR                   0007 LT_USER_PALETTE
0002 GLOBAL_FREE                 000E GD_ICON                     0008 LT_GDI_DISABLED_DC
0000 GT_UNKNOWN                  000F GD_NAMETABLE                0008 LT_USER_ED
0001 GT_DGROUP                   000F GD_MAX_RESOURCE             0009 LT_GDI_METADC
0002 GT_DATA                     0100 GF_PDB_OWNER                0009 LT_USER_BWL
0003 GT_CODE                     0000 NORMAL_HEAP                 000A LT_GDI_METAFILE
0004 GT_TASK                     0001 USER_HEAP                   000A LT_GDI_MAX
0005 GT_RESOURCE                 0002 GDI_HEAP                    000A LT_USER_OWNERDRAW
0006 GT_MODULE                   0001 LF_FIXED                    000B LT_USER_SPB
0007 GT_FREE                     0002 LF_FREE                     000C LT_USER_CHECKPOINT
0008 GT_INTERNAL                 0004 LF_MOVEABLE                 000D LT_USER_DCE
0009 GT_SENTINEL                 0000 LT_NORMAL                   000E LT_USER_MWP
000A GT_BURGERMASTER             0001 LT_GDI_PEN                  000F LT_USER_PROP
0000 GD_USERDEFINED              0001 LT_USER_CLASS               0010 LT_USER_LBIV
0001 GD_CURSORCOMPONENT          0002 LT_GDI_BRUSH                0011 LT_USER_MISC
0002 GD_BITMAP                   0002 LT_USER_WND                 0012 LT_USER_ATOMS
0003 GD_ICONCOMPONENT            0003 LT_GDI_FONT                 0013 LT_USER_LOCKINPUTSTATE
0004 GD_MENU                     0003 LT_USER_STRING              0014 LT_USER_HOOKLIST
0005 GD_DIALOG                   0004 LT_GDI_PALETTE              0015 LT_USER_USERSEEUSERDOALLOC
0006 GD_STRING                   0004 LT_USER_MENU                0016 LT_USER_HOTKEYLIST
0007 GD_FONTDIR                  0005 LT_GDI_BITMAP               0017 LT_USER_POPUPMENU
0008 GD_FONT                     0005 LT_USER_CLIP                0020 LT_USER_HANDLETABLE
0009 GD_ACCELERATORS             0006 LT_GDI_RGN                  0020 LT_USER_MAX
000A GD_RCDATA                   0006 LT_USER_CBOX                00FF LT_FREE
```

#### Stack frames, interrupts, notifications

```
0000 FRAME_FAR          000E INT_BADPAGEFAULT   0006 NFY_DELMODULE      0000 NF_NORMAL
0001 FRAME_NEAR         0100 INT_CTLALTSYSRQ    0007 NFY_RIP            0001 NF_TASKSWITCH
0000 INT_DIV0           0000 NFY_UNKNOWN        0008 NFY_TASKIN         0002 NF_RIP
0001 INT_1              0001 NFY_LOADSEG        0009 NFY_TASKOUT        0000 UAE_BOX
0003 INT_3              0002 NFY_FREESEG        000A NFY_INCHAR         0001 NO_UAE_BOX
0006 INT_UDINSTR        0003 NFY_STARTDLL       000B NFY_OUTSTR
000C INT_STKFAULT       0004 NFY_STARTTASK      000C NFY_LOGERROR
000D INT_GPFAULT        0005 NFY_EXITTASK       000D NFY_LOGPARAMERROR
```

### VER

#### Version resource ids

```
0001 VS_VERSION_INFO  0010 VS_FILE_INFO     0064 VS_USER_DEFINED
```

#### VS_FIXEDFILEINFO values

```
00000001 VS_FF_DEBUG           00010000 VOS_DOS               00000007 VFT_STATIC_LIB
00000002 VS_FF_PRERELEASE      00010001 VOS_DOS_WINDOWS16     00000000 VFT2_UNKNOWN
00000004 VS_FF_PATCHED         00010004 VOS_DOS_WINDOWS32     00000001 VFT2_DRV_PRINTER
00000008 VS_FF_PRIVATEBUILD    00020000 VOS_OS216             00000001 VFT2_FONT_RASTER
00000010 VS_FF_INFOINFERRED    00020002 VOS_OS216_PM16        00000002 VFT2_DRV_KEYBOARD
00000020 VS_FF_SPECIALBUILD    00030000 VOS_OS232             00000002 VFT2_FONT_VECTOR
0000003F VS_FFI_FILEFLAGSMASK  00030003 VOS_OS232_PM32        00000003 VFT2_DRV_LANGUAGE
00010000 VS_FFI_STRUCVERSION   00040000 VOS_NT                00000003 VFT2_FONT_TRUETYPE
FEEF04BD VS_FFI_SIGNATURE      00040004 VOS_NT_WINDOWS32      00000004 VFT2_DRV_DISPLAY
00000000 VOS_UNKNOWN           00000000 VFT_UNKNOWN           00000005 VFT2_DRV_MOUSE
00000000 VOS__BASE             00000001 VFT_APP               00000006 VFT2_DRV_NETWORK
00000001 VOS__WINDOWS16        00000002 VFT_DLL               00000007 VFT2_DRV_SYSTEM
00000002 VOS__PM16             00000003 VFT_DRV               00000008 VFT2_DRV_INSTALLABLE
00000003 VOS__PM32             00000004 VFT_FONT              00000009 VFT2_DRV_SOUND
00000004 VOS__WINDOWS32        00000005 VFT_VXD               0000000A VFT2_DRV_COMM
```

#### VerFindFile, VerInstallFile flags and results

```
0001 VFFF_ISSHAREDFILE         00000008 VIF_DIFFLANG          00001000 VIF_CANNOTDELETE
0001 VFF_CURNEDEST             00000010 VIF_DIFFCODEPG        00002000 VIF_CANNOTRENAME
0002 VFF_FILEINUSE             00000020 VIF_DIFFTYPE          00004000 VIF_CANNOTDELETECUR
0004 VFF_BUFFTOOSMALL          00000040 VIF_WRITEPROT         00008000 VIF_OUTOFMEMORY
0001 VIFF_FORCEINSTALL         00000080 VIF_FILEINUSE         00010000 VIF_CANNOTREADSRC
0002 VIFF_DONTDELETEOLD        00000100 VIF_OUTOFSPACE        00020000 VIF_CANNOTREADDST
00000001 VIF_TEMPFILE          00000200 VIF_ACCESSVIOLATION   00040000 VIF_BUFFTOOSMALL
00000002 VIF_MISMATCH          00000400 VIF_SHARINGVIOLATION
00000004 VIF_SRCOLD            00000800 VIF_CANNOTCREATE
```

### LZEXPAND

#### Errors

Negative results as 16-bit patterns; LZCopy and CopyLZFile return them sign-extended in DX:AX.

```
FFF8 LZERROR_UNKNOWNALG    FFFA LZERROR_GLOBLOCK      FFFC LZERROR_WRITE         FFFE LZERROR_BADOUTHANDLE
FFF9 LZERROR_BADVALUE      FFFB LZERROR_GLOBALLOC     FFFD LZERROR_READ          FFFF LZERROR_BADINHANDLE
```

### CPL

#### Control panel applets

```
0001 CPL_INIT               0005 CPL_DBLCLK             0064 CPL_DO_PRINTER_SETUP*
0002 CPL_GETCOUNT           0006 CPL_STOP               0065 CPL_DO_NETPRN_SETUP*
0003 CPL_INQUIRE            0007 CPL_EXIT
0004 CPL_SELECT             0008 CPL_NEWINQUIRE
```

### MMSYSTEM

#### Limits and time formats

```
0020 MAXPNAMELEN     0001 TIME_MS         0004 TIME_BYTES      0010 TIME_MIDI
0080 MAXERRORLENGTH  0002 TIME_SAMPLES    0008 TIME_SMPTE
```

#### Error bases

```
0000 MMSYSERR_BASE              0100 MCIERR_BASE                0480 MCI_WAVE_OFFSET
0020 WAVERR_BASE                0200 MCIERR_CUSTOM_DRIVER_BASE  04C0 MCI_SEQ_OFFSET
0040 MIDIERR_BASE               0200 MCI_STRING_OFFSET          0100 MMIOERR_BASE
0060 TIMERR_BASE                0400 MCI_VD_OFFSET
00A0 JOYERR_BASE                0440 MCI_CD_OFFSET
```

#### Errors

```
0000 MMSYSERR_NOERROR       0021 WAVERR_STILLPLAYING    0000 JOYERR_NOERROR
0001 MMSYSERR_ERROR         0022 WAVERR_UNPREPARED      00A5 JOYERR_PARMS
0002 MMSYSERR_BADDEVICEID   0023 WAVERR_SYNC            00A6 JOYERR_NOCANDO
0003 MMSYSERR_NOTENABLED    0023 WAVERR_LASTERROR       00A7 JOYERR_UNPLUGGED
0004 MMSYSERR_ALLOCATED     0040 MIDIERR_UNPREPARED     0101 MMIOERR_FILENOTFOUND
0005 MMSYSERR_INVALHANDLE   0041 MIDIERR_STILLPLAYING   0102 MMIOERR_OUTOFMEMORY
0006 MMSYSERR_NODRIVER      0042 MIDIERR_NOMAP          0103 MMIOERR_CANNOTOPEN
0007 MMSYSERR_NOMEM         0043 MIDIERR_NOTREADY       0104 MMIOERR_CANNOTCLOSE
0008 MMSYSERR_NOTSUPPORTED  0044 MIDIERR_NODEVICE       0105 MMIOERR_CANNOTREAD
0009 MMSYSERR_BADERRNUM     0045 MIDIERR_INVALIDSETUP   0106 MMIOERR_CANNOTWRITE
000A MMSYSERR_INVALFLAG     0045 MIDIERR_LASTERROR      0107 MMIOERR_CANNOTSEEK
000B MMSYSERR_INVALPARAM    0000 TIMERR_NOERROR         0108 MMIOERR_CANNOTEXPAND
000B MMSYSERR_LASTERROR     0061 TIMERR_NOCANDO         0109 MMIOERR_CHUNKNOTFOUND
0020 WAVERR_BADFORMAT       0081 TIMERR_STRUCT          010A MMIOERR_UNBUFFERED
```

#### MCI errors

```
0101 MCIERR_INVALID_DEVICE_ID         012A MCIERR_UNNAMED_RESOURCE
0103 MCIERR_UNRECOGNIZED_KEYWORD      012B MCIERR_NEW_REQUIRES_ALIAS
0105 MCIERR_UNRECOGNIZED_COMMAND      012C MCIERR_NOTIFY_ON_AUTO_OPEN
0106 MCIERR_HARDWARE                  012D MCIERR_NO_ELEMENT_ALLOWED
0107 MCIERR_INVALID_DEVICE_NAME       012E MCIERR_NONAPPLICABLE_FUNCTION
0108 MCIERR_OUT_OF_MEMORY             012F MCIERR_ILLEGAL_FOR_AUTO_OPEN
0109 MCIERR_DEVICE_OPEN               0130 MCIERR_FILENAME_REQUIRED
010A MCIERR_CANNOT_LOAD_DRIVER        0131 MCIERR_EXTRA_CHARACTERS
010B MCIERR_MISSING_COMMAND_STRING    0132 MCIERR_DEVICE_NOT_INSTALLED
010C MCIERR_PARAM_OVERFLOW            0133 MCIERR_GET_CD
010D MCIERR_MISSING_STRING_ARGUMENT   0134 MCIERR_SET_CD
010E MCIERR_BAD_INTEGER               0135 MCIERR_SET_DRIVE
010F MCIERR_PARSER_INTERNAL           0136 MCIERR_DEVICE_LENGTH
0110 MCIERR_DRIVER_INTERNAL           0137 MCIERR_DEVICE_ORD_LENGTH
0111 MCIERR_MISSING_PARAMETER         0138 MCIERR_NO_INTEGER
0112 MCIERR_UNSUPPORTED_FUNCTION      0140 MCIERR_WAVE_OUTPUTSINUSE
0113 MCIERR_FILE_NOT_FOUND            0141 MCIERR_WAVE_SETOUTPUTINUSE
0114 MCIERR_DEVICE_NOT_READY          0142 MCIERR_WAVE_INPUTSINUSE
0115 MCIERR_INTERNAL                  0143 MCIERR_WAVE_SETINPUTINUSE
0116 MCIERR_DRIVER                    0144 MCIERR_WAVE_OUTPUTUNSPECIFIED
0117 MCIERR_CANNOT_USE_ALL            0145 MCIERR_WAVE_INPUTUNSPECIFIED
0118 MCIERR_MULTIPLE                  0146 MCIERR_WAVE_OUTPUTSUNSUITABLE
0119 MCIERR_EXTENSION_NOT_FOUND       0147 MCIERR_WAVE_SETOUTPUTUNSUITABLE
011A MCIERR_OUTOFRANGE                0148 MCIERR_WAVE_INPUTSUNSUITABLE
011C MCIERR_FLAGS_NOT_COMPATIBLE      0149 MCIERR_WAVE_SETINPUTUNSUITABLE
011E MCIERR_FILE_NOT_SAVED            0150 MCIERR_SEQ_DIV_INCOMPATIBLE
011F MCIERR_DEVICE_TYPE_REQUIRED      0151 MCIERR_SEQ_PORT_INUSE
0120 MCIERR_DEVICE_LOCKED             0152 MCIERR_SEQ_PORT_NONEXISTENT
0121 MCIERR_DUPLICATE_ALIAS           0153 MCIERR_SEQ_PORT_MAPNODEVICE
0122 MCIERR_BAD_CONSTANT              0154 MCIERR_SEQ_PORT_MISCERROR
0123 MCIERR_MUST_USE_SHAREABLE        0155 MCIERR_SEQ_TIMER
0124 MCIERR_MISSING_DEVICE_NAME       0156 MCIERR_SEQ_PORTUNSPECIFIED
0125 MCIERR_BAD_TIME_FORMAT           0157 MCIERR_SEQ_NOMIDIPRESENT
0126 MCIERR_NO_CLOSING_QUOTE          015A MCIERR_NO_WINDOW
0127 MCIERR_DUPLICATE_FLAGS           015B MCIERR_CREATEWINDOW
0128 MCIERR_INVALID_FILE              015C MCIERR_FILE_READ
0129 MCIERR_NULL_PARAMETER_BLOCK      015D MCIERR_FILE_WRITE
```

#### Driver messages

```
0000 DRV_CANCEL     0002 DRV_RESTART    17FF DRV_MCI_LAST
0001 DRV_OK         0800 DRV_MCI_FIRST
```

#### Callback flags

```
00000000 CALLBACK_NULL      00020000 CALLBACK_TASK      00070000 CALLBACK_TYPEMASK
00010000 CALLBACK_WINDOW    00030000 CALLBACK_FUNCTION
```

#### Manufacturer and product ids

```
0001 MM_MICROSOFT        0003 MM_SNDBLST_MIDIOUT  0006 MM_SNDBLST_WAVEOUT  000A MM_MPU401_MIDIOUT
0001 MM_MIDI_MAPPER      0004 MM_SNDBLST_MIDIIN   0007 MM_SNDBLST_WAVEIN   000B MM_MPU401_MIDIIN
0002 MM_WAVE_MAPPER      0005 MM_SNDBLST_SYNTH    0009 MM_ADLIB            000C MM_PC_JOYSTICK
```

#### sndPlaySound flags

```
0000 SND_SYNC       0002 SND_NODEFAULT  0008 SND_LOOP       001F SND_VALID*
0001 SND_ASYNC      0004 SND_MEMORY     0010 SND_NOSTOP
```

#### Waveform audio: callback messages

```
03BB WOM_OPEN   03BD WOM_DONE   03BF WIM_CLOSE
03BC WOM_CLOSE  03BE WIM_OPEN   03C0 WIM_DATA
```

#### Waveform audio: device id and format tag

```
0001 WAVE_FORMAT_PCM  FFFF WAVE_MAPPER
```

#### Waveform audio: open flags, header flags, capabilities, formats

```
00000000 WAVE_INVALIDFORMAT     00000020 WAVE_FORMAT_2S08       00000004 WHDR_BEGINLOOP
00000001 WAVE_FORMAT_QUERY      00000040 WAVE_FORMAT_2M16       00000008 WHDR_ENDLOOP
00000001 WAVE_FORMAT_1M08       00000080 WAVE_FORMAT_2S16       00000010 WHDR_INQUEUE
00000002 WAVE_ALLOWSYNC         00000100 WAVE_FORMAT_4M08       0000001F WHDR_VALID*
00000002 WAVE_FORMAT_1S08       00000200 WAVE_FORMAT_4S08       00000001 WAVECAPS_PITCH
00000003 WAVE_VALID*            00000400 WAVE_FORMAT_4M16       00000002 WAVECAPS_PLAYBACKRATE
00000004 WAVE_FORMAT_1M16       00000800 WAVE_FORMAT_4S16       00000004 WAVECAPS_VOLUME
00000008 WAVE_FORMAT_1S16       00000001 WHDR_DONE              00000008 WAVECAPS_LRVOLUME
00000010 WAVE_FORMAT_2M08       00000002 WHDR_PREPARED          00000010 WAVECAPS_SYNC
```

#### MIDI: callback messages

```
03C1 MIM_OPEN       03C4 MIM_LONGDATA   03C7 MOM_OPEN
03C2 MIM_CLOSE      03C5 MIM_ERROR      03C8 MOM_CLOSE
03C3 MIM_DATA       03C6 MIM_LONGERROR  03C9 MOM_DONE
```

#### MIDI: devices, patch caching, technology

```
0080 MIDIPATCHSIZE       0003 MIDI_CACHE_QUERY    0001 MOD_MIDIPORT        0005 MOD_MAPPER
FFFF MIDIMAPPER          0004 MIDI_UNCACHE        0002 MOD_SYNTH
0001 MIDI_CACHE_ALL      0007 MIDI_CACHE_VALID*   0003 MOD_SQSYNTH
0002 MIDI_CACHE_BESTFIT  FFFF MIDI_MAPPER         0004 MOD_FMSYNTH
```

#### MIDI: header flags and capabilities

```
00000001 MIDICAPS_VOLUME    00000001 MHDR_DONE          00000007 MHDR_VALID*
00000002 MIDICAPS_LRVOLUME  00000002 MHDR_PREPARED
00000004 MIDICAPS_CACHE     00000004 MHDR_INQUEUE
```

#### Auxiliary audio

```
FFFF AUX_MAPPER       0001 AUXCAPS_CDAUDIO  0002 AUXCAPS_AUXIN
```

#### Auxiliary audio capabilities

```
00000001 AUXCAPS_VOLUME    00000002 AUXCAPS_LRVOLUME
```

#### Timer events

```
0000 TIME_ONESHOT   0001 TIME_PERIODIC
```

#### Joystick

```
0001 JOY_BUTTON1     0008 JOY_BUTTON4     0400 JOY_BUTTON3CHG  0001 JOYSTICKID2
0002 JOY_BUTTON2     0100 JOY_BUTTON1CHG  0800 JOY_BUTTON4CHG
0004 JOY_BUTTON3     0200 JOY_BUTTON2CHG  0000 JOYSTICKID1
```

#### Multimedia file I/O

```
0000002B CFSEPCHAR            00000030 MMIO_DENYREAD        00040000 MMIO_FINDPROC
00000000 MMIO_READ            00000040 MMIO_DENYNONE        10000000 MMIO_DIRTY
00000000 MMIO_COMPAT          00000040 MMIO_FINDLIST        10000000 MMIO_GLOBALPROC
00000001 MMIO_ADVANCE_VALID*  00000040 MMIO_CREATELIST      10070000 MMIO_VALIDPROC*
00000001 MMIO_WRITE           00000060 MMIO_CREATE_VALID*   00000000 MMIOM_READ
00000002 MMIO_READWRITE       00000070 MMIO_SHAREMODE       00000001 MMIOM_WRITE
00000003 MMIO_RWMODE          00000070 MMIO_DESCEND_VALID*  00000002 MMIOM_SEEK
00000010 MMIO_FLUSH_VALID*    00000100 MMIO_PARSE           00000003 MMIOM_OPEN
00000010 MMIO_FOURCC_VALID*   00000200 MMIO_DELETE          00000004 MMIOM_CLOSE
00000010 MMIO_EXCLUSIVE       00001000 MMIO_CREATE          00000005 MMIOM_WRITEFLUSH
00000010 MMIO_FHOPEN          00002000 MMIO_DEFAULTBUFFER   00000006 MMIOM_RENAME
00000010 MMIO_EMPTYBUF        00004000 MMIO_EXIST           00008000 MMIOM_USER
00000010 MMIO_TOUPPER         00010000 MMIO_ALLOCBUF        204D454D FOURCC_MEM
00000010 MMIO_FINDCHUNK       00010000 MMIO_INSTALLPROC     20534F44 FOURCC_DOS
00000020 MMIO_DENYWRITE       00020000 MMIO_GETTEMP         46464952 FOURCC_RIFF
00000020 MMIO_FINDRIFF        00020000 MMIO_REMOVEPROC      5453494C FOURCC_LIST
00000020 MMIO_CREATERIFF      0003FFFF MMIO_OPEN_VALID*
```

#### MCI: command messages

```
0803 MCI_OPEN           080C MCI_SPIN           0830 MCI_CUE            0852 MCI_COPY
0804 MCI_CLOSE          080D MCI_SET            0840 MCI_REALIZE        0853 MCI_PASTE
0805 MCI_ESCAPE         080E MCI_STEP           0841 MCI_WINDOW         0854 MCI_UPDATE
0806 MCI_PLAY           080F MCI_RECORD         0842 MCI_PUT            0855 MCI_RESUME
0807 MCI_SEEK           0810 MCI_SYSINFO        0843 MCI_WHERE          0856 MCI_DELETE
0808 MCI_STOP           0811 MCI_BREAK          0844 MCI_FREEZE         0C00 MCI_USER_MESSAGES
0809 MCI_PAUSE          0812 MCI_SOUND          0845 MCI_UNFREEZE
080A MCI_INFO           0813 MCI_SAVE           0850 MCI_LOAD
080B MCI_GETDEVCAPS     0814 MCI_STATUS         0851 MCI_CUT
```

#### MCI: device id and device types

```
0201 MCI_DEVTYPE_VCR             0205 MCI_DEVTYPE_DAT             020A MCI_DEVTYPE_WAVEFORM_AUDIO
0201 MCI_DEVTYPE_FIRST           0206 MCI_DEVTYPE_SCANNER         020B MCI_DEVTYPE_SEQUENCER
0202 MCI_DEVTYPE_VIDEODISC       0207 MCI_DEVTYPE_ANIMATION       020B MCI_DEVTYPE_LAST
0203 MCI_DEVTYPE_OVERLAY         0208 MCI_DEVTYPE_DIGITAL_VIDEO   FFFF MCI_ALL_DEVICE_ID
0204 MCI_DEVTYPE_CD_AUDIO        0209 MCI_DEVTYPE_OTHER
```

#### MCI: modes, notifications and time formats

```
0000 MCI_FORMAT_MILLISECONDS  0005 MCI_FORMAT_SMPTE_25      020D MCI_MODE_STOP
0001 MCI_FORMAT_HMS           0006 MCI_FORMAT_SMPTE_30      020E MCI_MODE_PLAY
0001 MCI_NOTIFY_SUCCESSFUL    0007 MCI_FORMAT_SMPTE_30DROP  020F MCI_MODE_RECORD
0002 MCI_FORMAT_MSF           0008 MCI_FORMAT_BYTES         0210 MCI_MODE_SEEK
0002 MCI_NOTIFY_SUPERSEDED    0008 MCI_NOTIFY_FAILURE       0211 MCI_MODE_PAUSE
0003 MCI_FORMAT_FRAMES        0009 MCI_FORMAT_SAMPLES       0212 MCI_MODE_OPEN
0004 MCI_FORMAT_SMPTE_24      000A MCI_FORMAT_TMSF
0004 MCI_NOTIFY_ABORTED       020C MCI_MODE_NOT_READY
```

#### MCI: command flags and items

Flags go in the 32-bit dwFlags parameter; items go in 32-bit structure members.

```
00000000 MCI_SET_AUDIO_ALL                00004003 MCI_ANIM_GETDEVCAPS_SLOW_RATE
00000000 MCI_ANIM_WINDOW_DEFAULT          00004003 MCI_OVLY_GETDEVCAPS_MAX_WINDOWS
00000000 MCI_OVLY_WINDOW_DEFAULT          00004004 MCI_VD_STATUS_MEDIA_TYPE
00000001 MCI_NOTIFY                       00004004 MCI_VD_GETDEVCAPS_SLOW_RATE
00000001 MCI_STATUS_LENGTH                00004004 MCI_WAVE_STATUS_AVGBYTESPERSEC
00000001 MCI_GETDEVCAPS_CAN_RECORD        00004004 MCI_SEQ_SMPTE
00000001 MCI_SET_AUDIO_LEFT               00004004 MCI_ANIM_STATUS_HPAL
00000002 MCI_WAIT                         00004004 MCI_ANIM_GETDEVCAPS_NORMAL_RATE
00000002 MCI_STATUS_POSITION              00004005 MCI_VD_STATUS_SIDE
00000002 MCI_GETDEVCAPS_HAS_AUDIO         00004005 MCI_VD_GETDEVCAPS_NORMAL_RATE
00000002 MCI_SET_AUDIO_RIGHT              00004005 MCI_WAVE_STATUS_BLOCKALIGN
00000003 MCI_STATUS_NUMBER_OF_TRACKS      00004005 MCI_ANIM_STATUS_STRETCH
00000003 MCI_GETDEVCAPS_HAS_VIDEO         00004006 MCI_VD_STATUS_DISC_SIZE
00000004 MCI_FROM                         00004006 MCI_WAVE_STATUS_BITSPERSAMPLE
00000004 MCI_STATUS_MODE                  00004006 MCI_ANIM_GETDEVCAPS_PALETTES
00000004 MCI_GETDEVCAPS_DEVICE_TYPE       00004007 MCI_WAVE_STATUS_LEVEL
00000005 MCI_STATUS_MEDIA_PRESENT         00004007 MCI_SEQ_STATUS_SLAVE
00000005 MCI_GETDEVCAPS_USES_FILES        00004007 MCI_ANIM_GETDEVCAPS_CAN_STRETCH
00000006 MCI_STATUS_TIME_FORMAT           00004008 MCI_SEQ_STATUS_MASTER
00000006 MCI_GETDEVCAPS_COMPOUND_DEVICE   00004008 MCI_ANIM_GETDEVCAPS_MAX_WINDOWS
00000007 MCI_STATUS_READY                 00004009 MCI_SEQ_STATUS_OFFSET
00000007 MCI_GETDEVCAPS_CAN_EJECT         0000400A MCI_SEQ_STATUS_DIVTYPE
00000008 MCI_TO                           0000FFFD MCI_SEQ_NONE
00000008 MCI_STATUS_CURRENT_TRACK         00010000 MCI_VD_PLAY_REVERSE
00000008 MCI_GETDEVCAPS_CAN_PLAY          00010000 MCI_VD_SEEK_REVERSE
00000009 MCI_GETDEVCAPS_CAN_SAVE          00010000 MCI_VD_GETDEVCAPS_CLV
00000010 MCI_TRACK                        00010000 MCI_VD_SPIN_UP
00000100 MCI_OPEN_SHAREABLE               00010000 MCI_VD_STEP_FRAMES
00000100 MCI_SEEK_TO_START                00010000 MCI_WAVE_OPEN_BUFFER
00000100 MCI_STATUS_ITEM                  00010000 MCI_WAVE_SET_FORMATTAG
00000100 MCI_INFO_PRODUCT                 00010000 MCI_SEQ_SET_TEMPO
00000100 MCI_GETDEVCAPS_ITEM              00010000 MCI_ANIM_OPEN_WS
00000100 MCI_SYSINFO_QUANTITY             00010000 MCI_ANIM_PLAY_SPEED
00000100 MCI_SET_DOOR_OPEN                00010000 MCI_ANIM_STEP_REVERSE
00000100 MCI_BREAK_KEY                    00010000 MCI_ANIM_INFO_TEXT
00000100 MCI_RECORD_INSERT                00010000 MCI_ANIM_REALIZE_NORM
00000100 MCI_SOUND_NAME                   00010000 MCI_ANIM_WINDOW_HWND
00000100 MCI_SAVE_FILE                    00010000 MCI_ANIM_RECT
00000100 MCI_LOAD_FILE                    00010000 MCI_OVLY_OPEN_WS
00000100 MCI_VD_ESCAPE_STRING             00010000 MCI_OVLY_INFO_TEXT
00000200 MCI_OPEN_ELEMENT                 00010000 MCI_OVLY_WINDOW_HWND
00000200 MCI_SEEK_TO_END                  00010000 MCI_OVLY_RECT
00000200 MCI_STATUS_START                 00020000 MCI_VD_PLAY_FAST
00000200 MCI_INFO_FILE                    00020000 MCI_VD_GETDEVCAPS_CAV
00000200 MCI_SYSINFO_OPEN                 00020000 MCI_VD_SPIN_DOWN
00000200 MCI_SET_DOOR_CLOSED              00020000 MCI_VD_STEP_REVERSE
00000200 MCI_BREAK_HWND                   00020000 MCI_WAVE_SET_CHANNELS
00000200 MCI_RECORD_OVERWRITE             00020000 MCI_SEQ_SET_PORT
00000400 MCI_OPEN_ALIAS                   00020000 MCI_ANIM_OPEN_PARENT
00000400 MCI_SYSINFO_NAME                 00020000 MCI_ANIM_PLAY_REVERSE
00000400 MCI_SET_TIME_FORMAT              00020000 MCI_ANIM_STEP_FRAMES
00000400 MCI_BREAK_OFF                    00020000 MCI_ANIM_REALIZE_BKGD
00000401 MCI_VD_MODE_PARK                 00020000 MCI_ANIM_PUT_SOURCE
00000402 MCI_VD_MEDIA_CLV                 00020000 MCI_ANIM_WHERE_SOURCE
00000403 MCI_VD_MEDIA_CAV                 00020000 MCI_ANIM_UPDATE_HDC
00000404 MCI_VD_MEDIA_OTHER               00020000 MCI_OVLY_OPEN_PARENT
000004C0 MCI_SEQ_DIV_PPQN                 00020000 MCI_OVLY_PUT_SOURCE
000004C1 MCI_SEQ_DIV_SMPTE_24             00020000 MCI_OVLY_WHERE_SOURCE
000004C2 MCI_SEQ_DIV_SMPTE_25             00040000 MCI_VD_PLAY_SPEED
000004C3 MCI_SEQ_DIV_SMPTE_30DROP         00040000 MCI_WAVE_SET_SAMPLESPERSEC
000004C4 MCI_SEQ_DIV_SMPTE_30             00040000 MCI_SEQ_SET_SLAVE
00000800 MCI_OPEN_ELEMENT_ID              00040000 MCI_ANIM_OPEN_NOSTATIC
00000800 MCI_SYSINFO_INSTALLNAME          00040000 MCI_ANIM_PLAY_FAST
00000800 MCI_SET_AUDIO                    00040000 MCI_ANIM_WINDOW_STATE
00001000 MCI_OPEN_TYPE_ID                 00040000 MCI_ANIM_PUT_DESTINATION
00001000 MCI_SET_VIDEO                    00040000 MCI_ANIM_WHERE_DESTINATION
00002000 MCI_OPEN_TYPE                    00040000 MCI_OVLY_WINDOW_STATE
00002000 MCI_SET_ON                       00040000 MCI_OVLY_PUT_DESTINATION
00004000 MCI_SET_OFF                      00040000 MCI_OVLY_WHERE_DESTINATION
00004001 MCI_VD_FORMAT_TRACK              00080000 MCI_VD_PLAY_SCAN
00004001 MCI_WAVE_STATUS_FORMATTAG        00080000 MCI_WAVE_SET_AVGBYTESPERSEC
00004001 MCI_WAVE_GETDEVCAPS_INPUTS       00080000 MCI_SEQ_SET_MASTER
00004001 MCI_SEQ_FORMAT_SONGPTR           00080000 MCI_ANIM_PLAY_SLOW
00004001 MCI_ANIM_STATUS_SPEED            00080000 MCI_ANIM_WINDOW_TEXT
00004001 MCI_ANIM_GETDEVCAPS_CAN_REVERSE  00080000 MCI_OVLY_WINDOW_TEXT
00004001 MCI_OVLY_STATUS_HWND             00080000 MCI_OVLY_PUT_FRAME
00004001 MCI_OVLY_GETDEVCAPS_CAN_STRETCH  00080000 MCI_OVLY_WHERE_FRAME
00004002 MCI_VD_STATUS_SPEED              00100000 MCI_VD_PLAY_SLOW
00004002 MCI_VD_GETDEVCAPS_CAN_REVERSE    00100000 MCI_WAVE_SET_BLOCKALIGN
00004002 MCI_WAVE_STATUS_CHANNELS         00100000 MCI_ANIM_PLAY_SCAN
00004002 MCI_WAVE_GETDEVCAPS_OUTPUTS      00100000 MCI_ANIM_WINDOW_ENABLE_STRETCH
00004002 MCI_SEQ_FILE                     00100000 MCI_OVLY_WINDOW_ENABLE_STRETCH
00004002 MCI_SEQ_STATUS_TEMPO             00100000 MCI_OVLY_PUT_VIDEO
00004002 MCI_ANIM_STATUS_FORWARD          00100000 MCI_OVLY_WHERE_VIDEO
00004002 MCI_ANIM_GETDEVCAPS_FAST_RATE    00200000 MCI_WAVE_SET_BITSPERSAMPLE
00004002 MCI_OVLY_STATUS_STRETCH          00200000 MCI_ANIM_WINDOW_DISABLE_STRETCH
00004002 MCI_OVLY_GETDEVCAPS_CAN_FREEZE   00200000 MCI_OVLY_WINDOW_DISABLE_STRETCH
00004003 MCI_VD_STATUS_FORWARD            00400000 MCI_WAVE_INPUT
00004003 MCI_VD_GETDEVCAPS_FAST_RATE      00800000 MCI_WAVE_OUTPUT
00004003 MCI_WAVE_STATUS_SAMPLESPERSEC    01000000 MCI_SEQ_SET_OFFSET
00004003 MCI_SEQ_MIDI                     04000000 MCI_WAVE_SET_ANYINPUT
00004003 MCI_SEQ_STATUS_PORT              08000000 MCI_WAVE_SET_ANYOUTPUT
00004003 MCI_ANIM_STATUS_HWND
```

## 7. Sources and confidence

- Structure offsets were computed by a compiler from the declarations of the Windows 3.1 headers with 16-bit types and one-byte packing. The near pointers of OUTLINETEXTMETRIC (2 bytes each) were set by hand and agree with the assembler layout used by GDI.
- Constants were evaluated from the same headers. The names in "Loader and resource encodings" are MacWin3's own.
- Resource layouts were tested with a parser on the binaries of the reference tree and the local test builds, without duplicate files: 33 menus, 451 dialogs, 24 accelerator tables, 744 string blocks, 465 icon and 24 cursor images, 257 group directories and 154 bitmaps. All of them parsed. 16 bitmaps (SOL) and one icon had 20 to 440 bytes left over behind the content, the rest only alignment padding. The 220 FNT 2.0 raster files in the tree (some are duplicates) matched the header, glyph table and glyph size rules. So did all 131 raster fonts inside the .FON files of the local test build. Their font directories repeat the first 113 header bytes and the face name exactly. The vector format was checked by decoding one glyph of MODERN, ROMAN and SCRIPT, the .FOT format by dumping two files.
- Message packings come from the public message crackers and were compared with how USER sends the messages; the DDE packings were compared with the DDEML and OLE libraries.

Not verified against real data, because no sample was found: FNT 3.0 fonts (the layout is taken from the GDI sources), fixed-pitch and wide vector fonts (same), Windows 2.x icons and menus, the Aldus placeable header (general knowledge). Result values and remarks in the message table that go beyond the packing are partly from general knowledge of the SDK.
