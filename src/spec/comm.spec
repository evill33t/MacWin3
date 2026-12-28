# COMM - serial and parallel port driver (COMM.DRV).
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    INICOM                   pascal   word  segptr                       # undocumented; DCB
2    SETCOM                   pascal   word  segptr                       # undocumented; DCB
3    SETQUE                   pascal   void  word segptr                  # undocumented; port, queue definition block
4    RECCOM                   pascal   sword word                         # undocumented; returns the byte, -1 on error, -2 when nothing is available
5    SNDCOM                   pascal   word  word word                    # undocumented
6    CTX                      pascal   word  word word                    # undocumented; send ahead of the queue
7    TRMCOM                   pascal   sword word                         # undocumented
8    STACOM                   pascal   word  word segptr                  # undocumented; returns and clears the error bits
9    CEXTFCN                  pascal   long  word word                    # undocumented; behind EscapeCommFunction
10   CFLUSH                   pascal   word  word word                    # undocumented; 0=transmit 1=receive
11   CEVT                     pascal   long  word word                    # undocumented; far pointer to the event word
12   CEVTGET                  pascal   word  word word                    # undocumented
13   CSETBRK                  pascal   sword word                         # undocumented
14   CCLRBRK                  pascal   sword word                         # undocumented
15   GETDCB                   pascal   long  word                         # undocumented; far pointer to the DCB
16   WEP                      pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
17   SUSPENDOPENCOMMPORTS     pascal   void                               # undocumented
18   REACTIVATEOPENCOMMPORTS  pascal   void                               # undocumented
19   COMMWRITESTRING          pascal   sword word segptr word             # undocumented; returns the number of bytes queued
20   READCOMMSTRING           pascal   sword word segptr word             # undocumented; returns the number of bytes read
100  ENABLENOTIFICATION       pascal   word  word word sword sword        # undocumented; port, window, receive and transmit thresholds
