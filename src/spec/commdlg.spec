# COMMDLG - common dialog library exports.
# Ordinals 3, 4, 10, 17 and 24 are unused.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    GETOPENFILENAME              pascal   word  segptr                     # GetOpenFileName, 4 bytes
2    GETSAVEFILENAME              pascal   word  segptr                     # GetSaveFileName, 4 bytes
5    CHOOSECOLOR                  pascal   word  segptr                     # ChooseColor, 4 bytes
6    FILEOPENDLGPROC              pascal   word  word word word long        # FileOpenDlgProc, 10 bytes; dialog procedure # undocumented
7    FILESAVEDLGPROC              pascal   word  word word word long        # FileSaveDlgProc, 10 bytes; dialog procedure # undocumented
8    COLORDLGPROC                 pascal   word  word word word long        # ColorDlgProc, 10 bytes; dialog procedure # undocumented
9    LOADALTERBITMAP              pascal   word  sword long long            # LoadAlterBitmap, 10 bytes; resource id, colour to replace, replacement colour # undocumented
11   FINDTEXT                     pascal   word  segptr                     # FindText, 4 bytes
12   REPLACETEXT                  pascal   word  segptr                     # ReplaceText, 4 bytes
13   FINDTEXTDLGPROC              pascal   word  word word word long        # FindTextDlgProc, 10 bytes; dialog procedure # undocumented
14   REPLACETEXTDLGPROC           pascal   word  word word word long        # ReplaceTextDlgProc, 10 bytes; dialog procedure # undocumented
15   CHOOSEFONT                   pascal   word  segptr                     # ChooseFont, 4 bytes
16   FORMATCHARDLGPROC            pascal   word  word word word long        # FormatCharDlgProc, 10 bytes; dialog procedure # undocumented
18   FONTSTYLEENUMPROC            pascal   sword segptr segptr word segptr  # FontStyleEnumProc, 14 bytes; font enumeration callback # undocumented
19   FONTFAMILYENUMPROC           pascal   sword segptr segptr word segptr  # FontFamilyEnumProc, 14 bytes; font enumeration callback # undocumented
20   PRINTDLG                     pascal   word  segptr                     # PrintDlg, 4 bytes
21   PRINTDLGPROC                 pascal   word  word word word long        # PrintDlgProc, 10 bytes; dialog procedure # undocumented
22   PRINTSETUPDLGPROC            pascal   word  word word word long        # PrintSetupDlgProc, 10 bytes; dialog procedure # undocumented
23   EDITINTEGERONLY              pascal   long  word word word long        # EditIntegerOnly, 10 bytes; window procedure used for subclassing # undocumented
25   WANTARROWS                   pascal   long  word word word long        # WantArrows, 10 bytes; window procedure used for subclassing # undocumented
26   COMMDLGEXTENDEDERROR         pascal   long                             # CommDlgExtendedError, 0 bytes
27   GETFILETITLE                 pascal   sword str segptr word            # GetFileTitle, 10 bytes
28   WEP                          pascal   sword sword                      # 2 bytes; library exit procedure
29   DWLBSUBCLASS                 pascal   long  word word word long        # dwLBSubclass, 10 bytes; window procedure used for subclassing # undocumented
30   DWUPARROWHACK                pascal   long  word word word long        # dwUpArrowHack, 10 bytes; window procedure used for subclassing # undocumented
31   DWOKSUBCLASS                 pascal   long  word word word long        # dwOKSubclass, 10 bytes; window procedure used for subclassing # undocumented
