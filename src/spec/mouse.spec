# MOUSE - mouse driver (MOUSE.DRV, 3.1 level).
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    INQUIRE          pascal   word  segptr                       # undocumented; fills the mouse information block, returns its size
2    ENABLE           pascal   void  segptr                       # undocumented; event procedure, called with the registers of USER.MOUSE_EVENT
3    DISABLE          pascal   void                               # undocumented
4    MOUSEGETINTVECT  pascal   word                               # undocumented; interrupt number, 0xFFFF if none
5    GETSETMOUSEDATA  pascal   word  segptr long                  # undocumented; data block, bit mask of the values to change or read
6    CPLAPPLET        pascal   long  word word long long          # undocumented; control panel entry point
7    POWEREVENTPROC   pascal   word  word long                    # undocumented; power management callback
8    WEP              pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
