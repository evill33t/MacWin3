# SYSTEM - system timer driver (SYSTEM.DRV).
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    INQUIRESYSTEM        pascal   long  word word                    # undocumented; function 0: DX:AX=timer resolution in microseconds; 1: AX=type of a drive, DX=drive it is mapped to
2    CREATESYSTEMTIMER    pascal   word  word segptr                  # undocumented; period in milliseconds, callback; returns 0 on failure
3    KILLSYSTEMTIMER      pascal   word  word                         # undocumented; returns 0 on success
4    ENABLESYSTEMTIMERS   pascal   void                               # undocumented
5    DISABLESYSTEMTIMERS  pascal   void                               # undocumented
6    GETSYSTEMMSECCOUNT   pascal   long                               # undocumented
7    GET80X87SAVESIZE     pascal   word                               # undocumented
8    SAVE80X87STATE       pascal   void  segptr                       # undocumented
9    RESTORE80X87STATE    pascal   void  segptr                       # undocumented
10   WEP                  pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
20   A20_PROC             pascal   word  word                         # undocumented
