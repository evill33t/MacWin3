# OLECLI - OLE 1.0 client library.
# OLESTATUS and the OLE option enumerations are 16-bit. LHCLIENTDOC is a 32-bit handle.
# Ordinals 100-117 and 200-954 are reached through method tables or by object handlers; ordinary
# applications import only 2-60.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   void  sword                                             # 2 bytes; library exit procedure
2    OLEDELETE                    pascal   word  segptr                                            # OleDelete, 4 bytes
3    OLESAVETOSTREAM              pascal   word  segptr segptr                                     # OleSaveToStream, 8 bytes
4    OLELOADFROMSTREAM            pascal   word  segptr str segptr long str segptr                 # OleLoadFromStream, 24 bytes
6    OLECLONE                     pascal   word  segptr segptr long str segptr                     # OleClone, 20 bytes
7    OLECOPYFROMLINK              pascal   word  segptr str segptr long str segptr                 # OleCopyFromLink, 24 bytes
8    OLEEQUAL                     pascal   word  segptr segptr                                     # OleEqual, 8 bytes
9    OLEQUERYLINKFROMCLIP         pascal   word  str word word                                     # OleQueryLinkFromClip, 8 bytes
10   OLEQUERYCREATEFROMCLIP       pascal   word  str word word                                     # OleQueryCreateFromClip, 8 bytes
11   OLECREATELINKFROMCLIP        pascal   word  str segptr long str segptr word word              # OleCreateLinkFromClip, 24 bytes
12   OLECREATEFROMCLIP            pascal   word  str segptr long str segptr word word              # OleCreateFromClip, 24 bytes
13   OLECOPYTOCLIPBOARD           pascal   word  segptr                                            # OleCopyToClipboard, 4 bytes
14   OLEQUERYTYPE                 pascal   word  segptr segptr                                     # OleQueryType, 8 bytes
15   OLESETHOSTNAMES              pascal   word  segptr str str                                    # OleSetHostNames, 12 bytes
16   OLESETTARGETDEVICE           pascal   word  segptr word                                       # OleSetTargetDevice, 6 bytes
17   OLESETBOUNDS                 pascal   word  segptr segptr                                     # OleSetBounds, 8 bytes
18   OLEQUERYBOUNDS               pascal   word  segptr segptr                                     # OleQueryBounds, 8 bytes
19   OLEDRAW                      pascal   word  segptr word segptr segptr word                    # OleDraw, 16 bytes
20   OLEQUERYOPEN                 pascal   word  segptr                                            # OleQueryOpen, 4 bytes
21   OLEACTIVATE                  pascal   word  segptr word word word word segptr                 # OleActivate, 16 bytes
22   OLEUPDATE                    pascal   word  segptr                                            # OleUpdate, 4 bytes
23   OLERECONNECT                 pascal   word  segptr                                            # OleReconnect, 4 bytes
24   OLEGETLINKUPDATEOPTIONS      pascal   word  segptr segptr                                     # OleGetLinkUpdateOptions, 8 bytes
25   OLESETLINKUPDATEOPTIONS      pascal   word  segptr word                                       # OleSetLinkUpdateOptions, 6 bytes
26   OLEENUMFORMATS               pascal   word  segptr word                                       # OleEnumFormats, 6 bytes
27   OLECLOSE                     pascal   word  segptr                                            # OleClose, 4 bytes
28   OLEGETDATA                   pascal   word  segptr word segptr                                # OleGetData, 10 bytes
29   OLESETDATA                   pascal   word  segptr word word                                  # OleSetData, 8 bytes
30   OLEQUERYPROTOCOL             pascal   long  segptr str                                        # OleQueryProtocol, 8 bytes; returns a method-table pointer or NULL
31   OLEQUERYOUTOFDATE            pascal   word  segptr                                            # OleQueryOutOfDate, 4 bytes
32   OLEOBJECTCONVERT             pascal   word  segptr str segptr long str segptr                 # OleObjectConvert, 24 bytes
33   OLECREATEFROMTEMPLATE        pascal   word  str segptr str long str segptr word word          # OleCreateFromTemplate, 28 bytes
34   OLECREATE                    pascal   word  str segptr str long str segptr word word          # OleCreate, 28 bytes
35   OLEQUERYRELEASESTATUS        pascal   word  segptr                                            # OleQueryReleaseStatus, 4 bytes
36   OLEQUERYRELEASEERROR         pascal   word  segptr                                            # OleQueryReleaseError, 4 bytes
37   OLEQUERYRELEASEMETHOD        pascal   word  segptr                                            # OleQueryReleaseMethod, 4 bytes
38   OLECREATEFROMFILE            pascal   word  str segptr str str long str segptr word word      # OleCreateFromFile, 32 bytes
39   OLECREATELINKFROMFILE        pascal   word  str segptr str str str long str segptr word word  # OleCreateLinkFromFile, 36 bytes
40   OLERELEASE                   pascal   word  segptr                                            # OleRelease, 4 bytes
41   OLEREGISTERCLIENTDOC         pascal   word  str str long segptr                               # OleRegisterClientDoc, 16 bytes
42   OLEREVOKECLIENTDOC           pascal   word  long                                              # OleRevokeClientDoc, 4 bytes
43   OLERENAMECLIENTDOC           pascal   word  long str                                          # OleRenameClientDoc, 8 bytes
44   OLEREVERTCLIENTDOC           pascal   word  long                                              # OleRevertClientDoc, 4 bytes
45   OLESAVEDCLIENTDOC            pascal   word  long                                              # OleSavedClientDoc, 4 bytes
46   OLERENAME                    pascal   word  segptr str                                        # OleRename, 8 bytes
47   OLEENUMOBJECTS               pascal   word  long segptr                                       # OleEnumObjects, 8 bytes
48   OLEQUERYNAME                 pascal   word  segptr segptr segptr                              # OleQueryName, 12 bytes
49   OLESETCOLORSCHEME            pascal   word  segptr segptr                                     # OleSetColorScheme, 8 bytes; LOGPALETTE pointer
50   OLEREQUESTDATA               pascal   word  segptr word                                       # OleRequestData, 6 bytes
54   OLELOCKSERVER                pascal   word  segptr segptr                                     # OleLockServer, 8 bytes
55   OLEUNLOCKSERVER              pascal   word  long                                              # OleUnlockServer, 4 bytes
56   OLEQUERYSIZE                 pascal   word  segptr segptr                                     # OleQuerySize, 8 bytes
57   OLEEXECUTE                   pascal   word  segptr word word                                  # OleExecute, 8 bytes
58   OLECREATEINVISIBLE           pascal   word  str segptr str long str segptr word word word     # OleCreateInvisible, 30 bytes
59   OLEQUERYCLIENTVERSION        pascal   long                                                    # OleQueryClientVersion, 0 bytes; low word major, high word minor
60   OLEISDCMETA                  pascal   word  word                                              # OleIsDcMeta, 2 bytes
100  DOCWNDPROC                   pascal   long  word word word long                               # DocWndProc, 10 bytes # undocumented
101  SRVRWNDPROC                  pascal   long  word word word long                               # SrvrWndProc, 10 bytes # undocumented
102  MFCALLBACKFUNC               pascal   sword word segptr segptr sword segptr                   # MfCallbackFunc, 16 bytes # undocumented
110  DEFLOADFROMSTREAM            pascal   word  segptr str segptr long str segptr long word word  # 32 bytes; default handler entry point, called by object-handler DLLs # undocumented
111  DEFCREATEFROMCLIP            pascal   word  str segptr long str segptr word word long         # 28 bytes; default handler entry point, called by object-handler DLLs # undocumented
112  DEFCREATELINKFROMCLIP        pascal   word  str segptr long str segptr word word              # 24 bytes; default handler entry point, called by object-handler DLLs # undocumented
113  DEFCREATEFROMTEMPLATE        pascal   word  str segptr str long str segptr word word          # 28 bytes; default handler entry point, called by object-handler DLLs # undocumented
114  DEFCREATE                    pascal   word  str segptr str long str segptr word word          # 28 bytes; default handler entry point, called by object-handler DLLs # undocumented
115  DEFCREATEFROMFILE            pascal   word  str segptr str str long str segptr word word      # 32 bytes; default handler entry point, called by object-handler DLLs # undocumented
116  DEFCREATELINKFROMFILE        pascal   word  str segptr str str str long str segptr word word  # 36 bytes; default handler entry point, called by object-handler DLLs # undocumented
117  DEFCREATEINVISIBLE           pascal   word  str segptr str long str segptr word word word     # 30 bytes; default handler entry point, called by object-handler DLLs # undocumented
200  LERELEASE                    pascal   word  segptr                                            # LeRelease, 4 bytes # undocumented
201  LESHOW                       pascal   word  segptr word                                       # LeShow, 6 bytes # undocumented
202  LEGETDATA                    pascal   word  segptr word segptr                                # LeGetData, 10 bytes # undocumented
203  LESETDATA                    pascal   word  segptr word word                                  # LeSetData, 8 bytes # undocumented
204  LESETHOSTNAMES               pascal   word  segptr str str                                    # LeSetHostNames, 12 bytes # undocumented
205  LESETTARGETDEVICE            pascal   word  segptr word                                       # LeSetTargetDevice, 6 bytes # undocumented
206  LESETBOUNDS                  pascal   word  segptr segptr                                     # LeSetBounds, 8 bytes # undocumented
207  LESAVETOSTREAM               pascal   word  segptr segptr                                     # LeSaveToStream, 8 bytes # undocumented
208  LECLONE                      pascal   word  segptr segptr long str segptr                     # LeClone, 20 bytes # undocumented
209  LECOPYFROMLINK               pascal   word  segptr segptr long str segptr                     # LeCopyFromLink, 20 bytes # undocumented
210  LEEQUAL                      pascal   word  segptr segptr                                     # LeEqual, 8 bytes # undocumented
211  LECOPY                       pascal   word  segptr                                            # LeCopy, 4 bytes # undocumented
212  LEQUERYTYPE                  pascal   word  segptr segptr                                     # LeQueryType, 8 bytes # undocumented
213  LEQUERYBOUNDS                pascal   word  segptr segptr                                     # LeQueryBounds, 8 bytes # undocumented
214  LEDRAW                       pascal   word  segptr word segptr segptr word                    # LeDraw, 16 bytes # undocumented
215  LEQUERYOPEN                  pascal   word  segptr                                            # LeQueryOpen, 4 bytes # undocumented
216  LEACTIVATE                   pascal   word  segptr word word word word segptr                 # LeActivate, 16 bytes # undocumented
218  LEUPDATE                     pascal   word  segptr                                            # LeUpdate, 4 bytes # undocumented
219  LERECONNECT                  pascal   word  segptr                                            # LeReconnect, 4 bytes # undocumented
220  LEENUMFORMAT                 pascal   word  segptr word                                       # LeEnumFormat, 6 bytes # undocumented
221  LEQUERYPROTOCOL              pascal   long  segptr str                                        # LeQueryProtocol, 8 bytes # undocumented
222  LEQUERYOUTOFDATE             pascal   word  segptr                                            # LeQueryOutOfDate, 4 bytes # undocumented
223  LEOBJECTCONVERT              pascal   word  segptr str segptr long str segptr                 # LeObjectConvert, 24 bytes # undocumented
224  LECHANGEDATA                 pascal   word  segptr word segptr word                           # LeChangeData, 12 bytes # undocumented
225  LECLOSE                      pascal   word  segptr                                            # LeClose, 4 bytes # undocumented
226  LEGETUPDATEOPTIONS           pascal   word  segptr segptr                                     # LeGetUpdateOptions, 8 bytes # undocumented
227  LESETUPDATEOPTIONS           pascal   word  segptr word                                       # LeSetUpdateOptions, 6 bytes # undocumented
228  LEEXECUTE                    pascal   word  segptr word word                                  # LeExecute, 8 bytes # undocumented
229  LEOBJECTLONG                 pascal   word  segptr word segptr                                # LeObjectLong, 10 bytes # undocumented
230  LECREATEINVISIBLE            pascal   word  segptr str long str segptr word word word         # LeCreateInvisible, 26 bytes # undocumented
300  MFRELEASE                    pascal   word  segptr                                            # MfRelease, 4 bytes # undocumented
301  MFGETDATA                    pascal   word  segptr word segptr                                # MfGetData, 10 bytes # undocumented
302  MFSAVETOSTREAM               pascal   word  segptr segptr                                     # MfSaveToStream, 8 bytes # undocumented
303  MFCLONE                      pascal   word  segptr segptr long str segptr                     # MfClone, 20 bytes # undocumented
304  MFEQUAL                      pascal   word  segptr segptr                                     # MfEqual, 8 bytes # undocumented
305  MFCOPY                       pascal   word  segptr                                            # MfCopy, 4 bytes # undocumented
307  MFQUERYBOUNDS                pascal   word  segptr segptr                                     # MfQueryBounds, 8 bytes # undocumented
308  MFDRAW                       pascal   word  segptr word segptr segptr word                    # MfDraw, 16 bytes # undocumented
309  MFENUMFORMAT                 pascal   word  segptr word                                       # MfEnumFormat, 6 bytes # undocumented
310  MFCHANGEDATA                 pascal   word  segptr word segptr word                           # MfChangeData, 12 bytes # undocumented
400  BMRELEASE                    pascal   word  segptr                                            # BmRelease, 4 bytes # undocumented
401  BMGETDATA                    pascal   word  segptr word segptr                                # BmGetData, 10 bytes # undocumented
402  BMSAVETOSTREAM               pascal   word  segptr segptr                                     # BmSaveToStream, 8 bytes # undocumented
403  BMCLONE                      pascal   word  segptr segptr long str segptr                     # BmClone, 20 bytes # undocumented
404  BMEQUAL                      pascal   word  segptr segptr                                     # BmEqual, 8 bytes # undocumented
405  BMCOPY                       pascal   word  segptr                                            # BmCopy, 4 bytes # undocumented
407  BMQUERYBOUNDS                pascal   word  segptr segptr                                     # BmQueryBounds, 8 bytes # undocumented
408  BMDRAW                       pascal   word  segptr word segptr segptr word                    # BmDraw, 16 bytes # undocumented
409  BMENUMFORMAT                 pascal   word  segptr word                                       # BmEnumFormat, 6 bytes # undocumented
410  BMCHANGEDATA                 pascal   word  segptr word segptr word                           # BmChangeData, 12 bytes # undocumented
500  DIBRELEASE                   pascal   word  segptr                                            # DibRelease, 4 bytes # undocumented
501  DIBGETDATA                   pascal   word  segptr word segptr                                # DibGetData, 10 bytes # undocumented
502  DIBSAVETOSTREAM              pascal   word  segptr segptr                                     # DibSaveToStream, 8 bytes # undocumented
503  DIBCLONE                     pascal   word  segptr segptr long str segptr                     # DibClone, 20 bytes # undocumented
504  DIBEQUAL                     pascal   word  segptr segptr                                     # DibEqual, 8 bytes # undocumented
505  DIBCOPY                      pascal   word  segptr                                            # DibCopy, 4 bytes # undocumented
507  DIBQUERYBOUNDS               pascal   word  segptr segptr                                     # DibQueryBounds, 8 bytes # undocumented
508  DIBDRAW                      pascal   word  segptr word segptr segptr word                    # DibDraw, 16 bytes # undocumented
509  DIBENUMFORMAT                pascal   word  segptr word                                       # DibEnumFormat, 6 bytes # undocumented
510  DIBCHANGEDATA                pascal   word  segptr word segptr word                           # DibChangeData, 12 bytes # undocumented
600  GENRELEASE                   pascal   word  segptr                                            # GenRelease, 4 bytes # undocumented
601  GENGETDATA                   pascal   word  segptr word segptr                                # GenGetData, 10 bytes # undocumented
602  GENSETDATA                   pascal   word  segptr word word                                  # GenSetData, 8 bytes # undocumented
603  GENSAVETOSTREAM              pascal   word  segptr segptr                                     # GenSaveToStream, 8 bytes # undocumented
604  GENCLONE                     pascal   word  segptr segptr long str segptr                     # GenClone, 20 bytes # undocumented
605  GENEQUAL                     pascal   word  segptr segptr                                     # GenEqual, 8 bytes # undocumented
606  GENCOPY                      pascal   word  segptr                                            # GenCopy, 4 bytes # undocumented
608  GENQUERYBOUNDS               pascal   word  segptr segptr                                     # GenQueryBounds, 8 bytes # undocumented
609  GENDRAW                      pascal   word  segptr word segptr segptr word                    # GenDraw, 16 bytes # undocumented
610  GENENUMFORMAT                pascal   word  segptr word                                       # GenEnumFormat, 6 bytes # undocumented
611  GENCHANGEDATA                pascal   word  segptr word segptr word                           # GenChangeData, 12 bytes # undocumented
701  ERRSHOW                      pascal   word  segptr word                                       # ErrShow, 6 bytes # undocumented
702  ERRSETDATA                   pascal   word  segptr word word                                  # ErrSetData, 8 bytes # undocumented
703  ERRSETHOSTNAMES              pascal   word  segptr str str                                    # ErrSetHostNames, 12 bytes # undocumented
704  ERRSETTARGETDEVICE           pascal   word  segptr word                                       # ErrSetTargetDevice, 6 bytes # undocumented
705  ERRSETBOUNDS                 pascal   word  segptr segptr                                     # ErrSetBounds, 8 bytes # undocumented
706  ERRCOPYFROMLINK              pascal   word  segptr segptr long str segptr                     # ErrCopyFromLink, 20 bytes # undocumented
707  ERRQUERYOPEN                 pascal   word  segptr                                            # ErrQueryOpen, 4 bytes # undocumented
708  ERRACTIVATE                  pascal   word  segptr word word word word segptr                 # ErrActivate, 16 bytes # undocumented
709  ERRCLOSE                     pascal   word  segptr                                            # ErrClose, 4 bytes # undocumented
710  ERRUPDATE                    pascal   word  segptr                                            # ErrUpdate, 4 bytes # undocumented
711  ERRRECONNECT                 pascal   word  segptr                                            # ErrReconnect, 4 bytes # undocumented
712  ERRQUERYPROTOCOL             pascal   long  segptr str                                        # ErrQueryProtocol, 8 bytes # undocumented
713  ERRQUERYOUTOFDATE            pascal   word  segptr                                            # ErrQueryOutOfDate, 4 bytes # undocumented
714  ERROBJECTCONVERT             pascal   word  segptr str segptr long str segptr                 # ErrObjectConvert, 24 bytes # undocumented
715  ERRGETUPDATEOPTIONS          pascal   word  segptr segptr                                     # ErrGetUpdateOptions, 8 bytes # undocumented
716  ERRSETUPDATEOPTIONS          pascal   word  segptr word                                       # ErrSetUpdateOptions, 6 bytes # undocumented
717  ERREXECUTE                   pascal   word  segptr word word                                  # ErrExecute, 8 bytes # undocumented
718  ERROBJECTLONG                pascal   word  segptr word segptr                                # ErrObjectLong, 10 bytes # undocumented
800  PBLOADFROMSTREAM             pascal   word  segptr str segptr long str segptr long word word  # PbLoadFromStream, 32 bytes # undocumented
801  PBCREATEFROMCLIP             pascal   word  str segptr long str segptr word word long         # PbCreateFromClip, 28 bytes # undocumented
802  PBCREATELINKFROMCLIP         pascal   word  str segptr long str segptr word word              # PbCreateLinkFromClip, 24 bytes # undocumented
803  PBCREATEFROMTEMPLATE         pascal   word  str segptr str long str segptr word word          # PbCreateFromTemplate, 28 bytes # undocumented
804  PBCREATE                     pascal   word  str segptr str long str segptr word word          # PbCreate, 28 bytes # undocumented
805  PBDRAW                       pascal   word  segptr word segptr segptr word                    # PbDraw, 16 bytes # undocumented
806  PBQUERYBOUNDS                pascal   word  segptr segptr                                     # PbQueryBounds, 8 bytes # undocumented
807  PBCOPYTOCLIPBOARD            pascal   word  segptr                                            # PbCopyToClipboard, 4 bytes # undocumented
808  PBCREATEFROMFILE             pascal   word  str segptr str str long str segptr word word      # PbCreateFromFile, 32 bytes # undocumented
809  PBCREATELINKFROMFILE         pascal   word  str segptr str str str long str segptr word word  # PbCreateLinkfromFile, 36 bytes # undocumented
810  PBENUMFORMATS                pascal   word  segptr word                                       # PbEnumFormats, 6 bytes # undocumented
811  PBGETDATA                    pascal   word  segptr word segptr                                # PbGetData, 10 bytes # undocumented
812  PBCREATEINVISIBLE            pascal   word  str segptr str long str segptr word word word     # PbCreateInvisible, 30 bytes # undocumented
910  OBJQUERYNAME                 pascal   word  segptr segptr segptr                              # ObjQueryName, 12 bytes # undocumented
911  OBJRENAME                    pascal   word  segptr str                                        # ObjRename, 8 bytes # undocumented
912  OBJQUERYTYPE                 pascal   word  segptr segptr                                     # ObjQueryType, 8 bytes # undocumented
913  OBJQUERYSIZE                 pascal   word  segptr segptr                                     # ObjQuerySize, 8 bytes # undocumented
950  CONNECTDLGPROC               pascal   sword word word word long                               # ConnectDlgProc, 10 bytes # undocumented
951  SETNETNAME                   pascal   word  segptr                                            # SetNetName, 4 bytes # undocumented
952  CHECKNETDRIVE                pascal   word  segptr word                                       # CheckNetDrive, 6 bytes # undocumented
953  SETNEXTNETDRIVE              pascal   word  segptr segptr segptr                              # SetNextNetDrive, 12 bytes # undocumented
954  GETTASKVISIBLEWINDOW         pascal   word  word segptr                                       # GetTaskVisibleWindow, 6 bytes # undocumented
