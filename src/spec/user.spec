# USER - windows, messages, menus, dialogs, clipboard, resources.
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    MESSAGEBOX                  pascal   sword word str str word
2    OLDEXITWINDOWS              pascal   void                               # undocumented; ends the calling program
3    ENABLEOEMLAYER              pascal   void                               # undocumented
4    DISABLEOEMLAYER             pascal   void                               # undocumented
5    INITAPP                     pascal   word  word                         # start-up code; hInstance; returns non-zero on success
6    POSTQUITMESSAGE             pascal   void  sword
7    EXITWINDOWS                 pascal   word  long word
8    WEP                         pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
10   SETTIMER                    pascal   word  word word word segptr
11   BEAR11                      pascal   word  word word word segptr        # undocumented; internal name SETSYSTEMTIMER; as SetTimer, for system use
12   KILLTIMER                   pascal   word  word word
13   GETTICKCOUNT                pascal   long
14   GETTIMERRESOLUTION          pascal   long
15   GETCURRENTTIME              pascal   long
16   CLIPCURSOR                  pascal   void  segptr
17   GETCURSORPOS                pascal   void  segptr
18   SETCAPTURE                  pascal   word  word
19   RELEASECAPTURE              pascal   void
20   SETDOUBLECLICKTIME          pascal   void  word
21   GETDOUBLECLICKTIME          pascal   word
22   SETFOCUS                    pascal   word  word
23   GETFOCUS                    pascal   word
24   REMOVEPROP                  pascal   word  word str                     # string arg may be an integer atom (selector 0)
25   GETPROP                     pascal   word  word str                     # string arg may be an integer atom (selector 0)
26   SETPROP                     pascal   word  word str word                # string arg may be an integer atom (selector 0)
27   ENUMPROPS                   pascal   sword word segptr
28   CLIENTTOSCREEN              pascal   void  word segptr
29   SCREENTOCLIENT              pascal   void  word segptr
30   WINDOWFROMPOINT             pascal   word  long
31   ISICONIC                    pascal   word  word
32   GETWINDOWRECT               pascal   void  word segptr
33   GETCLIENTRECT               pascal   void  word segptr
34   ENABLEWINDOW                pascal   word  word word
35   ISWINDOWENABLED             pascal   word  word
36   GETWINDOWTEXT               pascal   sword word segptr sword
37   SETWINDOWTEXT               pascal   void  word str
38   GETWINDOWTEXTLENGTH         pascal   sword word
39   BEGINPAINT                  pascal   word  word segptr
40   ENDPAINT                    pascal   void  word segptr
41   CREATEWINDOW                pascal   word  str str long sword sword sword sword word word word segptr # class name may be an atom (selector 0)
42   SHOWWINDOW                  pascal   word  word sword
43   CLOSEWINDOW                 pascal   void  word
44   OPENICON                    pascal   word  word
45   BRINGWINDOWTOTOP            pascal   word  word
46   GETPARENT                   pascal   word  word
47   ISWINDOW                    pascal   word  word
48   ISCHILD                     pascal   word  word word
49   ISWINDOWVISIBLE             pascal   word  word
50   FINDWINDOW                  pascal   word  str str                      # class name may be an atom (selector 0)
51   BEAR51                      pascal   word  word                         # undocumented; internal name ISTWOBYTECHARPREFIX
52   ANYPOPUP                    pascal   word
53   DESTROYWINDOW               pascal   word  word
54   ENUMWINDOWS                 pascal   word  segptr long
55   ENUMCHILDWINDOWS            pascal   word  word segptr long
56   MOVEWINDOW                  pascal   word  word sword sword sword sword word
57   REGISTERCLASS               pascal   word  segptr
58   GETCLASSNAME                pascal   sword word segptr sword
59   SETACTIVEWINDOW             pascal   word  word
60   GETACTIVEWINDOW             pascal   word
61   SCROLLWINDOW                pascal   void  word sword sword segptr segptr
62   SETSCROLLPOS                pascal   sword word sword sword word
63   GETSCROLLPOS                pascal   sword word sword
64   SETSCROLLRANGE              pascal   void  word sword sword sword word
65   GETSCROLLRANGE              pascal   void  word sword segptr segptr
66   GETDC                       pascal   word  word
67   GETWINDOWDC                 pascal   word  word
68   RELEASEDC                   pascal   sword word word
69   SETCURSOR                   pascal   word  word
70   SETCURSORPOS                pascal   void  sword sword
71   SHOWCURSOR                  pascal   sword word
72   SETRECT                     pascal   void  segptr sword sword sword sword
73   SETRECTEMPTY                pascal   void  segptr
74   COPYRECT                    pascal   void  segptr segptr
75   ISRECTEMPTY                 pascal   word  segptr
76   PTINRECT                    pascal   word  segptr long
77   OFFSETRECT                  pascal   void  segptr sword sword
78   INFLATERECT                 pascal   void  segptr sword sword
79   INTERSECTRECT               pascal   word  segptr segptr segptr
80   UNIONRECT                   pascal   word  segptr segptr segptr
81   FILLRECT                    pascal   sword word segptr word
82   INVERTRECT                  pascal   void  word segptr
83   FRAMERECT                   pascal   sword word segptr word
84   DRAWICON                    pascal   word  word sword sword word
85   DRAWTEXT                    pascal   sword word segptr sword segptr word
86   BEAR86                      pascal   long                               # undocumented; internal name ICONSIZE; AX=width, DX=height
87   DIALOGBOX                   pascal   sword word str word segptr         # name arg may be an integer resource id (selector 0)
88   ENDDIALOG                   pascal   void  word sword
89   CREATEDIALOG                pascal   word  word str word segptr         # name arg may be an integer resource id (selector 0)
90   ISDIALOGMESSAGE             pascal   word  word segptr
91   GETDLGITEM                  pascal   word  word sword
92   SETDLGITEMTEXT              pascal   void  word sword str
93   GETDLGITEMTEXT              pascal   sword word sword segptr sword
94   SETDLGITEMINT               pascal   void  word sword word word
95   GETDLGITEMINT               pascal   word  word sword segptr word
96   CHECKRADIOBUTTON            pascal   void  word sword sword sword
97   CHECKDLGBUTTON              pascal   void  word sword word
98   ISDLGBUTTONCHECKED          pascal   word  word sword
99   DLGDIRSELECT                pascal   word  word segptr sword
100  DLGDIRLIST                  pascal   sword word str sword sword word
101  SENDDLGITEMMESSAGE          pascal   long  word sword word word long
102  ADJUSTWINDOWRECT            pascal   void  segptr long word
103  MAPDIALOGRECT               pascal   void  word segptr
104  MESSAGEBEEP                 pascal   void  word
105  FLASHWINDOW                 pascal   word  word word
106  GETKEYSTATE                 pascal   sword sword
107  DEFWINDOWPROC               pascal   long  word word word long
108  GETMESSAGE                  pascal   word  segptr word word word
109  PEEKMESSAGE                 pascal   word  segptr word word word word
110  POSTMESSAGE                 pascal   word  word word word long
111  SENDMESSAGE                 pascal   long  word word word long
112  WAITMESSAGE                 pascal   void
113  TRANSLATEMESSAGE            pascal   word  segptr
114  DISPATCHMESSAGE             pascal   long  segptr
115  REPLYMESSAGE                pascal   void  long
116  POSTAPPMESSAGE              pascal   word  word word word long
118  REGISTERWINDOWMESSAGE       pascal   word  str
119  GETMESSAGEPOS               pascal   long
120  GETMESSAGETIME              pascal   long
121  SETWINDOWSHOOK              pascal   long  sword segptr
122  CALLWINDOWPROC              pascal   long  segptr word word word long
123  CALLMSGFILTER               pascal   word  segptr sword
124  UPDATEWINDOW                pascal   void  word
125  INVALIDATERECT              pascal   void  word segptr word
126  INVALIDATERGN               pascal   void  word word word
127  VALIDATERECT                pascal   void  word segptr
128  VALIDATERGN                 pascal   void  word word
129  GETCLASSWORD                pascal   word  word sword
130  SETCLASSWORD                pascal   word  word sword word
131  GETCLASSLONG                pascal   long  word sword
132  SETCLASSLONG                pascal   long  word sword long
133  GETWINDOWWORD               pascal   word  word sword
134  SETWINDOWWORD               pascal   word  word sword word
135  GETWINDOWLONG               pascal   long  word sword
136  SETWINDOWLONG               pascal   long  word sword long
137  OPENCLIPBOARD               pascal   word  word
138  CLOSECLIPBOARD              pascal   word
139  EMPTYCLIPBOARD              pascal   word
140  GETCLIPBOARDOWNER           pascal   word
141  SETCLIPBOARDDATA            pascal   word  word word
142  GETCLIPBOARDDATA            pascal   word  word
143  COUNTCLIPBOARDFORMATS       pascal   sword
144  ENUMCLIPBOARDFORMATS        pascal   word  word
145  REGISTERCLIPBOARDFORMAT     pascal   word  str
146  GETCLIPBOARDFORMATNAME      pascal   sword word segptr sword
147  SETCLIPBOARDVIEWER          pascal   word  word
148  GETCLIPBOARDVIEWER          pascal   word
149  CHANGECLIPBOARDCHAIN        pascal   word  word word
150  LOADMENU                    pascal   word  word str                     # name arg may be an integer resource id (selector 0)
151  CREATEMENU                  pascal   word
152  DESTROYMENU                 pascal   word  word
153  CHANGEMENU                  pascal   word  word word segptr word word
154  CHECKMENUITEM               pascal   word  word word word
155  ENABLEMENUITEM              pascal   word  word word word
156  GETSYSTEMMENU               pascal   word  word word
157  GETMENU                     pascal   word  word
158  SETMENU                     pascal   word  word word
159  GETSUBMENU                  pascal   word  word sword
160  DRAWMENUBAR                 pascal   void  word
161  GETMENUSTRING               pascal   sword word word segptr sword word
162  HILITEMENUITEM              pascal   word  word word word word
163  CREATECARET                 pascal   void  word word sword sword
164  DESTROYCARET                pascal   void
165  SETCARETPOS                 pascal   void  sword sword
166  HIDECARET                   pascal   void  word
167  SHOWCARET                   pascal   void  word
168  SETCARETBLINKTIME           pascal   void  word
169  GETCARETBLINKTIME           pascal   word
170  ARRANGEICONICWINDOWS        pascal   word  word
171  WINHELP                     pascal   word  word str word long
172  SWITCHTOTHISWINDOW          pascal   void  word word                    # undocumented
173  LOADCURSOR                  pascal   word  word str                     # name arg may be an integer resource id (selector 0)
174  LOADICON                    pascal   word  word str                     # name arg may be an integer resource id (selector 0)
175  LOADBITMAP                  pascal   word  word str                     # name arg may be an integer resource id (selector 0)
176  LOADSTRING                  pascal   sword word word segptr sword
177  LOADACCELERATORS            pascal   word  word str                     # name arg may be an integer resource id (selector 0)
178  TRANSLATEACCELERATOR        pascal   sword word word segptr
179  GETSYSTEMMETRICS            pascal   sword sword
180  GETSYSCOLOR                 pascal   long  sword
181  SETSYSCOLORS                pascal   void  sword segptr segptr
182  BEAR182                     pascal   word  word word                    # undocumented; internal name KILLSYSTEMTIMER; as KillTimer
183  GETCARETPOS                 pascal   void  segptr
184  QUERYSENDMESSAGE            pascal   word  word word word segptr
185  GRAYSTRING                  pascal   word  word word segptr long sword sword sword sword sword
186  SWAPMOUSEBUTTON             pascal   word  word
187  ENDMENU                     pascal   void                               # undocumented
188  SETSYSMODALWINDOW           pascal   word  word
189  GETSYSMODALWINDOW           pascal   word
190  GETUPDATERECT               pascal   word  word segptr word
191  CHILDWINDOWFROMPOINT        pascal   word  word long
192  INSENDMESSAGE               pascal   word
193  ISCLIPBOARDFORMATAVAILABLE  pascal   word  word
194  DLGDIRSELECTCOMBOBOX        pascal   word  word segptr sword
195  DLGDIRLISTCOMBOBOX          pascal   sword word str sword sword word
196  TABBEDTEXTOUT               pascal   long  word sword sword segptr sword sword segptr sword
197  GETTABBEDTEXTEXTENT         pascal   long  word segptr sword sword segptr
198  CASCADECHILDWINDOWS         pascal   word  word word                    # undocumented
199  TILECHILDWINDOWS            pascal   word  word word                    # undocumented
200  OPENCOMM                    pascal   sword str word word
201  SETCOMMSTATE                pascal   sword segptr
202  GETCOMMSTATE                pascal   sword sword segptr
203  GETCOMMERROR                pascal   sword sword segptr
204  READCOMM                    pascal   sword sword segptr sword
205  WRITECOMM                   pascal   sword sword segptr sword
206  TRANSMITCOMMCHAR            pascal   sword sword word
207  CLOSECOMM                   pascal   sword sword
208  SETCOMMEVENTMASK            pascal   long  sword word
209  GETCOMMEVENTMASK            pascal   word  sword sword
210  SETCOMMBREAK                pascal   sword sword
211  CLEARCOMMBREAK              pascal   sword sword
212  UNGETCOMMCHAR               pascal   sword sword word
213  BUILDCOMMDCB                pascal   sword str segptr
214  ESCAPECOMMFUNCTION          pascal   long  sword sword
215  FLUSHCOMM                   pascal   sword sword sword
216  USERSEEUSERDO               pascal   long  word word long               # undocumented
217  LOOKUPMENUHANDLE            pascal   word  word word                    # undocumented; menu, item identifier
218  DIALOGBOXINDIRECT           pascal   sword word word word segptr
219  CREATEDIALOGINDIRECT        pascal   word  word segptr word segptr
220  LOADMENUINDIRECT            pascal   word  segptr
221  SCROLLDC                    pascal   word  word sword sword segptr segptr word segptr
222  GETKEYBOARDSTATE            pascal   void  segptr
223  SETKEYBOARDSTATE            pascal   void  segptr
224  GETWINDOWTASK               pascal   word  word
225  ENUMTASKWINDOWS             pascal   word  word segptr long
226  LOCKINPUT                   pascal   word  word word word
227  GETNEXTDLGGROUPITEM         pascal   word  word word word
228  GETNEXTDLGTABITEM           pascal   word  word word word
229  GETTOPWINDOW                pascal   word  word
230  GETNEXTWINDOW               pascal   word  word word
231  GETSYSTEMDEBUGSTATE         pascal   long
232  SETWINDOWPOS                pascal   word  word word sword sword sword sword word
233  SETPARENT                   pascal   word  word word
234  UNHOOKWINDOWSHOOK           pascal   word  sword segptr
235  DEFHOOKPROC                 pascal   long  sword word long segptr
236  GETCAPTURE                  pascal   word
237  GETUPDATERGN                pascal   sword word word word
238  EXCLUDEUPDATERGN            pascal   sword word word
239  DIALOGBOXPARAM              pascal   sword word str word segptr long    # name arg may be an integer resource id (selector 0)
240  DIALOGBOXINDIRECTPARAM      pascal   sword word word word segptr long
241  CREATEDIALOGPARAM           pascal   word  word str word segptr long    # name arg may be an integer resource id (selector 0)
242  CREATEDIALOGINDIRECTPARAM   pascal   word  word segptr word segptr long
243  GETDIALOGBASEUNITS          pascal   long
244  EQUALRECT                   pascal   word  segptr segptr
245  ENABLECOMMNOTIFICATION      pascal   word  sword word sword sword
246  EXITWINDOWSEXEC             pascal   word  str str
247  GETCURSOR                   pascal   word
248  GETOPENCLIPBOARDWINDOW      pascal   word
249  GETASYNCKEYSTATE            pascal   sword sword
250  GETMENUSTATE                pascal   word  word word word
251  SENDDRIVERMESSAGE           pascal   long  word word long long
252  OPENDRIVER                  pascal   word  str str long
253  CLOSEDRIVER                 pascal   long  word long long
254  GETDRIVERMODULEHANDLE       pascal   word  word
255  DEFDRIVERPROC               pascal   long  long word word long long
256  GETDRIVERINFO               pascal   word  word segptr
257  GETNEXTDRIVER               pascal   word  word long
258  MAPWINDOWPOINTS             pascal   void  word word segptr word
259  BEGINDEFERWINDOWPOS         pascal   word  sword
260  DEFERWINDOWPOS              pascal   word  word word word sword sword sword sword word
261  ENDDEFERWINDOWPOS           pascal   word  word
262  GETWINDOW                   pascal   word  word word
263  GETMENUITEMCOUNT            pascal   sword word
264  GETMENUITEMID               pascal   word  word sword
265  SHOWOWNEDPOPUPS             pascal   void  word word
266  SETMESSAGEQUEUE             pascal   word  sword
267  SHOWSCROLLBAR               pascal   void  word sword word
268  GLOBALADDATOM               pascal   word  str                          # string arg may be an integer atom (selector 0)
269  GLOBALDELETEATOM            pascal   word  word
270  GLOBALFINDATOM              pascal   word  str                          # string arg may be an integer atom (selector 0)
271  GLOBALGETATOMNAME           pascal   word  word segptr sword
272  ISZOOMED                    pascal   word  word
273  CONTROLPANELINFO            pascal   void  word word segptr             # undocumented; superseded by SystemParametersInfo
274  GETNEXTQUEUEWINDOW          pascal   word  word sword                   # undocumented
275  REPAINTSCREEN               pascal   void                               # undocumented
276  LOCKMYTASK                  pascal   void  word                         # undocumented
277  GETDLGCTRLID                pascal   sword word
278  GETDESKTOPHWND              pascal   word                               # undocumented; same as GetDesktopWindow
279  OLDSETDESKPATTERN           pascal   word                               # undocumented; obsolete 3.0 call; applies the configured pattern
280  SETSYSTEMMENU               pascal   word  word word                    # undocumented
282  SELECTPALETTE               pascal   word  word word word
283  REALIZEPALETTE              pascal   word  word
284  GETFREESYSTEMRESOURCES      pascal   word  word
285  BEAR285                     pascal   void  long                         # undocumented; internal name OLDSETDESKWALLPAPER; obsolete, does nothing
286  GETDESKTOPWINDOW            pascal   word
287  GETLASTACTIVEPOPUP          pascal   word  word
288  GETMESSAGEEXTRAINFO         pascal   long
289  KEYBD_EVENT                 register void                               # undocumented; AL=virtual key, AH=0x80 on release, BL=scan code, BH bit 0=extended key, DI:SI=extra information; preserves all registers
290  REDRAWWINDOW                pascal   word  word segptr word word
291  SETWINDOWSHOOKEX            pascal   long  sword segptr word word
292  UNHOOKWINDOWSHOOKEX         pascal   word  long
293  CALLNEXTHOOKEX              pascal   long  long sword word long
294  LOCKWINDOWUPDATE            pascal   word  word
299  MOUSE_EVENT                 register void                               # undocumented; AX=event flags (0x8000=absolute), BX=x, CX=y, DX=button count, DI:SI=extra information; may change all registers
301  BOZOSLIVEHERE               pascal   long  word word word long          # undocumented; edit control window procedure; expects AX=data segment
306  BEAR306                     pascal   long  word word word long          # undocumented; internal name MENUWINDOWPROC; menu window class procedure
308  DEFDLGPROC                  pascal   long  word word word long
309  GETCLIPCURSOR               pascal   void  segptr
314  SIGNALPROC                  pascal   word  word word word long          # undocumented
319  SCROLLWINDOWEX              pascal   sword word sword sword segptr segptr word segptr word
320  SYSERRORBOX                 pascal   sword str str word word word       # undocumented; returns the number of the chosen button (1 to 3), 0 on failure
321  SETEVENTHOOK                pascal   long  segptr                       # undocumented; returns the previous procedure
322  WINOLDAPPHACKOMATIC         pascal   long  long                         # undocumented
323  GETMESSAGE2                 pascal   word  segptr word word word word word # undocumented; message, window, first, last, remove flags, non-zero=wait
324  FILLWINDOW                  pascal   void  word word word word          # undocumented; parent, window, hdc, brush or control colour index
325  PAINTRECT                   pascal   void  word word word word segptr   # undocumented; parent, window, hdc, brush or control colour index, rectangle
326  GETCONTROLBRUSH             pascal   word  word word word               # undocumented; window, hdc, control colour index
331  ENABLEHARDWAREINPUT         pascal   word  word
332  USERYIELD                   pascal   void                               # undocumented
333  ISUSERIDLE                  pascal   word                               # undocumented
334  GETQUEUESTATUS              pascal   long  word
335  GETINPUTSTATE               pascal   word
336  LOADCURSORICONHANDLER       pascal   word  word word word               # undocumented; resource handler callback
337  GETMOUSEEVENTPROC           pascal   long                               # undocumented; address of MOUSE_EVENT
341  _FFFE_FARFRAME              register void                               # undocumented; not callable; marks stack frames for debuggers
343  GETFILEPORTNAME             pascal   sword segptr                       # undocumented
356  LOADDIBCURSORHANDLER        pascal   word  word word word               # undocumented; resource handler callback
357  LOADDIBICONHANDLER          pascal   word  word word word               # undocumented; resource handler callback
358  ISMENU                      pascal   word  word
359  GETDCEX                     pascal   word  word word long
362  DCHOOK                      pascal   word  word word long long          # undocumented; device context hook callback
368  COPYICON                    pascal   word  word word
369  COPYCURSOR                  pascal   word  word word
370  GETWINDOWPLACEMENT          pascal   word  word segptr
371  SETWINDOWPLACEMENT          pascal   word  word segptr
372  GETINTERNALICONHEADER       pascal   void  segptr segptr                # undocumented
373  SUBTRACTRECT                pascal   word  segptr segptr segptr
400  FINALUSERINIT               pascal   void                               # undocumented
402  GETPRIORITYCLIPBOARDFORMAT  pascal   sword segptr sword
403  UNREGISTERCLASS             pascal   word  str word                     # class name may be an atom (selector 0)
404  GETCLASSINFO                pascal   word  word str segptr              # class name may be an atom (selector 0)
406  CREATECURSOR                pascal   word  word sword sword sword sword segptr segptr
407  CREATEICON                  pascal   word  word sword sword word word segptr segptr
408  CREATECURSORICONINDIRECT    pascal   word  word segptr segptr segptr    # undocumented; instance, header, AND bits, XOR bits
410  INSERTMENU                  pascal   word  word word word word segptr
411  APPENDMENU                  pascal   word  word word word segptr
412  REMOVEMENU                  pascal   word  word word word
413  DELETEMENU                  pascal   word  word word word
414  MODIFYMENU                  pascal   word  word word word word segptr
415  CREATEPOPUPMENU             pascal   word
416  TRACKPOPUPMENU              pascal   word  word word sword sword sword word segptr
417  GETMENUCHECKMARKDIMENSIONS  pascal   long
418  SETMENUITEMBITMAPS          pascal   word  word word word word word
420  _WSPRINTF                   cdecl    sword segptr str                   # wsprintf; buffer, format, then variable arguments; %s takes a far pointer. Also imported as _wsprintf by name
421  WVSPRINTF                   pascal   sword segptr str segptr
422  DLGDIRSELECTEX              pascal   word  word segptr sword sword
423  DLGDIRSELECTCOMBOBOXEX      pascal   word  word segptr sword sword
430  LSTRCMP                     pascal   sword str str
431  ANSIUPPER                   pascal   long  segptr                       # arg may be a single character (selector 0)
432  ANSILOWER                   pascal   long  segptr                       # arg may be a single character (selector 0)
433  ISCHARALPHA                 pascal   word  word
434  ISCHARALPHANUMERIC          pascal   word  word
435  ISCHARUPPER                 pascal   word  word
436  ISCHARLOWER                 pascal   word  word
437  ANSIUPPERBUFF               pascal   word  segptr word
438  ANSILOWERBUFF               pascal   word  segptr word
445  DEFFRAMEPROC                pascal   long  word word word word long
447  DEFMDICHILDPROC             pascal   long  word word word long
451  TRANSLATEMDISYSACCEL        pascal   word  word segptr
452  CREATEWINDOWEX              pascal   word  long str str long sword sword sword sword word word word segptr # class name may be an atom (selector 0)
454  ADJUSTWINDOWRECTEX          pascal   void  segptr long word long
455  GETICONID                   pascal   word  word str                     # undocumented; resource type argument may be an integer (selector 0)
456  LOADICONHANDLER             pascal   word  word word                    # undocumented
457  DESTROYICON                 pascal   word  word
458  DESTROYCURSOR               pascal   word  word
459  DUMPICON                    pascal   long  segptr segptr segptr segptr  # undocumented
460  GETINTERNALWINDOWPOS        pascal   word  word segptr segptr           # undocumented
461  SETINTERNALWINDOWPOS        pascal   word  word word segptr segptr      # undocumented
462  CALCCHILDSCROLL             pascal   void  word word                    # undocumented; window, scroll bar flags
463  SCROLLCHILDREN              pascal   void  word word word long          # undocumented; window, message, wParam, lParam
464  DRAGOBJECT                  pascal   long  word word word long word     # undocumented; parent, source, format, data, cursor
465  DRAGDETECT                  pascal   word  word long                    # undocumented; window, point by value
466  DRAWFOCUSRECT               pascal   void  word segptr
470  STRINGFUNC                  register long                               # undocumented; CX=1 AnsiNext, 2 AnsiPrev, 3 AnsiUpper, 4 AnsiLower; continues with the stack arguments of that function, which are popped as usual
471  LSTRCMPI                    pascal   sword str str
472  ANSINEXT                    pascal   long  str
473  ANSIPREV                    pascal   long  str str
480  GETUSERLOCALOBJTYPE         pascal   word  word                         # undocumented
481  HARDWARE_EVENT              register void                               # undocumented; AX=message, DX:CX=lParam, DI:SI=extra information
482  ENABLESCROLLBAR             pascal   word  word sword word
483  SYSTEMPARAMETERSINFO        pascal   word  word word segptr word
484  __GP                        variable long                               # undocumented; table of protected code ranges and their fault handlers
499  WNETERRORTEXT               pascal   word  word segptr word             # undocumented; error code, buffer, size
501  WNETOPENJOB                 pascal   word  str str word segptr          # undocumented; forwarded to the network driver
502  WNETCLOSEJOB                pascal   word  word segptr segptr           # undocumented; forwarded to the network driver
503  WNETABORTJOB                pascal   word  str word                     # undocumented; forwarded to the network driver
504  WNETHOLDJOB                 pascal   word  str word                     # undocumented; forwarded to the network driver
505  WNETRELEASEJOB              pascal   word  str word                     # undocumented; forwarded to the network driver
506  WNETCANCELJOB               pascal   word  str word                     # undocumented; forwarded to the network driver
507  WNETSETJOBCOPIES            pascal   word  str word word                # undocumented; forwarded to the network driver
508  WNETWATCHQUEUE              pascal   word  word str str word            # undocumented; forwarded to the network driver
509  WNETUNWATCHQUEUE            pascal   word  str                          # undocumented; forwarded to the network driver
510  WNETLOCKQUEUEDATA           pascal   word  str str segptr               # undocumented; forwarded to the network driver
511  WNETUNLOCKQUEUEDATA         pascal   word  str                          # undocumented; forwarded to the network driver
512  WNETGETCONNECTION           pascal   word  str segptr segptr
513  WNETGETCAPS                 pascal   word  word                         # undocumented; forwarded to the network driver
514  WNETDEVICEMODE              pascal   word  word                         # undocumented; forwarded to the network driver
515  WNETBROWSEDIALOG            pascal   word  word word segptr             # undocumented; the stub used without a network pops 12; forwarded to the network driver
516  WNETGETUSER                 pascal   word  segptr segptr                # undocumented; forwarded to the network driver
517  WNETADDCONNECTION           pascal   word  str str str
518  WNETCANCELCONNECTION        pascal   word  str word
519  WNETGETERROR                pascal   word  segptr                       # undocumented; forwarded to the network driver
520  WNETGETERRORTEXT            pascal   word  word segptr segptr           # undocumented; forwarded to the network driver
521  WNETENABLE                  pascal   word                               # undocumented; forwarded to the network driver
522  WNETDISABLE                 pascal   word                               # undocumented; forwarded to the network driver
523  WNETRESTORECONNECTION       pascal   word  word str                     # undocumented; forwarded to the network driver
524  WNETWRITEJOB                pascal   word  word segptr segptr           # undocumented; forwarded to the network driver
525  WNETCONNECTDIALOG           pascal   word  word word                    # undocumented; forwarded to the network driver
526  WNETDISCONNECTDIALOG        pascal   word  word word                    # undocumented; forwarded to the network driver
527  WNETCONNECTIONDIALOG        pascal   word  word word                    # undocumented; forwarded to the network driver
528  WNETVIEWQUEUEDIALOG         pascal   word  word str                     # undocumented; forwarded to the network driver
529  WNETPROPERTYDIALOG          pascal   word  word word word str word      # undocumented; the stub used without a network pops 8; forwarded to the network driver
530  WNETGETDIRECTORYTYPE        pascal   word  str segptr                   # undocumented; forwarded to the network driver
531  WNETDIRECTORYNOTIFY         pascal   word  word str word                # undocumented; forwarded to the network driver
532  WNETGETPROPERTYTEXT         pascal   word  word word str segptr word word # undocumented; the stub used without a network pops 8; forwarded to the network driver
