# DDEML - dynamic data exchange management library.
# HSZ, HCONV, HCONVLIST and HDDEDATA are 32-bit handles. Ordinal 25 is unused.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   sword sword                                        # 2 bytes; library exit procedure
2    DDEINITIALIZE                pascal   word  segptr segptr long long                      # DdeInitialize, 16 bytes; instance id is in/out; args: id pointer, callback, flags, reserved
3    DDEUNINITIALIZE              pascal   word  long                                         # DdeUninitialize, 4 bytes
4    DDECONNECTLIST               pascal   long  long long long long segptr                   # DdeConnectList, 20 bytes
5    DDEQUERYNEXTSERVER           pascal   long  long long                                    # DdeQueryNextServer, 8 bytes
6    DDEDISCONNECTLIST            pascal   word  long                                         # DdeDisconnectList, 4 bytes
7    DDECONNECT                   pascal   long  long long long segptr                        # DdeConnect, 16 bytes
8    DDEDISCONNECT                pascal   word  long                                         # DdeDisconnect, 4 bytes
9    DDEQUERYCONVINFO             pascal   word  long long segptr                             # DdeQueryConvInfo, 12 bytes
10   DDESETUSERHANDLE             pascal   word  long long long                               # DdeSetUserHandle, 12 bytes
11   DDECLIENTTRANSACTION         pascal   long  segptr long long long word word long segptr  # DdeClientTransaction, 28 bytes
12   DDEABANDONTRANSACTION        pascal   word  long long long                               # DdeAbandonTransaction, 12 bytes
13   DDEPOSTADVISE                pascal   word  long long long                               # DdePostAdvise, 12 bytes
14   DDECREATEDATAHANDLE          pascal   long  long segptr long long long word word         # DdeCreateDataHandle, 24 bytes
15   DDEADDDATA                   pascal   long  long segptr long long                        # DdeAddData, 16 bytes
16   DDEGETDATA                   pascal   long  long segptr long long                        # DdeGetData, 16 bytes
17   DDEACCESSDATA                pascal   long  long segptr                                  # DdeAccessData, 8 bytes; returns a far pointer
18   DDEUNACCESSDATA              pascal   word  long                                         # DdeUnaccessData, 4 bytes
19   DDEFREEDATAHANDLE            pascal   word  long                                         # DdeFreeDataHandle, 4 bytes
20   DDEGETLASTERROR              pascal   word  long                                         # DdeGetLastError, 4 bytes; returns and clears a DMLERR_ code
21   DDECREATESTRINGHANDLE        pascal   long  long str sword                               # DdeCreateStringHandle, 10 bytes
22   DDEFREESTRINGHANDLE          pascal   word  long long                                    # DdeFreeStringHandle, 8 bytes
23   DDEQUERYSTRING               pascal   long  long long segptr long sword                  # DdeQueryString, 18 bytes
24   DDEKEEPSTRINGHANDLE          pascal   word  long long                                    # DdeKeepStringHandle, 8 bytes
26   DDEENABLECALLBACK            pascal   word  long long word                               # DdeEnableCallback, 10 bytes
27   DDENAMESERVICE               pascal   long  long long long word                          # DdeNameService, 14 bytes
28   CLIENTWNDPROC                pascal   long  word word word long                          # ClientWndProc, 10 bytes; internal window procedure # undocumented
29   SERVERWNDPROC                pascal   long  word word word long                          # ServerWndProc, 10 bytes; internal window procedure # undocumented
30   SUBFRAMEWNDPROC              pascal   long  word word word long                          # SubframeWndProc, 10 bytes; internal window procedure # undocumented
31   DMGWNDPROC                   pascal   long  word word word long                          # DmgWndProc, 10 bytes; internal window procedure # undocumented
32   CONVLISTWNDPROC              pascal   long  word word word long                          # ConvListWndProc, 10 bytes; internal window procedure # undocumented
33   MONITORWNDPROC               pascal   long  word word word long                          # MonitorWndProc, 10 bytes; internal window procedure # undocumented
34   DDESENDHOOKPROC              pascal   long  sword word segptr                            # DdeSendHookProc, 8 bytes; WH_CALLWNDPROC hook # undocumented
35   DDEPOSTHOOKPROC              pascal   long  sword word segptr                            # DdePostHookProc, 8 bytes; WH_GETMESSAGE hook # undocumented
36   DDECMPSTRINGHANDLES          pascal   sword long long                                    # DdeCmpStringHandles, 8 bytes
37   DDERECONNECT                 pascal   long  long                                         # DdeReconnect, 4 bytes
38   INITENUM                     pascal   word  word segptr                                  # InitEnum, 6 bytes; EnumWindows callback # undocumented
39   TERMDLGPROC                  pascal   long  word word word long                          # TermDlgProc, 10 bytes; dialog procedure # undocumented
