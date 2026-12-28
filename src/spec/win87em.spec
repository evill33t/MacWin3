# WIN87EM - floating point support library (file WIN87EM.DLL).
# Columns: ordinal, export name, convention, return, arguments (left to right).
#
# __FPMATH is a far routine selected by BX. The meanings below were read off from how the C run-time
# libraries and prebuilt applications call it, except the codes marked (?), which no caller in the
# available material uses; treat those as hints.
#   BX=0   install the library for the calling task; carry set on failure
#   BX=1   reset the floating point state (the run-time then sets control word 0x1332 with BX=4)
#   BX=2   remove the library for the calling task
#   BX=3   set the exception handler to the far routine in DX:AX
#   BX=4   set the control word from AX
#   BX=5   return the control word in AX
#   BX=6   (?) round the stack top to an integer using the rounding mode in AX
#   BX=7   (?) pop the stack top as a 32-bit integer into DX:AX
#   BX=8   return the accumulated status word in AX
#   BX=9   clear the accumulated status
#   BX=10  (?) return the number of values on the software stack in AX
#   BX=11  return non-zero in AX when floating point (coprocessor or emulator) is available
# Applications usually hold the address of __FPMATH in data and call through it, so the entry must have
# a real far address.
#
# Ordinals 2 to 5 come from one import library in the reference tree. That library spells the names of
# 3, 4 and 5 __WIN87EMINFO, __WIN87EMRESTORE and __WIN87EMSAVE; the spelling used here (__WINEM87...) is
# the one commonly reported for the shipping DLL. Accept both when resolving by name. No binary was
# available to verify the argument sizes of 3, 4 and 5 (uncertain).

1    __FPMATH                     register long                 # BX=function code; AX or DX:AX in and out; carry = error (BX=0)
2    WEP                          pascal   sword sword           # 2 bytes; library exit procedure
3    __WINEM87INFO                pascal   word  segptr word     # 6 bytes (unverified); info buffer, buffer size; alias __WIN87EMINFO # undocumented
4    __WINEM87RESTORE             pascal   word  segptr word     # 6 bytes (unverified); save area, size; alias __WIN87EMRESTORE # undocumented
5    __WINEM87SAVE                pascal   word  segptr word     # 6 bytes (unverified); save area, size; alias __WIN87EMSAVE # undocumented
