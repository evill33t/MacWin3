# TOOLHELP - debugging and system inspection helpers.
# Pre-release copies of this library used ordinals 2-29; shipping applications use 50-83.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   sword sword                       # 2 bytes; library exit procedure
50   GLOBALHANDLETOSEL            pascal   word  word                        # GlobalHandleToSel, 2 bytes
51   GLOBALFIRST                  pascal   word  segptr word                 # GlobalFirst, 6 bytes
52   GLOBALNEXT                   pascal   word  segptr word                 # GlobalNext, 6 bytes
53   GLOBALINFO                   pascal   word  segptr                      # GlobalInfo, 4 bytes
54   GLOBALENTRYHANDLE            pascal   word  segptr word                 # GlobalEntryHandle, 6 bytes
55   GLOBALENTRYMODULE            pascal   word  segptr word word            # GlobalEntryModule, 8 bytes
56   LOCALINFO                    pascal   word  segptr word                 # LocalInfo, 6 bytes
57   LOCALFIRST                   pascal   word  segptr word                 # LocalFirst, 6 bytes
58   LOCALNEXT                    pascal   word  segptr                      # LocalNext, 4 bytes
59   MODULEFIRST                  pascal   word  segptr                      # ModuleFirst, 4 bytes
60   MODULENEXT                   pascal   word  segptr                      # ModuleNext, 4 bytes
61   MODULEFINDNAME               pascal   word  segptr str                  # ModuleFindName, 8 bytes
62   MODULEFINDHANDLE             pascal   word  segptr word                 # ModuleFindHandle, 6 bytes
63   TASKFIRST                    pascal   word  segptr                      # TaskFirst, 4 bytes
64   TASKNEXT                     pascal   word  segptr                      # TaskNext, 4 bytes
65   TASKFINDHANDLE               pascal   word  segptr word                 # TaskFindHandle, 6 bytes
66   STACKTRACEFIRST              pascal   word  segptr word                 # StackTraceFirst, 6 bytes
67   STACKTRACECSIPFIRST          pascal   word  segptr word word word word  # StackTraceCSIPFirst, 12 bytes; args after the entry: SS, CS, IP, BP
68   STACKTRACENEXT               pascal   word  segptr                      # StackTraceNext, 4 bytes
69   CLASSFIRST                   pascal   word  segptr                      # ClassFirst, 4 bytes
70   CLASSNEXT                    pascal   word  segptr                      # ClassNext, 4 bytes
71   SYSTEMHEAPINFO               pascal   word  segptr                      # SystemHeapInfo, 4 bytes
72   MEMMANINFO                   pascal   word  segptr                      # MemManInfo, 4 bytes
73   NOTIFYREGISTER               pascal   word  word segptr word            # NotifyRegister, 8 bytes; callback(word id, long data) returning BOOL
74   NOTIFYUNREGISTER             pascal   word  word                        # NotifyUnRegister, 2 bytes
75   INTERRUPTREGISTER            pascal   word  word segptr                 # InterruptRegister, 6 bytes; callback receives an interrupt-style stack frame, not pascal arguments
76   INTERRUPTUNREGISTER          pascal   word  word                        # InterruptUnRegister, 2 bytes
77   TERMINATEAPP                 pascal   void  word word                   # TerminateApp, 4 bytes
78   MEMORYREAD                   pascal   long  word long segptr long       # MemoryRead, 14 bytes; returns bytes copied
79   MEMORYWRITE                  pascal   long  word long segptr long       # MemoryWrite, 14 bytes; returns bytes copied
80   TIMERCOUNT                   pascal   word  segptr                      # TimerCount, 4 bytes
81   TASKSETCSIP                  pascal   long  word word word              # TaskSetCSIP, 6 bytes
82   TASKGETCSIP                  pascal   long  word                        # TaskGetCSIP, 2 bytes
83   TASKSWITCH                   pascal   word  word long                   # TaskSwitch, 6 bytes
