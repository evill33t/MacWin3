cl -nologo -c -AS -G2sw -W3 -Zp -Os banner.c
link /nod /noe /align:16 banner,banner.exe,nul,libw slibcew,banner.def
rc -r banner.rc
rc -31 banner.res banner.exe
