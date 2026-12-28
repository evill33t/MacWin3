# KEYBOARD - keyboard driver (KEYBOARD.DRV).
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    INQUIRE             pascal   word  segptr                       # undocumented; fills the keyboard information block, returns its size
2    ENABLE              pascal   void  segptr segptr                # undocumented; event procedure, key state table
3    DISABLE             pascal   void                               # undocumented
4    TOASCII             pascal   sword word word segptr segptr word # virtual key, scan code, key state, output, flags
5    ANSITOOEM           pascal   sword str segptr
6    OEMTOANSI           pascal   sword str segptr
7    SETSPEED            pascal   word  word                         # undocumented; typematic rate and delay
8    WEP                 pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
100  SCREENSWITCHENABLE  pascal   void  word                         # undocumented
126  GETTABLESEG         pascal   void                               # undocumented
127  NEWTABLE            pascal   void                               # undocumented
128  OEMKEYSCAN          pascal   long  word
129  VKKEYSCAN           pascal   word  word
130  GETKEYBOARDTYPE     pascal   sword sword
131  MAPVIRTUALKEY       pascal   word  word word
132  GETKBCODEPAGE       pascal   sword
133  GETKEYNAMETEXT      pascal   sword long segptr sword
134  ANSITOOEMBUFF       pascal   void  segptr segptr word
135  OEMTOANSIBUFF       pascal   void  segptr segptr word
136  ENABLEKBSYSREQ      pascal   word  word                         # undocumented
137  GETBIOSKEYPROC      pascal   long                               # undocumented; address of the original keyboard interrupt handler
