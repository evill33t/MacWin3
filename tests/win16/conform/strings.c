/* String functions, wsprintf, atoms, profile strings. */
#include "conform.h"
#include <string.h>
#include <stdlib.h>

MODULE("strings.c")

static char b[600];

static int Sgn(int n) { return n < 0 ? -1 : n > 0; }

void TestStrings(void)
{
    LPSTR p;
    char s[40];

    EQ(lstrlen(""), 0);
    EQ(lstrlen("abcde"), 5);
    CHECK(lstrcpy(b, "one") == (LPSTR)b);
    EQS(b, "one");
    CHECK(lstrcat(b, "two") == (LPSTR)b);
    EQS(b, "onetwo");
    lstrcpyn(b, "abcdef", 4);
    EQS(b, "abc");

    EQ(lstrcmp("abc", "abc"), 0);
    CHECK(lstrcmp("abc", "abd") < 0);
    CHECK(lstrcmp("abd", "abc") > 0);
    CHECK(lstrcmp("ab", "abc") < 0);
    CHECK(lstrcmp("abc", "ab") > 0);
    CHECK(lstrcmp("abc", "ABC") != 0);
    /* Letters are ordered by the alphabet before case is considered. */
    CHECK(lstrcmp("apple", "Banana") < 0);
    CHECK(lstrcmp("Banana", "cherry") < 0);
    EQ(Sgn(lstrcmp("a", "A")), -Sgn(lstrcmp("A", "a")));
    EQ(lstrcmpi("abc", "ABC"), 0);
    EQ(lstrcmpi("\xE4\xF6", "\xC4\xD6"), 0);
    CHECK(lstrcmpi("abc", "ABD") < 0);
    CHECK(lstrcmpi("", "a") < 0);
    CHECK(lstrcmpi("9", "a") < 0);

    lstrcpy(b, "Abc \xE4\xF6\xFC 1z");
    CHECK(AnsiUpper(b) == (LPSTR)b);
    EQS(b, "ABC \xC4\xD6\xDC 1Z");
    AnsiLower(b);
    EQS(b, "abc \xE4\xF6\xFC 1z");
    EQW(LOWORD(AnsiUpper(MAKELP(0, 'q'))), 'Q');
    EQW(LOWORD(AnsiLower(MAKELP(0, 'Q'))), 'q');
    EQW(LOBYTE(LOWORD(AnsiUpper(MAKELP(0, 0xE9)))), 0xC9);
    EQW(LOWORD(AnsiUpper(MAKELP(0, '5'))), '5');
    lstrcpy(b, "\xD7\xF7\xDF");                  /* multiplication, division, sharp s have no other case */
    AnsiUpper(b);
    EQS(b, "\xD7\xF7\xDF");
    lstrcpy(b, "abcdef");
    EQ(AnsiUpperBuff(b, 3), 3);
    EQS(b, "ABCdef");
    EQ(AnsiLowerBuff(b, 1), 1);
    EQS(b, "aBCdef");

    lstrcpy(b, "abc");
    p = AnsiNext(b);
    CHECK(p == (LPSTR)b + 1);
    CHECK(AnsiPrev(b, p) == (LPSTR)b);
    CHECK(AnsiPrev(b, b) == (LPSTR)b);
    CHECK(AnsiNext(b + 3) == (LPSTR)b + 3);

    CHECK(IsCharAlpha('a'));
    CHECK(IsCharAlpha('Z'));
    CHECK(IsCharAlpha((char)0xE4));
    CHECK(!IsCharAlpha('1'));
    CHECK(!IsCharAlpha(' '));
    CHECK(!IsCharAlpha('@'));
    CHECK(!IsCharAlpha('['));
    CHECK(IsCharAlphaNumeric('0'));
    CHECK(IsCharAlphaNumeric('g'));
    CHECK(!IsCharAlphaNumeric('_'));
    CHECK(IsCharUpper('A'));
    CHECK(!IsCharUpper('a'));
    CHECK(!IsCharUpper('1'));
    CHECK(IsCharLower('a'));
    CHECK(!IsCharLower('A'));
    CHECK(!IsCharLower('1'));

    AnsiToOem("\xE4\xF6\xFC\xDF", b);
    CHECK((BYTE)b[0] == 0x84 && (BYTE)b[1] == 0x94 && (BYTE)b[2] == 0x81 && (BYTE)b[3] == 0xE1);
    OemToAnsi(b, s);
    EQS(s, "\xE4\xF6\xFC\xDF");
    AnsiToOemBuff("abc\xE4xyz", b, 4);
    CHECK(b[0] == 'a' && (BYTE)b[3] == 0x84);
    OemToAnsiBuff(b, s, 4);
    s[4] = 0;
    EQS(s, "abc\xE4");

    EQW(VkKeyScan('A'), 0x0141);
    EQW(VkKeyScan('a'), 0x0041);
    EQW(VkKeyScan(' '), 0x0020);
    EQW(VkKeyScan('5') & 0xFF, '5');
    EQW(VkKeyScan('\r') & 0xFF, VK_RETURN);
    CHECK(GetKeyNameText(0x001C0001L, b, sizeof b) > 0);     /* scan code of Enter */
    EQW(MapVirtualKey(VK_RETURN, 0), 0x1C);
    EQW(MapVirtualKey(0x1C, 1), VK_RETURN);
    EQW(MapVirtualKey(VK_ESCAPE, 0), 0x01);
    EQW(MapVirtualKey('A', 2), 'A');
    EQ(GetKBCodePage() == 437 || GetKBCodePage() == 850, 1);
}

#define FMT1(want, f, a) EQ(wsprintf(b, f, a), sizeof(want) - 1); EQS(b, want)

void TestWsprintf(void)
{
    static long args[2];

    EQ(wsprintf(b, "plain"), 5);
    EQS(b, "plain");
    FMT1("5", "%d", 5);
    FMT1("-5", "%d", -5);
    FMT1("-5", "%i", -5);
    FMT1("65531", "%u", -5);
    FMT1("fffb", "%x", -5);
    FMT1("FFFB", "%X", -5);
    FMT1("0xff", "%#x", 255);
    FMT1("0XFF", "%#X", 255);
    FMT1("-100000", "%ld", -100000L);
    FMT1("-100000", "%li", -100000L);
    FMT1("4294967295", "%lu", -1L);
    FMT1("deadbeef", "%lx", 0xDEADBEEFL);
    FMT1("DEADBEEF", "%lX", 0xDEADBEEFL);
    FMT1("-2147483648", "%ld", 0x80000000L);
    FMT1("0", "%d", 0);
    FMT1("0", "%ld", 0L);
    FMT1("   42", "%5d", 42);
    FMT1("42   |", "%-5d|", 42);
    FMT1("00042", "%05d", 42);
    FMT1("123456", "%3ld", 123456L);
    FMT1("007", "%.3d", 7);
    FMT1("  007", "%5.3d", 7);
    FMT1("00ab", "%04x", 0xAB);
    FMT1("000000AB", "%08lX", 0xABL);
    FMT1("x", "%c", 'x');
    FMT1("  x", "%3c", 'x');
    FMT1("hello", "%s", (LPSTR)"hello");
    FMT1("   hello", "%8s", (LPSTR)"hello");
    FMT1("hello   |", "%-8s|", (LPSTR)"hello");
    FMT1("hel", "%.3s", (LPSTR)"hello");
    FMT1("  hel", "%5.3s", (LPSTR)"hello");
    FMT1("", "%s", (LPSTR)"");
    EQ(wsprintf(b, "100%%"), 4);
    EQS(b, "100%");
    EQ(wsprintf(b, "%d %s %ld-%c", 1, (LPSTR)"two", 3L, '4'), 9);
    EQS(b, "1 two 3-4");
    /* "%z": an unknown type prints the character itself; the percent sign is dropped. */
    wsprintf(b, "a%zb");
    EQS(b, "azb");
    args[0] = 70000L;
    args[1] = -1L;
    EQ(wvsprintf(b, "%lu/%ld", (void FAR *)args), 8);
    EQS(b, "70000/-1");
    /* MultiByte sanity of the target: exactly one terminator, nothing behind it touched. */
    b[3] = '!';
    wsprintf(b, "ab");
    CHECK(b[2] == 0 && b[3] == '!');
}

void TestAtoms(void)
{
    ATOM a, a2, g;

    a = AddAtom("ConformAtom");
    CHECK(a >= 0xC000);
    EQW(FindAtom("ConformAtom"), a);
    EQW(FindAtom("CONFORMATOM"), a);                         /* case does not matter ... */
    EQW(AddAtom("conformatom"), a);
    EQ(GetAtomName(a, b, sizeof b), 11);
    EQS(b, "ConformAtom");                                   /* ... but the first spelling is kept */
    EQ(GetAtomName(a, b, 5), 4);
    EQS(b, "Conf");
    EQW(FindAtom("NoSuchAtom"), 0);
    EQW(DeleteAtom(a), 0);
    EQW(FindAtom("ConformAtom"), a);                         /* added twice */
    EQW(DeleteAtom(a), 0);
    EQW(FindAtom("ConformAtom"), 0);
    EQ(GetAtomName(a, b, sizeof b), 0);
    a = AddAtom("First");
    a2 = AddAtom("Second");
    CHECK(a != a2 && a && a2);
    DeleteAtom(a);
    EQW(FindAtom("Second"), a2);
    DeleteAtom(a2);

    /* Integer atoms are not stored. */
    EQW(AddAtom(MAKEINTATOM(1234)), 1234);
    EQW(FindAtom(MAKEINTATOM(1234)), 1234);
    EQW(AddAtom("#1234"), 1234);
    EQW(FindAtom("#77"), 77);
    EQ(GetAtomName(1234, b, sizeof b), 5);
    EQS(b, "#1234");
    EQW(DeleteAtom(1234), 0);
    /* "#0" is not a valid integer atom; what AddAtom does with it is not known. */

    g = GlobalAddAtom("ConformGlobal");
    CHECK(g >= 0xC000);
    EQW(GlobalFindAtom("conformglobal"), g);
    EQW(FindAtom("ConformGlobal"), 0);                       /* a different table */
    EQ(GlobalGetAtomName(g, b, sizeof b), 13);
    EQS(b, "ConformGlobal");
    EQW(GlobalDeleteAtom(g), 0);
    EQW(GlobalFindAtom("ConformGlobal"), 0);

    /* Registered messages and clipboard formats: same name, same number, in the atom range. */
    a = RegisterWindowMessage("ConformMessage");
    CHECK(a >= 0xC000);
    EQW(RegisterWindowMessage("conformmessage"), a);
    CHECK(RegisterWindowMessage("ConformMessage2") != a);
    a = RegisterClipboardFormat("ConformFormat");
    CHECK(a >= 0xC000);
    EQW(RegisterClipboardFormat("CONFORMFORMAT"), a);
    EQ(GetClipboardFormatName(a, b, sizeof b), 13);
    EQS(b, "ConformFormat");
    EQ(GetClipboardFormatName(CF_TEXT, b, sizeof b), 0);     /* predefined ones have no name */
}

static int ReadWhole(LPSTR name, LPSTR to, int max)
{
    HFILE h = _lopen(name, READ);
    int n;
    if (h == HFILE_ERROR) return -1;
    n = _lread(h, to, max - 1);
    _lclose(h);
    to[n] = 0;
    return n;
}

void TestProfile(void)
{
    static char ini[160];
    static char buf[200];
    int i;
    HFILE h;

    wsprintf(ini, "%sCONFORM.INI", (LPSTR)gDir);
    CHECK(WritePrivateProfileString("Section", "Key", "Value", ini));
    EQ(GetPrivateProfileString("Section", "Key", "def", buf, sizeof buf, ini), 5);
    EQS(buf, "Value");
    EQ(GetPrivateProfileString("SECTION", "KEY", "def", buf, sizeof buf, ini), 5);
    EQ(GetPrivateProfileString("Section", "Other", "def", buf, sizeof buf, ini), 3);
    EQS(buf, "def");
    EQ(GetPrivateProfileString("None", "Key", "", buf, sizeof buf, ini), 0);
    EQS(buf, "");
    EQ(GetPrivateProfileString("Section", "Key", "", buf, 4, ini), 3);
    EQS(buf, "Val");
    WritePrivateProfileString("Section", "Number", "42", ini);
    WritePrivateProfileString("Section", "Mixed", "17 apples", ini);
    WritePrivateProfileString("Section", "Word", "apples", ini);
    EQ(GetPrivateProfileInt("Section", "Number", 7, ini), 42);
    EQ(GetPrivateProfileInt("Section", "Mixed", 7, ini), 17);
    EQ(GetPrivateProfileInt("Section", "Word", 7, ini), 0);
    EQ(GetPrivateProfileInt("Section", "None", 7, ini), 7);
    WritePrivateProfileString("Section", "Quoted", "\"two words \"", ini);
    GetPrivateProfileString("Section", "Quoted", "", buf, sizeof buf, ini);
    EQS(buf, "two words ");
    WritePrivateProfileString("Section", "Key", "Changed", ini);
    GetPrivateProfileString("Section", "Key", "", buf, sizeof buf, ini);
    EQS(buf, "Changed");

    /* All keys of a section: strings one after the other, two zeros at the end. */
    i = GetPrivateProfileString("Section", NULL, "", buf, sizeof buf, ini);
    EQS(buf, "Key");
    EQS(buf + 4, "Number");
    EQS(buf + 11, "Mixed");
    CHECK(buf[i] == 0 && i == 4 + 7 + 6 + 5 + 6);
    CHECK(WritePrivateProfileString("Section", "Number", NULL, ini));
    EQ(GetPrivateProfileInt("Section", "Number", 7, ini), 7);
    EQ(GetPrivateProfileInt("Section", "Mixed", 7, ini), 17);
    WritePrivateProfileString("Second", "a", "1", ini);
    CHECK(WritePrivateProfileString("Section", NULL, NULL, ini));
    EQ(GetPrivateProfileInt("Section", "Mixed", 7, ini), 7);
    EQ(GetPrivateProfileInt("Second", "a", 7, ini), 1);
    WritePrivateProfileString(NULL, NULL, NULL, ini);        /* flushes the cache */
    ReadWhole(ini, buf, sizeof buf);
    CHECK(_fstrstr(buf, "[Second]\r\na=1") != NULL);
    CHECK(_fstrstr(buf, "[Section]") == NULL);

    /* A hand-written file: comments, blanks around the equals sign, no blank after a section. */
    h = _lcreat(ini, 0);
    lstrcpy(b, "; comment\r\n[One]\r\n;x=5\r\n y = 6 \r\nempty=\r\n[Two]\r\ny=7\r\n");
    _lwrite(h, b, lstrlen(b));
    _lclose(h);
    WritePrivateProfileString(NULL, NULL, NULL, ini);
    EQ(GetPrivateProfileInt("One", "x", 1, ini), 1);
    EQ(GetPrivateProfileInt("One", "y", 1, ini), 6);
    EQ(GetPrivateProfileInt("Two", "y", 1, ini), 7);
    EQ(GetPrivateProfileString("One", "y", "", buf, sizeof buf, ini), 1);
    EQ(GetPrivateProfileString("One", "empty", "def", buf, sizeof buf, ini), 0);
    WritePrivateProfileString("One", "z", "8", ini);
    WritePrivateProfileString(NULL, NULL, NULL, ini);
    ReadWhole(ini, buf, sizeof buf);
    CHECK(_fstrstr(buf, "; comment") != NULL);               /* everything else stays */
    CHECK(_fstrstr(buf, ";x=5") != NULL);
    CHECK(_fstrstr(buf, "z=8") != NULL && _fstrstr(buf, "z=8") < _fstrstr(buf, "[Two]"));

    /* Without a path the file is in the Windows directory. */
    WritePrivateProfileString("s", "k", "here", "CONFORM2.INI");
    WritePrivateProfileString(NULL, NULL, NULL, "CONFORM2.INI");
    GetWindowsDirectory(buf, sizeof buf);
    lstrcat(buf, "\\CONFORM2.INI");
    EQ(GetPrivateProfileString("s", "k", "", b, sizeof b, buf), 4);
    CHECK(ReadWhole(buf, b, sizeof b) > 0);

    CHECK(WriteProfileString("Conform", "Key", "12"));
    EQ(GetProfileInt("Conform", "Key", 0), 12);
    EQ(GetProfileString("Conform", "Key", "", buf, sizeof buf), 2);
    EQ(GetProfileInt("Conform", "Nothing", 99), 99);
    CHECK(WriteProfileString("Conform", NULL, NULL));
    EQ(GetProfileInt("Conform", "Key", 0), 0);
    CHECK(GetProfileString("intl", "sShortDate", "", buf, sizeof buf) > 0);
    CHECK(GetProfileString("windows", "device", "", buf, sizeof buf) > 0);
}
