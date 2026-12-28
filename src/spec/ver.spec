# VER - version resource library (file VER.DLL, module name VER).
# Ordinals 4 and 5 are unused.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   sword sword                                         # 2 bytes; library exit procedure
2    GETFILERESOURCESIZE          pascal   long  str segptr segptr segptr                      # GetFileResourceSize, 16 bytes; type and id may be integer resource names (high word 0)
3    GETFILERESOURCE              pascal   word  str segptr segptr long long segptr            # GetFileResource, 24 bytes; type and id may be integer resource names (high word 0)
6    GETFILEVERSIONINFOSIZE       pascal   long  str segptr                                    # GetFileVersionInfoSize, 8 bytes
7    GETFILEVERSIONINFO           pascal   word  str long long segptr                          # GetFileVersionInfo, 16 bytes
8    VERFINDFILE                  pascal   word  word str str str segptr segptr segptr segptr  # VerFindFile, 30 bytes
9    VERINSTALLFILE               pascal   long  word str str str str str segptr segptr        # VerInstallFile, 30 bytes
10   VERLANGUAGENAME              pascal   word  word segptr word                              # VerLanguageName, 8 bytes
11   VERQUERYVALUE                pascal   word  segptr str segptr segptr                      # VerQueryValue, 16 bytes; args: block, sub-block path, value pointer out, length out
