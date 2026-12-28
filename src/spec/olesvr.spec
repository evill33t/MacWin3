# OLESVR - OLE 1.0 server library.
# LHSERVER and LHSERVERDOC are 32-bit handles.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   void  sword                        # 2 bytes; library exit procedure
2    OLEREGISTERSERVER            pascal   word  str segptr segptr word word  # OleRegisterServer, 16 bytes; last argument: 0 = multiple instances, 1 = single instance
3    OLEREVOKESERVER              pascal   word  long                         # OleRevokeServer, 4 bytes
4    OLEBLOCKSERVER               pascal   word  long                         # OleBlockServer, 4 bytes
5    OLEUNBLOCKSERVER             pascal   word  long segptr                  # OleUnblockServer, 8 bytes
6    OLEREGISTERSERVERDOC         pascal   word  long str segptr segptr       # OleRegisterServerDoc, 16 bytes
7    OLEREVOKESERVERDOC           pascal   word  long                         # OleRevokeServerDoc, 4 bytes
8    OLERENAMESERVERDOC           pascal   word  long str                     # OleRenameServerDoc, 8 bytes
9    OLEREVERTSERVERDOC           pascal   word  long                         # OleRevertServerDoc, 4 bytes
10   OLESAVEDSERVERDOC            pascal   word  long                         # OleSavedServerDoc, 4 bytes
11   OLEREVOKEOBJECT              pascal   word  segptr                       # OleRevokeObject, 4 bytes
12   OLEQUERYSERVERVERSION        pascal   long                               # OleQueryServerVersion, 0 bytes; low word major, high word minor
21   SRVRWNDPROC                  pascal   long  word word word long          # SrvrWndProc, 10 bytes # undocumented
22   DOCWNDPROC                   pascal   long  word word word long          # DocWndProc, 10 bytes # undocumented
23   ITEMWNDPROC                  pascal   long  word word word long          # ItemWndProc, 10 bytes # undocumented
24   SENDDATAMSG                  pascal   word  word segptr word             # SendDataMsg, 8 bytes # undocumented
25   FINDITEMWND                  pascal   word  word long                    # FindItemWnd, 6 bytes # undocumented
26   ITEMCALLBACK                 pascal   sword segptr word segptr           # ItemCallBack, 10 bytes # undocumented
27   TERMINATECLIENTS             pascal   word  word segptr word             # TerminateClients, 8 bytes # undocumented
28   TERMINATEDOCCLIENTS          pascal   word  word segptr word             # TerminateDocClients, 8 bytes # undocumented
29   DELETECLIENTINFO             pascal   word  word segptr word             # DeleteClientInfo, 8 bytes # undocumented
30   SENDRENAMEMSG                pascal   word  word segptr word             # SendRenameMsg, 8 bytes # undocumented
31   ENUMFORTERMINATE             pascal   word  word segptr word             # EnumForTerminate, 8 bytes # undocumented
