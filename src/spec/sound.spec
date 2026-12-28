# SOUND - PC speaker sound driver (SOUND.DRV).
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    OPENSOUND           pascal   sword
2    CLOSESOUND          pascal   void
3    SETVOICEQUEUESIZE   pascal   sword sword sword
4    SETVOICENOTE        pascal   sword sword sword sword sword
5    SETVOICEACCENT      pascal   sword sword sword sword sword sword
6    SETVOICEENVELOPE    pascal   sword sword sword sword
7    SETSOUNDNOISE       pascal   sword sword sword
8    SETVOICESOUND       pascal   sword sword long sword
9    STARTSOUND          pascal   sword
10   STOPSOUND           pascal   sword
11   WAITSOUNDSTATE      pascal   sword sword
12   SYNCALLVOICES       pascal   sword
13   COUNTVOICENOTES     pascal   sword sword
14   GETTHRESHOLDEVENT   pascal   long
15   GETTHRESHOLDSTATUS  pascal   sword
16   SETVOICETHRESHOLD   pascal   sword sword sword
17   DOBEEP              pascal   void  word                         # undocumented; MessageBeep type; 0xFFFF when called at interrupt time
18   MYOPENSOUND         pascal   sword                              # undocumented; argument list taken from the multimedia version of the driver; behaviour otherwise unknown
19   WEP                 pascal   word  word                         # library exit procedure; no ordinal in the interface list; linker gives the lowest free one
