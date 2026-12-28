# SHELL - registration database, drag and drop, program launching.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    REGOPENKEY                   pascal   long  long str segptr             # RegOpenKey, 12 bytes
2    REGCREATEKEY                 pascal   long  long str segptr             # RegCreateKey, 12 bytes
3    REGCLOSEKEY                  pascal   long  long                        # RegCloseKey, 4 bytes
4    REGDELETEKEY                 pascal   long  long str                    # RegDeleteKey, 8 bytes
5    REGSETVALUE                  pascal   long  long str long str long      # RegSetValue, 20 bytes
6    REGQUERYVALUE                pascal   long  long str segptr segptr      # RegQueryValue, 16 bytes
7    REGENUMKEY                   pascal   long  long long segptr long       # RegEnumKey, 16 bytes
8    WEP                          pascal   sword sword                       # 2 bytes; library exit procedure; ordinal is linker-assigned (no number in the module definition), 8 = lowest free ordinal, confirmed by linking
9    DRAGACCEPTFILES              pascal   void  word word                   # DragAcceptFiles, 4 bytes
11   DRAGQUERYFILE                pascal   word  word word segptr word       # DragQueryFile, 10 bytes; index 0xFFFF asks for the file count; buffer may be NULL
12   DRAGFINISH                   pascal   void  word                        # DragFinish, 2 bytes
13   DRAGQUERYPOINT               pascal   word  word segptr                 # DragQueryPoint, 6 bytes
20   SHELLEXECUTE                 pascal   word  word str str str str sword  # ShellExecute, 20 bytes
21   FINDEXECUTABLE               pascal   word  str str segptr              # FindExecutable, 12 bytes
22   SHELLABOUT                   pascal   sword word str str word           # ShellAbout, 12 bytes; title may contain a # separator # undocumented
32   WCI                          pascal   long  word word word long         # 10 bytes; window procedure behind the About box # undocumented
33   ABOUTDLGPROC                 pascal   sword word word word long         # AboutDlgProc, 10 bytes; dialog procedure # undocumented
34   EXTRACTICON                  pascal   word  word str word               # ExtractIcon, 8 bytes; index 0xFFFF asks for the icon count
36   EXTRACTASSOCIATEDICON        pascal   word  word segptr segptr          # ExtractAssociatedIcon, 10 bytes; path buffer and index are in/out # undocumented
37   DOENVIRONMENTSUBST           pascal   long  segptr word                 # DoEnvironmentSubst, 6 bytes; string is rewritten in place; low word = success flag, high word = length # undocumented
38   FINDENVIRONMENTSTRING        pascal   long  str                         # FindEnvironmentString, 4 bytes; returns a far pointer to the value or NULL # undocumented
39   INTERNALEXTRACTICON          pascal   word  word str word word          # InternalExtractIcon, 10 bytes; returns a global handle to an array of icon handles # undocumented
100  HERETHARBETYGARS             pascal   long  word word word long         # HereTharBeTygars, 10 bytes; window procedure (DDE conversation for ShellExecute) # undocumented
101  FINDEXEDLGPROC               pascal   word  word word word long         # FindExeDlgProc, 10 bytes; dialog procedure # undocumented
102  REGISTERSHELLHOOK            pascal   word  word word                   # RegisterShellHook, 4 bytes # undocumented
103  SHELLHOOKPROC                pascal   long  sword word long             # ShellHookProc, 8 bytes; WH_SHELL-type hook procedure # undocumented
