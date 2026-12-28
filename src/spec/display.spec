# DISPLAY - display driver. Applications and GDI reach it through the DISPLAY module name.
# Format: <ordinal> <EXPORT> <conv> <ret> <args...>     (equates: <ordinal> <NAME> equate <value or ->)
#   conv  pascal (callee pops the arguments) | cdecl (caller pops) | register | equate | variable
#   ret   void | word (AX) | sword (AX, signed) | long (DX:AX, also far pointers)
#   args  word sword (2 bytes) | long segptr str (4 bytes), left to right as declared
#         str = far pointer to a NUL-terminated string; segptr = any other far pointer, output buffer,
#         counted text or callback. A str or segptr may be NULL; "selector 0" notes mark arguments that
#         may carry an integer in the offset half, which must not be dereferenced.
# "undocumented" marks exports that are not part of the public SDK. Checked by tools/genspec.py --check.

1    BITBLT               pascal   word  segptr sword sword segptr sword sword word word long segptr segptr # undocumented; dest device, x, y, source device, x, y, width, height, rop3, brush, draw mode
2    COLORINFO            pascal   long  segptr long segptr           # undocumented
3    CONTROL              pascal   word  segptr word segptr segptr    # undocumented; device, function, input, output; behind Escape
4    DISABLE              pascal   void  segptr                       # undocumented
5    ENABLE               pascal   word  segptr word segptr segptr segptr # undocumented; buffer, style, device type, output file, init data
6    ENUMDFONTS           pascal   word  segptr str segptr segptr     # undocumented; device, face name, callback, client data
7    ENUMOBJ              pascal   word  segptr word segptr segptr    # undocumented; device, style, callback, client data
8    OUTPUT               pascal   word  segptr word word segptr segptr segptr segptr segptr # undocumented; device, style, count, points, pen, brush, draw mode, clip rectangle
9    PIXEL                pascal   long  segptr sword sword long segptr # undocumented
10   REALIZEOBJECT        pascal   word  segptr word segptr segptr segptr # undocumented; device, style, logical object, physical object or NULL for size, transform
11   STRBLT               pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr # undocumented; signed count: negative asks for the extent
12   SCANLR               pascal   word  segptr sword sword long word # undocumented
13   DEVICEMODE           pascal   void  word word segptr segptr      # undocumented; window, module, device type, output file
14   EXTTEXTOUT           pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr segptr segptr word # undocumented; signed count: negative asks for the extent
15   GETCHARWIDTH         pascal   word  segptr segptr word word segptr segptr segptr # undocumented
16   DEVICEBITMAP         pascal   word  segptr word segptr segptr    # undocumented
17   FASTBORDER           pascal   word  segptr word word long segptr segptr segptr segptr # undocumented; rectangle, border width, height, rop3, device, brush, draw mode, clip rectangle
18   SETATTRIBUTE         pascal   word  segptr word word long        # undocumented
19   DEVICEBITMAPBITS     pascal   word  segptr word word word segptr segptr segptr segptr # undocumented; device, 0=set 1=get, first scan, scans, bits, header, draw mode, colour table
20   CREATEBITMAP         pascal   word                               # undocumented; placeholder that returns 0 and declares no arguments
21   DIBSCREENBLT         pascal   word  segptr word word word word segptr segptr segptr segptr segptr # undocumented; device, x, y, first scan, scans, clip rectangle, draw mode, bits, header, colour table
22   SETPALETTE           pascal   word  word word segptr             # undocumented; start, count, colours; palette devices only
23   GETPALETTE           pascal   word  word word segptr             # undocumented; start, count, colours; palette devices only
24   SETPALTRANS          pascal   void  segptr                       # undocumented; palette devices only
25   GETPALTRANS          pascal   void  segptr                       # undocumented; palette devices only
26   UPDATECOLORS         pascal   void  word word word word segptr   # undocumented; palette devices only
27   STRETCHBLT           pascal   word  segptr word word word word segptr word word word word long segptr segptr segptr # undocumented; newer drivers only
28   STRETCHDIBITS        pascal   word  segptr word word word word word word word word word segptr segptr segptr long segptr segptr segptr # undocumented; newer drivers only
90   DO_POLYLINES         pascal   word  segptr word word segptr segptr segptr segptr segptr # undocumented; arguments as OUTPUT
91   DO_SCANLINES         pascal   word  segptr word word segptr segptr segptr segptr segptr # undocumented; arguments as OUTPUT
92   SAVESCREENBITMAP     pascal   word  segptr word                  # undocumented; rectangle, 0=save 1=restore 2=discard
101  INQUIRE              pascal   word  segptr                       # undocumented; fills a cursor information block, returns its size
102  SETCURSOR            pascal   void  segptr                       # undocumented; cursor or NULL to hide
103  MOVECURSOR           pascal   void  word word                    # undocumented
104  CHECKCURSOR          pascal   void                               # undocumented; timer hook
400  PEXTTEXTOUT          pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr segptr segptr word # undocumented; EXTTEXTOUT for memory bitmaps
401  PSTRBLT              pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr # undocumented; STRBLT for memory bitmaps
402  REXTTEXTOUT          pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr segptr segptr word # undocumented; EXTTEXTOUT for the screen
403  RSTRBLT              pascal   long  segptr sword sword segptr segptr sword segptr segptr segptr # undocumented; STRBLT for the screen
450  GETDRIVERRESOURCEID  pascal   word  word segptr                  # undocumented; newer drivers only
500  USERREPAINTDISABLE   pascal   void  word                         # undocumented
