# LZEXPAND - decompression library (file LZEXPAND.DLL).
# HFILE values may be DOS handles or private handles returned by LZInit and LZOpenFile.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    LZCOPY                       pascal   long  sword sword         # LZCopy, 4 bytes; returns byte count or LZERROR_ (negative)
2    LZOPENFILE                   pascal   sword str segptr word     # LZOpenFile, 10 bytes; OFSTRUCT pointer, OpenFile style flags
3    LZINIT                       pascal   sword sword               # LZInit, 2 bytes
4    LZSEEK                       pascal   long  sword long sword    # LZSeek, 8 bytes
5    LZREAD                       pascal   sword sword segptr sword  # LZRead, 8 bytes
6    LZCLOSE                      pascal   void  sword               # LZClose, 2 bytes
7    LZSTART                      pascal   sword                     # LZStart, 0 bytes
8    COPYLZFILE                   pascal   long  sword sword         # CopyLZFile, 4 bytes
9    LZDONE                       pascal   void                      # LZDone, 0 bytes
10   GETEXPANDEDNAME              pascal   sword str segptr          # GetExpandedName, 8 bytes
11   WEP                          pascal   void  sword               # 2 bytes; library exit procedure; ordinal is linker-assigned (no number in the module definition), 11 = lowest free ordinal, confirmed by linking
