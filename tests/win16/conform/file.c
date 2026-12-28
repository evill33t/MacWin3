/* Files through KERNEL and through DOS, dates, floating point. */
#include "conform.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dos.h>
#include <direct.h>
#include <io.h>
#include <fcntl.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <float.h>

MODULE("file.c")

static char b[600], name[160], name2[160];

void TestFiles(void)
{
    HFILE h, h2;
    OFSTRUCT of, of2;
    int n;
    HGLOBAL hg;
    char _huge *hp;

    wsprintf(name, "%sCONFORM1.TMP", (LPSTR)gDir);
    h = _lcreat(name, 0);
    CHECK(h != HFILE_ERROR);
    EQ(_lwrite(h, "0123456789", 10), 10);
    EQ(_llseek(h, 0, 1), 10);
    EQ(_llseek(h, 3, 0), 3);
    EQ(_lread(h, b, 4), 4);
    CHECK(_fmemcmp(b, "3456", 4) == 0);
    EQ(_llseek(h, -2, 2), 8);
    EQ(_lread(h, b, 100), 2);
    EQ(_lread(h, b, 100), 0);
    EQ(_llseek(h, 20, 0), 20);
    EQ(_lwrite(h, "x", 1), 1);
    EQ(_llseek(h, 0, 2), 21);
    _llseek(h, 5, 0);
    EQ(_lwrite(h, "", 0), 0);                                /* nothing written: the file is cut here */
    EQ(_llseek(h, 0, 2), 5);
    EQ(_lclose(h), 0);
    EQ(_lclose(h), HFILE_ERROR);

    h = _lopen(name, READ);
    CHECK(h != HFILE_ERROR);
    EQ(_lwrite(h, "x", 1), (UINT)HFILE_ERROR);               /* opened for reading */
    _lclose(h);
    EQ(_lopen("NOSUCH.FIL", READ), HFILE_ERROR);
    EQ(_lopen("C:\\NOSUCH\\NOSUCH.FIL", READ), HFILE_ERROR);
    h = _lopen(name, READ_WRITE | OF_SHARE_EXCLUSIVE);
    EQ(_lopen(name, READ), HFILE_ERROR);                     /* sharing violation */
    _lclose(h);
    h = _lopen(name, READ | OF_SHARE_DENY_NONE);
    h2 = _lopen(name, READ | OF_SHARE_DENY_NONE);
    CHECK(h2 != HFILE_ERROR && h2 != h);
    _lclose(h2);
    _lclose(h);
    h = _lcreat(name, 0);                                    /* empties an existing file */
    EQ(_llseek(h, 0, 2), 0);
    _lclose(h);

    /* OpenFile */
    _fmemset(&of, 0xCC, sizeof of);
    h = OpenFile("CONFORM1.TMP", &of, OF_READWRITE);
    CHECK(h != HFILE_ERROR);
    EQS(of.szPathName, name);                                /* full path, upper case */
    CHECK((int)of.cBytes >= 8 + lstrlen(name));
    EQ(of.nErrCode, 0);
    CHECK(of.fFixedDisk);
    _lclose(h);
    CHECK(OpenFile("CONFORM1.TMP", &of, OF_EXIST) != HFILE_ERROR);
    EQ(OpenFile("NOSUCH.FIL", &of2, OF_EXIST), HFILE_ERROR);
    EQ(of2.nErrCode, 2);
    CHECK(OpenFile("sub\\..\\some.txt", &of2, OF_PARSE) != HFILE_ERROR);
    wsprintf(b, "%sSOME.TXT", (LPSTR)gDir);
    EQS(of2.szPathName, b);
    h = OpenFile("", &of, OF_REOPEN | OF_READ);
    CHECK(h != HFILE_ERROR);
    _lclose(h);
    CHECK(OpenFile("CONFORM1.TMP", &of, OF_DELETE) != HFILE_ERROR);
    EQ(OpenFile("CONFORM1.TMP", &of, OF_EXIST), HFILE_ERROR);
    h = OpenFile("CONFORM.INI", &of, OF_CREATE | OF_WRITE);
    CHECK(h != HFILE_ERROR);
    _lclose(h);
    CHECK(OpenFile("WIN.INI", &of, OF_EXIST) != HFILE_ERROR);     /* found in the Windows directory */
    GetWindowsDirectory(b, sizeof b);
    lstrcat(b, "\\WIN.INI");
    EQS(of.szPathName, b);

    EQW(GetDriveType(2), DRIVE_FIXED);                       /* C: */
    EQW(GetDriveType(24), 0);                                /* Y: does not exist */
    n = GetTempFileName(0, "con", 0, b);
    CHECK(n != 0);
    CHECK(OpenFile(b, &of, OF_EXIST) != HFILE_ERROR);        /* a unique name creates the file */
    CHECK(_fstrstr(b, "\\~CON") != NULL);
    CHECK(lstrcmpi(b + lstrlen(b) - 4, ".TMP") == 0);
    OpenFile(b, &of, OF_DELETE);
    EQW(GetTempFileName(0, "con", 0x1234, b), 0x1234);
    CHECK(_fstrstr(b, "~CON1234.TMP") != NULL);
    EQ(OpenFile(b, &of, OF_EXIST), HFILE_ERROR);
    EQ(SetHandleCount(40), 40);

    /* More than 64 KB at once. */
    hg = GlobalAlloc(GMEM_MOVEABLE, 100000L);
    hp = (char _huge *)GlobalLock(hg);
    hp[0] = 'a'; hp[65535L] = 'b'; hp[65536L] = 'c'; hp[99999L] = 'd';
    h = _lcreat(name, 0);
    EQ(_hwrite(h, (const void _huge *)hp, 100000L), 100000L);
    _fmemset((LPVOID)hp, 0, 10);
    hp[65535L] = hp[65536L] = hp[99999L] = 0;
    _llseek(h, 0, 0);
    EQ(_hread(h, (void _huge *)hp, 200000L), 100000L);
    CHECK(hp[0] == 'a' && hp[65535L] == 'b' && hp[65536L] == 'c' && hp[99999L] == 'd');
    _lclose(h);
    GlobalUnlock(hg);
    GlobalFree(hg);
}

void TestDos(void)
{
    struct find_t f;
    unsigned attr, date, time_, n, drive;
    int h, h2;
    struct dosdate_t d;
    struct dostime_t t;
    struct diskfree_t df;
    time_t now;
    struct tm *tm;
    union REGS r;
    FILE *fp;

    wsprintf(name, "%sCONFDIR", (LPSTR)gDir);
    EQ(mkdir(name), 0);
    EQ(mkdir(name), -1);
    EQ(errno, EACCES);
    CHECK(getcwd(b, sizeof b) != NULL);
    b[lstrlen(b) + 1] = 0;
    if (b[lstrlen(b) - 1] != '\\') lstrcat(b, "\\");
    EQS(b, gDir);
    EQ(chdir(name), 0);
    getcwd(b, sizeof b);
    EQS(b, name);
    _dos_getdrive(&drive);
    EQ(drive, gDir[0] - 'A' + 1);

    EQ(_dos_creat("A1.TXT", _A_NORMAL, &h), 0);
    EQ(_dos_write(h, "hello world", 11, &n), 0);
    EQ(n, 11);
    EQ(_dos_setftime(h, (12 << 9) | (3 << 5) | 14, (13 << 11) | (45 << 5) | 5), 0);  /* 14 March 1992, 13:45:10 */
    EQ(_dos_getftime(h, &date, &time_), 0);
    EQW(date, (12 << 9) | (3 << 5) | 14);
    EQW(time_, (13 << 11) | (45 << 5) | 5);
    EQ(_dos_close(h), 0);
    CHECK(_dos_close(h) != 0);
    EQ(_dos_creatnew("A1.TXT", _A_NORMAL, &h), 80);          /* exists */
    EQ(_dos_open("NOFILE", 0, &h), 2);
    EQ(_dos_open("NODIR\\NOFILE", 0, &h), 3);
    EQ(_dos_open("A1.TXT", 0, &h), 0);
    EQ(_dos_read(h, b, 100, &n), 0);
    EQ(n, 11);
    EQ(filelength(h), 11);
    EQ(lseek(h, 6L, 0), 6);
    h2 = dup(h);                                             /* shares the position */
    EQ(read(h2, b, 100), 5);
    CHECK(_fmemcmp(b, "world", 5) == 0);
    EQ(tell(h), 11);
    close(h2);
    _dos_close(h);

    EQ(_dos_getfileattr("A1.TXT", &attr), 0);
    CHECK(!(attr & (_A_RDONLY | _A_HIDDEN | _A_SUBDIR)));
    EQ(_dos_setfileattr("A1.TXT", _A_RDONLY), 0);
    _dos_getfileattr("A1.TXT", &attr);
    CHECK(attr & _A_RDONLY);
    EQ(_dos_open("A1.TXT", 1, &h), 5);                       /* writing is refused */
    EQ(unlink("A1.TXT"), -1);
    EQ(_dos_setfileattr("A1.TXT", _A_NORMAL), 0);
    _dos_getfileattr(name, &attr);
    CHECK(attr & _A_SUBDIR);

    EQ(rename("A1.TXT", "B2.DAT"), 0);
    EQ(access("A1.TXT", 0), -1);
    EQ(access("B2.DAT", 0), 0);
    _dos_creat("A3.TXT", _A_NORMAL, &h);
    _dos_close(h);
    EQ(rename("A3.TXT", "B2.DAT"), -1);                      /* never replaces a file */
    EQ(_dos_findfirst("*.DAT", _A_NORMAL, &f), 0);
    EQS(f.name, "B2.DAT");
    EQ(f.size, 11);
    EQW(f.wr_date, (12 << 9) | (3 << 5) | 14);
    CHECK(_dos_findnext(&f) != 0);
    n = 0;
    if (_dos_findfirst("*.*", _A_SUBDIR, &f) == 0) do n++; while (_dos_findnext(&f) == 0);
    EQ(n, 4);                                                /* ".", "..", and two files */
    EQ(_dos_findfirst("????.???", _A_NORMAL, &f), 0);
    EQ(_dos_findfirst("*.QQQ", _A_NORMAL, &f), 18);
    EQ(_dos_findfirst("NODIR\\*.*", _A_NORMAL, &f), 3);

    fp = fopen("T.TXT", "wt");                               /* text mode of the C library */
    fprintf(fp, "line %d\nline %s\n", 1, "two");
    fclose(fp);
    fp = fopen("T.TXT", "rb");
    EQ(fread(b, 1, 100, fp), 18);
    CHECK(b[6] == '\r' && b[7] == '\n');
    fclose(fp);
    fp = fopen("T.TXT", "rt");
    CHECK(fgets(b, 100, fp) != NULL);
    EQS(b, "line 1\n");
    fclose(fp);

    EQ(rmdir(name), -1);                                     /* not empty */
    unlink("T.TXT");
    unlink("A3.TXT");
    EQ(unlink("B2.DAT"), 0);
    EQ(unlink("B2.DAT"), -1);
    b[0] = 0;
    lstrcpy(name2, gDir);
    if (lstrlen(name2) > 3) name2[lstrlen(name2) - 1] = 0;
    EQ(chdir(name2), 0);
    EQ(rmdir(name), 0);
    EQ(chdir(name), -1);

    /* The clock and the calendar. */
    _dos_getdate(&d);
    _dos_gettime(&t);
    CHECK(d.year >= 1996 && d.year < 2100 && d.month >= 1 && d.month <= 12 && d.day >= 1 && d.day <= 31);
    CHECK(d.dayofweek <= 6 && t.hour < 24 && t.minute < 60 && t.second < 60 && t.hsecond < 100);
    now = time(NULL);
    tm = localtime(&now);
    CHECK(tm != NULL);
    EQ(tm->tm_wday, d.dayofweek);
    EQ(tm->tm_mon + 1, d.month);
    CHECK(_osmajor >= 5);

    EQ(_dos_getdiskfree(3, &df), 0);
    CHECK(df.bytes_per_sector == 512 && df.sectors_per_cluster && df.avail_clusters && df.avail_clusters <= df.total_clusters);
    CHECK(_dos_getdiskfree(25, &df) != 0);

    r.h.ah = 0x30;                                           /* DOS version */
    intdos(&r, &r);
    CHECK(r.h.al >= 5);
    r.x.ax = 0x3700;                                         /* switch character */
    intdos(&r, &r);
    EQ(r.h.dl, '/');
    r.h.ah = 0x54;                                           /* verify flag */
    intdos(&r, &r);
    CHECK(r.h.al <= 1);
    r.x.ax = 0x4400;                                         /* device information of a file */
    r.x.bx = open("CONFORM.TXT", O_RDONLY);
    if ((int)r.x.bx != -1) {
        h = r.x.bx;
        intdos(&r, &r);
        CHECK(!r.x.cflag && !(r.x.dx & 0x80));
        close(h);
    }
}

static double Half(double x) { return x / 2; }

void TestFloat(void)
{
    double a = 1.5, c = 2.25;
    float f;
    long l;
    int i;
    unsigned cw;
    char *end;

    CHECK(a + c == 3.75);
    CHECK(a * c == 3.375);
    CHECK(c - a == 0.75);
    CHECK(c / a == 1.5);
    CHECK(Half(5.0) == 2.5);
    CHECK(a < c && !(a > c) && a != c);
    f = (float)(1.0 / 3.0);
    CHECK((double)f != 1.0 / 3.0);
    CHECK(fabs((double)f - 1.0 / 3.0) < 1e-7);
    l = (long)-2.9;
    EQ(l, -2);                                               /* C cuts, it does not round */
    l = (long)123456.99;
    EQ(l, 123456L);
    i = (int)-7.5;
    EQ(i, -7);
    CHECK((double)-100000L == -100000.0);
    CHECK((double)0xFFFFFFFFL == 4294967295.0);
    CHECK(sqrt(2.0) * sqrt(2.0) > 1.9999999 && sqrt(2.0) * sqrt(2.0) < 2.0000001);
    CHECK(sqrt(144.0) == 12.0);
    CHECK(fabs(sin(3.14159265358979 / 6) - 0.5) < 1e-12);
    CHECK(fabs(cos(0.0) - 1.0) < 1e-15);
    CHECK(fabs(atan2(1.0, 1.0) * 4 - 3.14159265358979) < 1e-12);
    CHECK(fabs(exp(1.0) - 2.71828182845905) < 1e-12);
    CHECK(fabs(log(exp(2.5)) - 2.5) < 1e-12);
    CHECK(fabs(log10(1000.0) - 3.0) < 1e-12);
    CHECK(fabs(pow(2.0, 0.5) - 1.4142135623731) < 1e-12);
    CHECK(pow(2.0, 10.0) == 1024.0);
    CHECK(floor(-1.5) == -2.0 && ceil(-1.5) == -1.0);
    CHECK(fmod(7.5, 2.0) == 1.5);
    CHECK(fabs(tan(0.5) - 0.54630248984379) < 1e-12);
    CHECK(fabs(asin(1.0) - 1.5707963267949) < 1e-12);
    CHECK(fabs(sinh(1.0) - 1.1752011936438) < 1e-12);
    CHECK(ldexp(0.75, 3) == 6.0);
    CHECK(modf(3.25, &a) == 0.25 && a == 3.0);
    CHECK(frexp(8.0, &i) == 0.5 && i == 4);

    sprintf(b, "%.3f", 3.14159);
    EQS(b, "3.142");
    sprintf(b, "%8.2f|%-8.1f|", -1.005, 2.25);
    CHECK(_fmemcmp(b, "   -1.0", 7) == 0);
    sprintf(b, "%e", 12345.678);
    EQS(b, "1.234568e+004");
    sprintf(b, "%g %g %g", 0.0001, 1e10, 100000.0);
    EQS(b, "0.0001 1e+010 100000");
    CHECK(atof("2.5e3") == 2500.0);
    CHECK(strtod("  -0.125xyz", &end) == -0.125);
    EQS(end, "xyz");
    gcvt(0.1, 10, b);
    EQS(b, "0.1");
    CHECK(atof("1e-300") > 0.0);
    cw = _control87(0, 0);
    CHECK((cw & MCW_PC) == PC_64 || (cw & MCW_PC) == PC_53);
    a = 1.0;
    for (i = 0; i < 100; i++) a = a * 1.01;
    CHECK(fabs(a - 2.7048138294215) < 1e-10);
}
