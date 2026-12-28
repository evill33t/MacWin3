# GDI - device contexts, drawing, fonts, bitmaps, regions, metafiles, printing.
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    SETBKCOLOR                   pascal   long  word long
2    SETBKMODE                    pascal   sword word sword
3    SETMAPMODE                   pascal   sword word sword
4    SETROP2                      pascal   sword word sword
5    SETRELABS                    pascal   sword word sword                   # undocumented
6    SETPOLYFILLMODE              pascal   sword word sword
7    SETSTRETCHBLTMODE            pascal   sword word sword
8    SETTEXTCHARACTEREXTRA        pascal   sword word sword
9    SETTEXTCOLOR                 pascal   long  word long
10   SETTEXTJUSTIFICATION         pascal   sword word sword sword
11   SETWINDOWORG                 pascal   long  word sword sword
12   SETWINDOWEXT                 pascal   long  word sword sword
13   SETVIEWPORTORG               pascal   long  word sword sword
14   SETVIEWPORTEXT               pascal   long  word sword sword
15   OFFSETWINDOWORG              pascal   long  word sword sword
16   SCALEWINDOWEXT               pascal   long  word sword sword sword sword
17   OFFSETVIEWPORTORG            pascal   long  word sword sword
18   SCALEVIEWPORTEXT             pascal   long  word sword sword sword sword
19   LINETO                       pascal   word  word sword sword
20   MOVETO                       pascal   long  word sword sword
21   EXCLUDECLIPRECT              pascal   sword word sword sword sword sword
22   INTERSECTCLIPRECT            pascal   sword word sword sword sword sword
23   ARC                          pascal   word  word sword sword sword sword sword sword sword sword
24   ELLIPSE                      pascal   word  word sword sword sword sword
25   FLOODFILL                    pascal   word  word sword sword long
26   PIE                          pascal   word  word sword sword sword sword sword sword sword sword
27   RECTANGLE                    pascal   word  word sword sword sword sword
28   ROUNDRECT                    pascal   word  word sword sword sword sword sword sword
29   PATBLT                       pascal   word  word sword sword sword sword long
30   SAVEDC                       pascal   sword word
31   SETPIXEL                     pascal   long  word sword sword long
32   OFFSETCLIPRGN                pascal   sword word sword sword
33   TEXTOUT                      pascal   word  word sword sword segptr sword
34   BITBLT                       pascal   word  word sword sword sword sword word sword sword long
35   STRETCHBLT                   pascal   word  word sword sword sword sword word sword sword sword sword long
36   POLYGON                      pascal   word  word segptr sword
37   POLYLINE                     pascal   word  word segptr sword
38   ESCAPE                       pascal   sword word sword sword segptr segptr
39   RESTOREDC                    pascal   word  word sword
40   FILLRGN                      pascal   word  word word word
41   FRAMERGN                     pascal   word  word word word sword sword
42   INVERTRGN                    pascal   word  word word
43   PAINTRGN                     pascal   word  word word
44   SELECTCLIPRGN                pascal   sword word word
45   SELECTOBJECT                 pascal   word  word word
46   __GP                         variable long                               # undocumented; table of protected code ranges and their fault handlers
47   COMBINERGN                   pascal   sword word word word sword
48   CREATEBITMAP                 pascal   word  sword sword word word segptr
49   CREATEBITMAPINDIRECT         pascal   word  segptr
50   CREATEBRUSHINDIRECT          pascal   word  segptr
51   CREATECOMPATIBLEBITMAP       pascal   word  word sword sword
52   CREATECOMPATIBLEDC           pascal   word  word
53   CREATEDC                     pascal   word  str str str segptr
54   CREATEELLIPTICRGN            pascal   word  sword sword sword sword
55   CREATEELLIPTICRGNINDIRECT    pascal   word  segptr
56   CREATEFONT                   pascal   word  sword sword sword sword sword word word word word word word word word str
57   CREATEFONTINDIRECT           pascal   word  segptr
58   CREATEHATCHBRUSH             pascal   word  sword long
59   WEP                          pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
60   CREATEPATTERNBRUSH           pascal   word  word
61   CREATEPEN                    pascal   word  sword sword long
62   CREATEPENINDIRECT            pascal   word  segptr
63   CREATEPOLYGONRGN             pascal   word  segptr sword sword
64   CREATERECTRGN                pascal   word  sword sword sword sword
65   CREATERECTRGNINDIRECT        pascal   word  segptr
66   CREATESOLIDBRUSH             pascal   word  long
67   DPTOLP                       pascal   word  word segptr sword
68   DELETEDC                     pascal   word  word
69   DELETEOBJECT                 pascal   word  word
70   ENUMFONTS                    pascal   sword word str segptr long
71   ENUMOBJECTS                  pascal   sword word sword segptr long
72   EQUALRGN                     pascal   word  word word
73   EXCLUDEVISRECT               pascal   sword word sword sword sword sword # undocumented
74   GETBITMAPBITS                pascal   long  word long segptr
75   GETBKCOLOR                   pascal   long  word
76   GETBKMODE                    pascal   sword word
77   GETCLIPBOX                   pascal   sword word segptr
78   GETCURRENTPOSITION           pascal   long  word
79   GETDCORG                     pascal   long  word
80   GETDEVICECAPS                pascal   sword word sword
81   GETMAPMODE                   pascal   sword word
82   GETOBJECT                    pascal   sword word sword segptr
83   GETPIXEL                     pascal   long  word sword sword
84   GETPOLYFILLMODE              pascal   sword word
85   GETROP2                      pascal   sword word
86   GETRELABS                    pascal   sword word                         # undocumented
87   GETSTOCKOBJECT               pascal   word  sword
88   GETSTRETCHBLTMODE            pascal   sword word
89   GETTEXTCHARACTEREXTRA        pascal   sword word
90   GETTEXTCOLOR                 pascal   long  word
91   GETTEXTEXTENT                pascal   long  word segptr sword
92   GETTEXTFACE                  pascal   sword word sword segptr
93   GETTEXTMETRICS               pascal   word  word segptr
94   GETVIEWPORTEXT               pascal   long  word
95   GETVIEWPORTORG               pascal   long  word
96   GETWINDOWEXT                 pascal   long  word
97   GETWINDOWORG                 pascal   long  word
98   INTERSECTVISRECT             pascal   sword word sword sword sword sword # undocumented
99   LPTODP                       pascal   word  word segptr sword
100  LINEDDA                      pascal   void  sword sword sword sword segptr long
101  OFFSETRGN                    pascal   sword word sword sword
102  OFFSETVISRGN                 pascal   sword word sword sword             # undocumented
103  PTVISIBLE                    pascal   word  word sword sword
104  RECTVISIBLE                  pascal   word  word segptr
105  SELECTVISRGN                 pascal   sword word word                    # undocumented
106  SETBITMAPBITS                pascal   long  word long segptr
117  SETDCORG                     pascal   long  word sword sword             # undocumented
119  ADDFONTRESOURCE              pascal   sword str                          # arg may be MAKELP(0,hModule)
121  DEATH                        pascal   word  word                         # undocumented; screen DC; switches the display to text mode
122  RESURRECTION                 pascal   word  word segptr segptr segptr    # undocumented; screen DC; back to graphics mode
123  PLAYMETAFILE                 pascal   word  word word
124  GETMETAFILE                  pascal   word  str
125  CREATEMETAFILE               pascal   word  str
126  CLOSEMETAFILE                pascal   word  word
127  DELETEMETAFILE               pascal   word  word
128  MULDIV                       pascal   sword sword sword sword
129  SAVEVISRGN                   pascal   sword word                         # undocumented
130  RESTOREVISRGN                pascal   sword word                         # undocumented
131  INQUIREVISRGN                pascal   word  word                         # undocumented; returns the live region, do not delete
132  SETENVIRONMENT               pascal   sword str segptr word
133  GETENVIRONMENT               pascal   sword str segptr word
134  GETRGNBOX                    pascal   sword word segptr
135  SCANLR                       pascal   sword word sword sword long word   # undocumented; hdc, x, y, colour, style
136  REMOVEFONTRESOURCE           pascal   word  str                          # arg may be MAKELP(0,hModule)
148  SETBRUSHORG                  pascal   long  word sword sword
149  GETBRUSHORG                  pascal   long  word
150  UNREALIZEOBJECT              pascal   word  word
151  COPYMETAFILE                 pascal   word  word str
153  CREATEIC                     pascal   word  str str str segptr
154  GETNEARESTCOLOR              pascal   long  word long
155  QUERYABORT                   pascal   word  word sword
156  CREATEDISCARDABLEBITMAP      pascal   word  word sword sword
159  GETMETAFILEBITS              pascal   word  word
160  SETMETAFILEBITS              pascal   word  word
161  PTINREGION                   pascal   word  word sword sword
162  GETBITMAPDIMENSION           pascal   long  word
163  SETBITMAPDIMENSION           pascal   long  word sword sword
169  ISDCDIRTY                    pascal   word  word segptr                  # undocumented
170  SETDCSTATUS                  pascal   word  word word segptr             # undocumented
172  SETRECTRGN                   pascal   void  word sword sword sword sword
173  GETCLIPRGN                   pascal   word  word                         # undocumented; returns the live region, do not delete
175  ENUMMETAFILE                 pascal   word  word word segptr long
176  PLAYMETAFILERECORD           pascal   void  word segptr segptr word
179  GETDCSTATE                   pascal   word  word                         # undocumented
180  SETDCSTATE                   pascal   word  word word                    # undocumented
181  RECTINREGION                 pascal   word  word segptr
190  SETDCHOOK                    pascal   word  word segptr long             # undocumented
191  GETDCHOOK                    pascal   long  word segptr                  # undocumented
192  SETHOOKFLAGS                 pascal   word  word word                    # undocumented
193  SETBOUNDSRECT                pascal   word  word segptr word
194  GETBOUNDSRECT                pascal   word  word segptr word
195  SELECTBITMAP                 pascal   word  word word                    # undocumented
196  SETMETAFILEBITSBETTER        pascal   word  word
201  DMBITBLT                     pascal   word  segptr sword sword segptr sword sword word word long segptr segptr # undocumented; device primitive, arguments as DISPLAY.BITBLT
202  DMCOLORINFO                  pascal   long  segptr long segptr           # undocumented; device primitive, arguments as DISPLAY.COLORINFO
206  DMENUMDFONTS                 pascal   word  segptr str segptr segptr     # undocumented; device primitive, arguments as DISPLAY.ENUMDFONTS
207  DMENUMOBJ                    pascal   word  segptr word segptr segptr    # undocumented; device primitive, arguments as DISPLAY.ENUMOBJ
208  DMOUTPUT                     pascal   word  segptr word word segptr segptr segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.OUTPUT
209  DMPIXEL                      pascal   long  segptr sword sword long segptr # undocumented; device primitive, arguments as DISPLAY.PIXEL
210  DMREALIZEOBJECT              pascal   word  segptr word segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.REALIZEOBJECT
211  DMSTRBLT                     pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.STRBLT
212  DMSCANLR                     pascal   word  segptr sword sword long word # undocumented; device primitive, arguments as DISPLAY.SCANLR
213  BRUTE                        register void                               # undocumented; CH=device primitive index, CL=stack words to pass on; the arguments of that primitive are on the stack and get popped
214  DMEXTTEXTOUT                 pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr segptr segptr word # undocumented; device primitive, arguments as DISPLAY.EXTTEXTOUT
215  DMGETCHARWIDTH               pascal   word  segptr segptr word word segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.GETCHARWIDTH
216  DMSTRETCHBLT                 pascal   word  segptr word word word word segptr word word word word long segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.STRETCHBLT
217  DMDIBBITS                    pascal   word  segptr word word word segptr segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.DEVICEBITMAPBITS
218  DMSTRETCHDIBITS              pascal   word  segptr word word word word word word word word word segptr segptr segptr long segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.STRETCHDIBITS
219  DMSETDIBTODEV                pascal   word  segptr word word word word segptr segptr segptr segptr segptr # undocumented; device primitive, arguments as DISPLAY.DIBSCREENBLT
220  DMTRANSPOSE                  pascal   void  segptr segptr word           # undocumented; source, destination, width in bytes
230  CREATEPQ                     pascal   word  sword                        # priority queue
231  MINPQ                        pascal   sword word
232  EXTRACTPQ                    pascal   sword word
233  INSERTPQ                     pascal   sword word sword sword
234  SIZEPQ                       pascal   sword word sword
235  DELETEPQ                     pascal   void  word
240  OPENJOB                      pascal   word  str str word                 # port, title, hdc
241  WRITESPOOL                   pascal   sword word segptr sword
242  WRITEDIALOG                  pascal   sword word segptr sword
243  CLOSEJOB                     pascal   sword word
244  DELETEJOB                    pascal   sword word sword
245  GETSPOOLJOB                  pascal   long  sword long                   # undocumented; print manager interface
246  STARTSPOOLPAGE               pascal   sword word
247  ENDSPOOLPAGE                 pascal   sword word
248  QUERYJOB                     pascal   word  word sword                   # undocumented
250  COPY                         pascal   void  segptr segptr word           # undocumented; destination, source, byte count
253  DELETESPOOLPAGE              pascal   sword word
254  SPOOLFILE                    pascal   word  str str str str
300  ENGINEENUMERATEFONT          pascal   word  str segptr segptr            # undocumented
301  ENGINEDELETEFONT             pascal   word  segptr                       # undocumented
302  ENGINEREALIZEFONT            pascal   word  segptr segptr segptr         # undocumented
303  ENGINEGETCHARWIDTH           pascal   word  segptr word word segptr      # undocumented
304  ENGINESETFONTCONTEXT         pascal   word  segptr word                  # undocumented
305  ENGINEGETGLYPHBMP            pascal   long  word segptr word word segptr long segptr # undocumented
306  ENGINEMAKEFONTDIR            pascal   long  word segptr str              # undocumented
307  GETCHARABCWIDTHS             pascal   word  word word word segptr
308  GETOUTLINETEXTMETRICS        pascal   word  word word segptr
309  GETGLYPHOUTLINE              pascal   long  word word word segptr long segptr segptr
310  CREATESCALABLEFONTRESOURCE   pascal   word  word str str str
311  GETFONTDATA                  pascal   long  word long long segptr long
312  CONVERTOUTLINEFONTFILE       pascal   long  str str str                  # undocumented
313  GETRASTERIZERCAPS            pascal   word  segptr sword
314  ENGINEEXTTEXTOUT             pascal   long  word segptr sword sword segptr segptr word segptr segptr segptr segptr segptr word # undocumented
330  ENUMFONTFAMILIES             pascal   sword word str segptr long
332  GETKERNINGPAIRS              pascal   sword word sword segptr
345  GETTEXTALIGN                 pascal   word  word
346  SETTEXTALIGN                 pascal   word  word word
348  CHORD                        pascal   word  word sword sword sword sword sword sword sword sword
349  SETMAPPERFLAGS               pascal   long  word long
350  GETCHARWIDTH                 pascal   word  word word word segptr
351  EXTTEXTOUT                   pascal   word  word sword sword word segptr segptr word segptr
352  GETPHYSICALFONTHANDLE        pascal   word  word                         # undocumented
353  GETASPECTRATIOFILTER         pascal   long  word
354  SHRINKGDIHEAP                pascal   void                               # undocumented
355  FTRAPPING0                   variable word                               # undocumented; divide fault trap state: 0xFFFF=not used, 0=idle, 1=active
360  CREATEPALETTE                pascal   word  segptr
361  GDISELECTPALETTE             pascal   word  word word word               # undocumented; hdc, palette, background flag; SelectPalette without the USER bookkeeping
362  GDIREALIZEPALETTE            pascal   long  word                         # undocumented; RealizePalette without the USER bookkeeping
363  GETPALETTEENTRIES            pascal   word  word word word segptr
364  SETPALETTEENTRIES            pascal   word  word word word segptr
365  REALIZEDEFAULTPALETTE        pascal   void  word                         # undocumented
366  UPDATECOLORS                 pascal   sword word
367  ANIMATEPALETTE               pascal   void  word word word segptr
368  RESIZEPALETTE                pascal   word  word word
370  GETNEARESTPALETTEINDEX       pascal   word  word long
372  EXTFLOODFILL                 pascal   word  word sword sword long word
373  SETSYSTEMPALETTEUSE          pascal   word  word word
374  GETSYSTEMPALETTEUSE          pascal   word  word
375  GETSYSTEMPALETTEENTRIES      pascal   word  word word word segptr
376  RESETDC                      pascal   word  word segptr
377  STARTDOC                     pascal   sword word segptr
378  ENDDOC                       pascal   sword word
379  STARTPAGE                    pascal   sword word
380  ENDPAGE                      pascal   sword word
381  SETABORTPROC                 pascal   sword word segptr
382  ABORTDOC                     pascal   sword word
400  FASTWINDOWFRAME              pascal   word  word segptr word word long   # undocumented
401  GDIMOVEBITMAP                pascal   void  word                         # undocumented
403  GDIINIT2                     pascal   word  word word                    # undocumented
405  FINALGDIINIT                 pascal   void  word                         # undocumented
407  CREATEUSERBITMAP             pascal   word  word word word word segptr   # undocumented; as CreateBitmap
409  CREATEUSERDISCARDABLEBITMAP  pascal   word  word word word               # undocumented; as CreateDiscardableBitmap
410  ISVALIDMETAFILE              pascal   word  word
411  GETCURLOGFONT                pascal   word  word                         # undocumented
412  ISDCCURRENTPALETTE           pascal   word  word                         # undocumented
439  STRETCHDIBITS                pascal   sword word sword sword sword sword sword sword sword sword segptr segptr word long
440  SETDIBITS                    pascal   sword word word word word segptr segptr word
441  GETDIBITS                    pascal   sword word word word word segptr segptr word
442  CREATEDIBITMAP               pascal   word  word segptr long segptr segptr word
443  SETDIBITSTODEVICE            pascal   sword word sword sword sword sword sword sword word word segptr segptr word
444  CREATEROUNDRECTRGN           pascal   word  sword sword sword sword sword sword
445  CREATEDIBPATTERNBRUSH        pascal   word  word word
449  DEVICECOLORMATCH             pascal   word  long segptr                  # undocumented
450  POLYPOLYGON                  pascal   word  word segptr segptr sword
451  CREATEPOLYPOLYGONRGN         pascal   word  segptr segptr sword sword
452  GDISEEGDIDO                  pascal   long  word word long               # undocumented
460  GDITASKTERMINATION           pascal   void  word                         # undocumented; task
461  SETOBJECTOWNER               pascal   void  word word                    # undocumented; object, owner
462  ISGDIOBJECT                  pascal   word  word
463  MAKEOBJECTPRIVATE            pascal   word  word word                    # undocumented; object, flag
464  FIXUPBOGUSPUBLISHERMETAFILE  pascal   sword segptr word                  # undocumented; returns 1 valid, 0 size corrected, -1 bad data, -2 not in memory
465  RECTVISIBLE_EHH              pascal   word  word segptr                  # undocumented; same as RECTVISIBLE
466  RECTINREGION_EHH             pascal   word  word segptr                  # undocumented; same as RECTINREGION
467  UNICODETOANSI                pascal   word  segptr segptr                # undocumented
468  GETBITMAPDIMENSIONEX         pascal   word  word segptr
469  GETBRUSHORGEX                pascal   word  word segptr
470  GETCURRENTPOSITIONEX         pascal   word  word segptr
471  GETTEXTEXTENTPOINT           pascal   word  word segptr sword segptr
472  GETVIEWPORTEXTEX             pascal   word  word segptr
473  GETVIEWPORTORGEX             pascal   word  word segptr
474  GETWINDOWEXTEX               pascal   word  word segptr
475  GETWINDOWORGEX               pascal   word  word segptr
476  OFFSETVIEWPORTORGEX          pascal   word  word sword sword segptr
477  OFFSETWINDOWORGEX            pascal   word  word sword sword segptr
478  SETBITMAPDIMENSIONEX         pascal   word  word sword sword segptr
479  SETVIEWPORTEXTEX             pascal   word  word sword sword segptr
480  SETVIEWPORTORGEX             pascal   word  word sword sword segptr
481  SETWINDOWEXTEX               pascal   word  word sword sword segptr
482  SETWINDOWORGEX               pascal   word  word sword sword segptr
483  MOVETOEX                     pascal   word  word sword sword segptr
484  SCALEVIEWPORTEXTEX           pascal   word  word sword sword sword sword segptr
485  SCALEWINDOWEXTEX             pascal   word  word sword sword sword sword segptr
486  GETASPECTRATIOFILTEREX       pascal   word  word segptr
