# KERNEL - tasks, modules, memory, files, atoms, profiles.
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    FATALEXIT                  pascal   void  sword
2    EXITKERNEL                 pascal   void  sword                        # undocumented
3    GETVERSION                 pascal   long
4    LOCALINIT                  pascal   word  word word word
5    LOCALALLOC                 pascal   word  word word
6    LOCALREALLOC               pascal   word  word word word
7    LOCALFREE                  pascal   word  word
8    LOCALLOCK                  pascal   word  word
9    LOCALUNLOCK                pascal   word  word
10   LOCALSIZE                  pascal   word  word
11   LOCALHANDLE                pascal   word  word
12   LOCALFLAGS                 pascal   word  word
13   LOCALCOMPACT               pascal   word  word
14   LOCALNOTIFY                pascal   long  segptr                       # undocumented
15   GLOBALALLOC                pascal   word  word long
16   GLOBALREALLOC              pascal   word  word long word
17   GLOBALFREE                 pascal   word  word
18   GLOBALLOCK                 pascal   long  word
19   GLOBALUNLOCK               pascal   word  word
20   GLOBALSIZE                 pascal   long  word
21   GLOBALHANDLE               pascal   long  word
22   GLOBALFLAGS                pascal   word  word
23   LOCKSEGMENT                pascal   word  word
24   UNLOCKSEGMENT              pascal   void  word
25   GLOBALCOMPACT              pascal   long  long
26   GLOBALFREEALL              pascal   word  word                         # undocumented
28   GLOBALMASTERHANDLE         pascal   long                               # undocumented; AX=handle, DX=selector of the global arena
29   YIELD                      pascal   void
30   WAITEVENT                  pascal   word  word                         # start-up code; task handle or 0
31   POSTEVENT                  pascal   word  word                         # undocumented; task handle
32   SETPRIORITY                pascal   sword word sword                   # undocumented
33   LOCKCURRENTTASK            pascal   word  word                         # undocumented
34   SETTASKQUEUE               pascal   word  word word                    # undocumented
35   GETTASKQUEUE               pascal   word  word                         # undocumented
36   GETCURRENTTASK             pascal   word
37   GETCURRENTPDB              pascal   word
38   SETTASKSIGNALPROC          pascal   long  word segptr                  # undocumented; returns the previous procedure
41   ENABLEDOS                  pascal   void                               # undocumented
42   DISABLEDOS                 pascal   void                               # undocumented
45   LOADMODULE                 pascal   word  str segptr
46   FREEMODULE                 pascal   word  word
47   GETMODULEHANDLE            pascal   word  str                          # arg may be MAKELP(0,hInstance)
48   GETMODULEUSAGE             pascal   sword word
49   GETMODULEFILENAME          pascal   sword word segptr sword
50   GETPROCADDRESS             pascal   long  word str                     # name arg may be an ordinal (selector 0)
51   MAKEPROCINSTANCE           pascal   long  segptr word
52   FREEPROCINSTANCE           pascal   void  segptr
53   CALLPROCINSTANCE           register long                               # undocumented; ES:BX -> {word hInstance, far proc}; sets AX=hInstance (caller DS if 0) and jumps to the procedure, whose own arguments are already on the stack
54   GETINSTANCEDATA            pascal   sword word word sword
55   CATCH                      pascal   sword segptr
56   THROW                      pascal   void  segptr sword
57   GETPROFILEINT              pascal   word  str str sword
58   GETPROFILESTRING           pascal   sword str str str segptr sword
59   WRITEPROFILESTRING         pascal   word  str str str
60   FINDRESOURCE               pascal   word  word str str                 # name arg may be an integer resource id (selector 0)
61   LOADRESOURCE               pascal   word  word word
62   LOCKRESOURCE               pascal   long  word
63   FREERESOURCE               pascal   word  word
64   ACCESSRESOURCE             pascal   sword word word
65   SIZEOFRESOURCE             pascal   long  word word
66   ALLOCRESOURCE              pascal   word  word word long
67   SETRESOURCEHANDLER         pascal   long  word str segptr              # name arg may be an integer resource id (selector 0)
68   INITATOMTABLE              pascal   word  sword
69   FINDATOM                   pascal   word  str                          # string arg may be an integer atom (selector 0)
70   ADDATOM                    pascal   word  str                          # string arg may be an integer atom (selector 0)
71   DELETEATOM                 pascal   word  word
72   GETATOMNAME                pascal   word  word segptr sword
73   GETATOMHANDLE              pascal   word  word
74   OPENFILE                   pascal   sword str segptr word
75   OPENPATHNAME               pascal   sword str sword                    # undocumented
76   DELETEPATHNAME             pascal   word  str                          # undocumented
77   RESERVED1                  pascal   long  str                          # internal name ANSINEXT
78   RESERVED2                  pascal   long  str str                      # internal name ANSIPREV
79   RESERVED3                  pascal   long  segptr                       # internal name ANSIUPPER; arg may be a single character (selector 0)
80   RESERVED4                  pascal   long  segptr                       # internal name ANSILOWER; arg may be a single character (selector 0)
81   _LCLOSE                    pascal   sword word
82   _LREAD                     pascal   word  word segptr word
83   _LCREAT                    pascal   sword str sword
84   _LLSEEK                    pascal   long  word long sword
85   _LOPEN                     pascal   sword str sword
86   _LWRITE                    pascal   word  word segptr word
87   RESERVED5                  pascal   sword str str                      # undocumented; internal name LSTRORIGINAL; plain lstrcmp
88   LSTRCPY                    pascal   long  segptr str
89   LSTRCAT                    pascal   long  str str
90   LSTRLEN                    pascal   sword str
91   INITTASK                   register word                               # in: BX=stack size, CX=heap size, ES=PSP, DS=DGROUP; out: AX=PSP (0 on failure), CX=stack limit, DX=show command, ES:BX=command line; SI, DI (previous instance, hInstance) preserved
92   GETTEMPDRIVE               pascal   word  word
93   GETCODEHANDLE              pascal   word  segptr
94   DEFINEHANDLETABLE          pascal   word  word                         # undocumented; offset in the caller's DS
95   LOADLIBRARY                pascal   word  str
96   FREELIBRARY                pascal   void  word
97   GETTEMPFILENAME            pascal   sword word str word segptr
98   GETLASTDISKCHANGE          pascal   word                               # undocumented
99   GETLPERRMODE               pascal   long                               # undocumented; far pointer to the kernel in-DOS flag
100  VALIDATECODESEGMENTS       pascal   void
101  NOHOOKDOSCALL              register word                               # undocumented; registers as for INT 21h, bypassing hooks; CF set on error
102  DOS3CALL                   register word                               # registers as for INT 21h; CF set on error
103  NETBIOSCALL                register word                               # registers as for INT 5Ch: ES:BX=NCB, returns AL
104  GETCODEINFO                pascal   void  segptr segptr
105  GETEXEVERSION              pascal   word                               # undocumented; expected Windows version of the current task
106  SETSWAPAREASIZE            pascal   long  word
107  SETERRORMODE               pascal   word  word
108  SWITCHSTACKTO              pascal   void  word word word
109  SWITCHSTACKBACK            pascal   void
110  PATCHCODEHANDLE            pascal   word  word                         # undocumented; AX=handle, DX=segment
111  GLOBALWIRE                 pascal   long  word
112  GLOBALUNWIRE               pascal   word  word
113  __AHSHIFT                  equate   3                                  # selector increment as a shift count
114  __AHINCR                   equate   8                                  # selector increment for huge pointers
115  OUTPUTDEBUGSTRING          pascal   void  str
116  INITLIB                    register word                               # undocumented; in: CX=heap size, DS=DGROUP; out: CX=heap size (0 on failure), ES:SI=empty command line; DI, DS preserved
117  OLDYIELD                   pascal   void                               # undocumented
118  GETTASKQUEUEDS             register void                               # undocumented; no arguments; returns the current task queue selector in DS
119  GETTASKQUEUEES             register void                               # undocumented; no arguments; returns the current task queue selector in ES
120  UNDEFDYNLINK               pascal   void                               # undocumented; target of unresolved imports; reports an error and never returns
121  LOCALSHRINK                pascal   word  word word
122  ISTASKLOCKED               pascal   word                               # undocumented
123  KBDRST                     pascal   void                               # undocumented; does nothing
124  ENABLEKERNEL               pascal   void                               # undocumented
125  DISABLEKERNEL              pascal   void                               # undocumented
126  MEMORYFREED                pascal   long  word                         # undocumented; argument in paragraphs
127  GETPRIVATEPROFILEINT       pascal   word  str str sword str
128  GETPRIVATEPROFILESTRING    pascal   sword str str str segptr sword str
129  WRITEPRIVATEPROFILESTRING  pascal   word  str str str str
130  FILECDR                    pascal   word  segptr                       # undocumented; selector 0xFFFF queries: DX:AX=current procedure
131  GETDOSENVIRONMENT          pascal   long
132  GETWINFLAGS                pascal   long
133  GETEXEPTR                  pascal   word  word                         # undocumented; module, instance or task handle to module handle
134  GETWINDOWSDIRECTORY        pascal   word  segptr word
135  GETSYSTEMDIRECTORY         pascal   word  segptr word
136  GETDRIVETYPE               pascal   word  sword
137  FATALAPPEXIT               pascal   void  word str
138  GETHEAPSPACES              pascal   long  word                         # undocumented; module or data handle; AX=free bytes if the local heap grew to 64K, CX=free bytes now, DX=heap size
139  DOSIGNAL                   pascal   void                               # undocumented
140  SETSIGHANDLER              pascal   word  segptr segptr segptr word word # undocumented; new handler, previous handler (out), previous action (out), action, signal
141  INITTASK1                  pascal   void  segptr                       # undocumented
150  DIRECTEDYIELD              pascal   void  word
151  WINOLDAPCALL               pascal   word  word                         # undocumented; also returns values in BX, CX, DX, DI and DS:SI
152  GETNUMTASKS                pascal   word
154  GLOBALNOTIFY               pascal   void  segptr
155  GETTASKDS                  pascal   long                               # undocumented; AX=DX=data selector of the current task
156  LIMITEMSPAGES              pascal   void  long
157  GETCURPID                  pascal   long  word word                    # undocumented; EMS only; returns 0
158  ISWINOLDAPTASK             pascal   word  word                         # undocumented
159  GLOBALHANDLENORIP          pascal   long  word                         # undocumented; GlobalHandle without the debug message
160  EMSCOPY                    pascal   void  word word word long long     # undocumented; does nothing
161  LOCALCOUNTFREE             pascal   word                               # undocumented; local heap of the caller's DS
162  LOCALHEAPSIZE              pascal   word                               # undocumented; local heap of the caller's DS
163  GLOBALLRUOLDEST            pascal   word  word
164  GLOBALLRUNEWEST            pascal   word  word
165  A20PROC                    pascal   void  word                         # undocumented
166  WINEXEC                    pascal   word  str word
167  GETEXPWINVER               pascal   long  word                         # undocumented
168  DIRECTRESALLOC             pascal   word  word word word               # undocumented
169  GETFREESPACE               pascal   long  word
170  ALLOCCSTODSALIAS           pascal   word  word                         # undocumented
171  ALLOCDSTOCSALIAS           pascal   word  word
172  ALLOCALIAS                 pascal   word  word                         # undocumented
173  __ROMBIOS                  equate   0xF000                             # paragraph; the loader patches in a selector whose base is value * 16
174  __A000H                    equate   0xA000                             # paragraph; the loader patches in a selector whose base is value * 16
175  ALLOCSELECTOR              pascal   word  word
176  FREESELECTOR               pascal   word  word
177  PRESTOCHANGOSELECTOR       pascal   word  word word
178  __WINFLAGS                 equate   -                                  # GetWinFlags value, fixed by the loader at start-up
179  __D000H                    equate   0xD000                             # paragraph; the loader patches in a selector whose base is value * 16
180  LONGPTRADD                 pascal   long  segptr long                  # undocumented
181  __B000H                    equate   0xB000                             # paragraph; the loader patches in a selector whose base is value * 16
182  __B800H                    equate   0xB800                             # paragraph; the loader patches in a selector whose base is value * 16
183  __0000H                    equate   0x0000                             # paragraph; the loader patches in a selector whose base is value * 16
184  GLOBALDOSALLOC             pascal   long  long
185  GLOBALDOSFREE              pascal   word  word
186  GETSELECTORBASE            pascal   long  word
187  SETSELECTORBASE            pascal   word  word long
188  GETSELECTORLIMIT           pascal   long  word
189  SETSELECTORLIMIT           pascal   word  word long
190  __E000H                    equate   0xE000                             # paragraph; the loader patches in a selector whose base is value * 16
191  GLOBALPAGELOCK             pascal   word  word
192  GLOBALPAGEUNLOCK           pascal   word  word
193  __0040H                    equate   0x0040                             # paragraph; the loader patches in a selector whose base is value * 16
194  __F000H                    equate   0xF000                             # paragraph; the loader patches in a selector whose base is value * 16
195  __C000H                    equate   0xC000                             # paragraph; the loader patches in a selector whose base is value * 16
196  SELECTORACCESSRIGHTS       pascal   word  word word word               # undocumented; selector, 0=get 1=set, rights
197  GLOBALFIX                  pascal   void  word
198  GLOBALUNFIX                pascal   void  word
199  SETHANDLECOUNT             pascal   word  word
200  VALIDATEFREESPACES         pascal   void
201  REPLACEINST                pascal   void  segptr word                  # undocumented
202  REGISTERPTRACE             pascal   void  segptr                       # undocumented
203  DEBUGBREAK                 pascal   void
204  SWAPRECORDING              pascal   void  word
205  CVWBREAK                   register void                               # undocumented; entered like an interrupt handler: flags, CS, IP on the stack, ends with IRET
206  ALLOCSELECTORARRAY         pascal   word  word                         # undocumented
207  ISDBCSLEADBYTE             pascal   word  word
310  LOCALHANDLEDELTA           pascal   word  word                         # undocumented
311  GETSETKERNELDOSPROC        pascal   long  segptr                       # undocumented; returns the previous procedure
314  DEBUGDEFINESEGMENT         pascal   void  str word word word word      # undocumented; kernel debugger support; a near routine in the original, so not usable by far callers
315  WRITEOUTPROFILES           pascal   void                               # undocumented
316  GETFREEMEMINFO             pascal   long                               # undocumented; AX=unlocked pages, DX=free pages; both 0xFFFF when not paging
318  FATALEXITHOOK              pascal   long  segptr                       # undocumented; returns the previous procedure
319  FLUSHCACHEDFILEHANDLE      pascal   void  word                         # undocumented
320  ISTASK                     pascal   word  word
323  ISROMMODULE                pascal   word  segptr word                  # undocumented
324  LOGERROR                   pascal   void  word segptr
325  LOGPARAMERROR              pascal   void  word segptr segptr
326  ISROMFILE                  pascal   word  str segptr word              # undocumented; callers push 10 bytes; the stub in the non-ROM build pops only 6
327  K327                       register void                               # undocumented; internal name HANDLEPARAMERROR; BX=error code, CX:AX=offending value; jumped to by validation code, not called
328  _DEBUGOUTPUT               cdecl    void  word str                     # DebugOutput; flags, format, then variable arguments
329  K329                       pascal   void  segptr word                  # undocumented; internal name DEBUGFILLBUFFER
332  THHOOK                     variable long                               # undocumented; kernel data block read by TOOLHELP and debuggers
334  ISBADREADPTR               pascal   word  segptr word
335  ISBADWRITEPTR              pascal   word  segptr word
336  ISBADCODEPTR               pascal   word  segptr
337  ISBADSTRINGPTR             pascal   word  segptr word
338  HASGPHANDLER               pascal   word  segptr                       # undocumented
339  DIAGQUERY                  pascal   word                               # undocumented; non-zero when started with diagnostic logging
340  DIAGOUTPUT                 pascal   void  str                          # undocumented
341  TOOLHELPHOOK               pascal   long  segptr                       # undocumented; returns the previous procedure
342  __GP                       variable long                               # undocumented; table of protected code ranges and their fault handlers
343  REGISTERWINOLDAPHOOK       pascal   word  segptr word                  # undocumented; second argument: 0=remove
344  GETWINOLDAPHOOKS           pascal   long                               # undocumented
345  ISSHAREDSELECTOR           pascal   word  word                         # undocumented
346  ISBADHUGEREADPTR           pascal   word  segptr long
347  ISBADHUGEWRITEPTR          pascal   word  segptr long
348  HMEMCPY                    pascal   void  segptr segptr long
349  _HREAD                     pascal   long  word segptr long
350  _HWRITE                    pascal   long  word segptr long
351  BUNNY_351                  pascal   void                               # undocumented; arms the exit-on-fault handler
353  LSTRCPYN                   pascal   long  segptr str sword
354  GETAPPCOMPATFLAGS          pascal   long  word                         # undocumented
355  GETWINDEBUGINFO            pascal   word  segptr word
356  SETWINDEBUGINFO            pascal   word  segptr
403  K403                       pascal   void  word word                    # undocumented; internal name FARSETOWNER; global block, new owner
404  K404                       pascal   word  word                         # undocumented; internal name FARGETOWNER
