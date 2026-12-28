cl -nologo -c -ASw -G2sw -W3 -Zp -Os gauge.c
link /nod /noe /align:16 gauge+libentry,gauge.dll,nul,libw sdllcew,gauge.def
implib gauge.lib gauge.def
rc -r gauge.rc
rc -31 -t gauge.res gauge.dll
cl -nologo -c -AS -G2sw -W3 -Zp -Os meter.c
link /nod /noe /align:16 meter,meter.exe,nul,gauge libw slibcew,meter.def
rc -r meter.rc
rc -31 meter.res meter.exe
