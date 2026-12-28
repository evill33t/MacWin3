cl -nologo -c -AS -G2sw -W3 -Zp -Os tasks.c
link /nod /noe /align:16 tasks,tasks.exe,nul,libw slibcew,tasks.def
rc -31 tasks.exe
