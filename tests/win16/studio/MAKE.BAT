cl -nologo -c -AS -G2sw -W3 -Zp -Os studio.c
link /nod /noe /align:16 studio,studio.exe,nul,libw slibcew,studio.def
rc -r studio.rc
rc -31 studio.res studio.exe
