/* Fonts and text output, metafiles. */
#include "conform.h"
#include <string.h>

MODULE("text.c")

#define WHITE 0xFFFFFFL

static HDC dc;
static HBITMAP bm, bmOld;
static char b[200];
static RECT rInk;
static int nInk;

static void Open(void)
{
    HDC s = GetDC(NULL);
    dc = CreateCompatibleDC(s);
    bm = CreateCompatibleBitmap(s, 200, 60);
    ReleaseDC(NULL, s);
    bmOld = SelectObject(dc, bm);
    PatBlt(dc, 0, 0, 200, 60, WHITENESS);
}
static void Close(void)
{
    SelectObject(dc, bmOld);
    DeleteDC(dc);
    DeleteObject(bm);
}
static void Clear(void) { PatBlt(dc, 0, 0, 200, 60, WHITENESS); }
static void Ink(void)
{
    int x, y;
    nInk = 0;
    SetRect(&rInk, 1000, 1000, -1, -1);
    for (y = 0; y < 60; y++) for (x = 0; x < 200; x++) if (GetPixel(dc, x, y) != WHITE) {
        nInk++;
        rInk.left = min(rInk.left, x);
        rInk.top = min(rInk.top, y);
        rInk.right = max(rInk.right, x + 1);
        rInk.bottom = max(rInk.bottom, y + 1);
    }
}

static int Width(LPSTR s) { return LOWORD(GetTextExtent(dc, s, lstrlen(s))); }

/* Things programs rely on for every font: widths are whole pixels and simply add up. */
static void Metrics(void)
{
    TEXTMETRIC tm;
    static int w[256];
    int i, bad, sum;
    static char s[] = "The Quick Brown Fox AVAW To 0123";

    CHECK(GetTextMetrics(dc, &tm));
    EQ(tm.tmHeight, tm.tmAscent + tm.tmDescent);
    CHECK(tm.tmInternalLeading >= 0 && tm.tmInternalLeading < tm.tmAscent);
    CHECK(tm.tmAveCharWidth > 0 && tm.tmMaxCharWidth >= tm.tmAveCharWidth);
    CHECK(tm.tmFirstChar <= ' ' + 13 && tm.tmLastChar >= 0x7E);
    CHECK(GetCharWidth(dc, 0, 255, w));
    for (i = 32, bad = 0; i < 256; i++) {
        char c = (char)i;
        if (LOWORD(GetTextExtent(dc, &c, 1)) != (WORD)w[i]) bad++;
    }
    EQ(bad, 0);
    for (i = sum = 0; s[i]; i++) sum += w[(BYTE)s[i]];
    EQ(Width(s), sum);
    EQ(HIWORD(GetTextExtent(dc, s, 5)), tm.tmHeight);
    EQ(GetTextExtent(dc, s, 0) & 0xFFFFL, 0L);
}

static HFONT Font(int height, int width, int weight, int pitch, LPSTR face)
{
    return CreateFont(height, width, 0, 0, weight, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                      DEFAULT_QUALITY, (BYTE)pitch, face);
}

static int nFonts, nTrue;
int CALLBACK _export FontProc(LOGFONT FAR *lf, TEXTMETRIC FAR *tm, int type, LPARAM l)
{
    nFonts++;
    if (type & TRUETYPE_FONTTYPE) nTrue++;
    if (lf->lfFaceName[0] == 0) nFonts = -1000;
    return 1;
}

void TestText(void)
{
    TEXTMETRIC tm;
    HFONT f, sys;
    int w, i, dx[4], bad;
    RECT r;
    DWORD ext;
    static int tabs[2] = {50, 90};
    static int cw[4];
    static ABC abc[4];
    static struct { OUTLINETEXTMETRIC o; char names[400]; } otm;
    static GLYPHMETRICS gm;
    static MAT2 id = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    POINT pt;

    Open();
    sys = GetStockObject(SYSTEM_FONT);
    EQ(GetTextFace(dc, sizeof b, b), 6);
    EQS(b, "System");
    Metrics();
    GetTextMetrics(dc, &tm);
    CHECK(tm.tmHeight >= 14 && tm.tmHeight <= 20);
    CHECK(tm.tmWeight >= FW_BOLD);                           /* the System font is bold */
    CHECK(tm.tmPitchAndFamily & 1);                          /* set for variable width */
    SelectObject(dc, GetStockObject(SYSTEM_FIXED_FONT));
    GetTextMetrics(dc, &tm);
    CHECK(!(tm.tmPitchAndFamily & 1));                       /* clear for fixed width */
    CHECK(Width("iiii") == Width("WWWW"));
    Metrics();
    SelectObject(dc, GetStockObject(ANSI_FIXED_FONT));
    CHECK(Width("iiii") == Width("WWWW"));
    Metrics();
    SelectObject(dc, GetStockObject(ANSI_VAR_FONT));
    Metrics();
    SelectObject(dc, GetStockObject(OEM_FIXED_FONT));
    CHECK(Width("iiii") == Width("WWWW"));
    GetTextMetrics(dc, &tm);
    EQ(tm.tmCharSet, OEM_CHARSET);

    /* A positive height is that of the cell, a negative one that of the characters. */
    f = Font(24, 0, FW_NORMAL, VARIABLE_PITCH | FF_ROMAN, "Times New Roman");
    SelectObject(dc, f);
    GetTextMetrics(dc, &tm);
    CHECK(tm.tmHeight <= 24 && tm.tmHeight >= 22);           /* the largest size that fits */
    Metrics();
    CHECK(tm.tmPitchAndFamily & TMPF_TRUETYPE);
    GetTextFace(dc, sizeof b, b);
    EQS(b, "Times New Roman");
    CHECK(!(tm.tmItalic || tm.tmUnderlined || tm.tmStruckOut));
    DeleteObject(SelectObject(dc, sys));
    f = Font(-24, 0, FW_NORMAL, VARIABLE_PITCH | FF_SWISS, "Arial");
    SelectObject(dc, f);
    GetTextMetrics(dc, &tm);
    EQ(tm.tmHeight - tm.tmInternalLeading, 24);
    Metrics();

    /* TrueType details. */
    CHECK(GetCharABCWidths(dc, 'A', 'D', abc));
    GetCharWidth(dc, 'A', 'D', cw);
    for (i = bad = 0; i < 4; i++) bad += abc[i].abcA + (int)abc[i].abcB + abc[i].abcC != cw[i];
    EQ(bad, 0);
    ext = GetOutlineTextMetrics(dc, 0, NULL);
    CHECK(ext >= sizeof(OUTLINETEXTMETRIC));
    otm.o.otmSize = sizeof otm.o;
    CHECK(GetOutlineTextMetrics(dc, sizeof otm, (OUTLINETEXTMETRIC FAR *)&otm) != 0);
    EQ(otm.o.otmTextMetrics.tmHeight, tm.tmHeight);
    CHECK(otm.o.otmEMSquare == 2048 || otm.o.otmEMSquare == 1000);
    CHECK(otm.o.otmAscent > 0 && otm.o.otmDescent < 0);
    CHECK(GetGlyphOutline(dc, 'H', GGO_METRICS, &gm, 0L, NULL, &id) != (DWORD)-1);
    GetCharWidth(dc, 'H', 'H', cw);
    EQ(gm.gmCellIncX, cw[0]);
    CHECK(gm.gmBlackBoxY >= 15 && gm.gmBlackBoxY <= 19);
    CHECK((ext = GetGlyphOutline(dc, 'H', GGO_BITMAP, &gm, 0L, NULL, &id)) != (DWORD)-1);
    EQ(ext, (DWORD)(gm.gmBlackBoxX + 31) / 32 * 4 * gm.gmBlackBoxY);
    CHECK(GetFontData(dc, 0x64616568L, 0L, b, 54L) == 54L);  /* "head" */
    DeleteObject(SelectObject(dc, sys));

    f = Font(-16, 0, FW_BOLD, FIXED_PITCH | FF_MODERN, "Courier New");
    SelectObject(dc, f);
    GetTextMetrics(dc, &tm);
    CHECK(tm.tmWeight >= 600);
    CHECK(!(tm.tmPitchAndFamily & 1));
    CHECK(Width("iiii") == Width("WWWW"));
    Metrics();
    DeleteObject(SelectObject(dc, sys));
    f = Font(20, 14, FW_NORMAL, VARIABLE_PITCH | FF_SWISS, "Arial");
    SelectObject(dc, f);
    GetTextMetrics(dc, &tm);
    NEAR_(tm.tmAveCharWidth, 14, 1);                         /* the width asked for */
    Metrics();
    DeleteObject(SelectObject(dc, sys));
    f = Font(16, 0, 0, FIXED_PITCH | FF_MODERN, "No Such Face");
    SelectObject(dc, f);
    CHECK(Width("iiii") == Width("WWWW"));                   /* pitch and family choose a substitute */
    DeleteObject(SelectObject(dc, sys));
    f = Font(-11, 0, 0, VARIABLE_PITCH | FF_SWISS, "Helv");
    SelectObject(dc, f);
    Metrics();
    DeleteObject(SelectObject(dc, sys));
    f = Font(-13, 0, 0, VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");
    SelectObject(dc, f);
    Metrics();
    DeleteObject(SelectObject(dc, sys));

    /* Alignment. */
    GetTextMetrics(dc, &tm);
    w = Width("HHH");
    SetTextColor(dc, 0L);
    CHECK(TextOut(dc, 100, 20, "HHH", 3));
    Ink();
    CHECK(rInk.left >= 100 && rInk.right <= 100 + w + 1 && rInk.top >= 20 && rInk.bottom <= 20 + tm.tmHeight);
    CHECK(nInk > 20);
    Clear();
    SetTextAlign(dc, TA_RIGHT);
    TextOut(dc, 100, 20, "HHH", 3);
    Ink();
    CHECK(rInk.right <= 101 && rInk.left >= 100 - w - 1);
    Clear();
    SetTextAlign(dc, TA_CENTER);
    TextOut(dc, 100, 20, "HHH", 3);
    Ink();
    NEAR_((rInk.left + rInk.right) / 2, 100, 2);
    Clear();
    SetTextAlign(dc, TA_BASELINE);
    TextOut(dc, 10, 40, "HHH", 3);
    Ink();
    NEAR_(rInk.bottom, 40, 1);                               /* capital letters stand on the line */
    Clear();
    SetTextAlign(dc, TA_BOTTOM);
    TextOut(dc, 10, 40, "HHH", 3);
    Ink();
    CHECK(rInk.bottom <= 40 && rInk.bottom >= 40 - tm.tmDescent - 1);
    SetTextAlign(dc, TA_UPDATECP);
    MoveTo(dc, 7, 9);
    TextOut(dc, 50, 50, "HHH", 3);                           /* the coordinates are ignored */
    EQ(GetCurrentPosition(dc), MAKELONG(7 + w, 9));
    SetTextAlign(dc, 0);

    /* The cell is filled with the background colour. */
    Clear();
    SetBkColor(dc, RGB(255, 0, 0));
    TextOut(dc, 10, 10, "   ", 3);
    Ink();
    w = Width("   ");
    EQR(rInk, 10, 10, 10 + w, 10 + tm.tmHeight);
    EQ(nInk, w * tm.tmHeight);
    SetBkMode(dc, TRANSPARENT);
    Clear();
    TextOut(dc, 10, 10, "   ", 3);
    Ink();
    EQ(nInk, 0);
    SetRect(&r, 20, 5, 60, 25);
    CHECK(ExtTextOut(dc, 0, 0, ETO_OPAQUE, &r, "", 0, NULL));       /* a quick way to fill */
    Ink();
    EQR(rInk, 20, 5, 60, 25);
    Clear();
    SetBkColor(dc, WHITE);
    ExtTextOut(dc, 10, 5, ETO_CLIPPED, &r, "HHHHHHHHHHHHHHHHHHHH", 20, NULL);
    Ink();
    CHECK(rInk.left >= 20 && rInk.right <= 60 && nInk > 20);

    /* Spacing. */
    w = Width("a b c");
    SetTextCharacterExtra(dc, 2);
    EQ(Width("a b c"), w + 10);
    SetTextCharacterExtra(dc, 0);
    SetTextJustification(dc, 9, 2);
    EQ(Width("a b c"), w + 9);
    SetTextJustification(dc, 0, 0);
    EQ(Width("a b c"), w);
    dx[0] = dx[1] = dx[2] = 30;
    Clear();
    ExtTextOut(dc, 5, 5, 0, NULL, "III", 3, dx);
    Ink();
    CHECK(rInk.right > 65 && rInk.right < 85);               /* the third one starts at 65 */

    /* Tabs. */
    w = Width("a");
    EQ(LOWORD(GetTabbedTextExtent(dc, "a\ta", 3, 2, tabs)), 50 + w);
    EQ(LOWORD(GetTabbedTextExtent(dc, "a\ta\ta", 5, 2, tabs)), 90 + w);
    EQ(LOWORD(GetTabbedTextExtent(dc, "a\ta\ta", 5, 1, tabs)), 100 + w);     /* one stop repeats */
    GetTextMetrics(dc, &tm);
    EQ(LOWORD(GetTabbedTextExtent(dc, "a\ta", 3, 0, NULL)), 8 * tm.tmAveCharWidth + w);
    EQ(LOWORD(TabbedTextOut(dc, 0, 0, "a\ta", 3, 2, tabs, 0)), 50 + w);

    /* DrawText. */
    SetRect(&r, 10, 10, 11, 11);
    EQ(DrawText(dc, "two\nlines", -1, &r, DT_CALCRECT), 2 * tm.tmHeight);
    EQR(r, 10, 10, 10 + max(Width("two"), Width("lines")), 10 + 2 * tm.tmHeight);
    SetRect(&r, 0, 0, Width("word word") + 1, 10);
    DrawText(dc, "word word word word", -1, &r, DT_CALCRECT | DT_WORDBREAK);
    EQ(r.bottom, 2 * tm.tmHeight);
    SetRect(&r, 0, 0, 500, 10);
    DrawText(dc, "a&b", -1, &r, DT_CALCRECT);                /* & underlines, && prints one */
    EQ(r.right, Width("ab"));
    SetRect(&r, 0, 0, 500, 10);
    DrawText(dc, "a&&b", -1, &r, DT_CALCRECT);
    EQ(r.right, Width("a&b"));
    SetRect(&r, 0, 0, 500, 10);
    DrawText(dc, "a&b", -1, &r, DT_CALCRECT | DT_NOPREFIX);
    EQ(r.right, Width("a&b"));
    SetRect(&r, 0, 0, 500, 10);
    DrawText(dc, "a\nb", -1, &r, DT_CALCRECT | DT_SINGLELINE);
    EQ(r.bottom, tm.tmHeight);
    Clear();
    SetRect(&r, 50, 10, 150, 50);
    DrawText(dc, "HHH", 3, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    Ink();
    NEAR_((rInk.left + rInk.right) / 2, 100, 2);
    CHECK(rInk.top >= 30 - tm.tmHeight / 2 - 1 && rInk.bottom <= 30 + tm.tmHeight / 2 + 1);
    Clear();
    DrawText(dc, "HHH", 3, &r, DT_SINGLELINE | DT_RIGHT | DT_BOTTOM);
    Ink();
    CHECK(rInk.right <= 150 && rInk.right >= 146 && rInk.bottom <= 50);
    Clear();
    SetRect(&r, 50, 10, 60, 14);
    DrawText(dc, "HHHHHH", 6, &r, DT_SINGLELINE);            /* clipped, unless DT_NOCLIP */
    Ink();
    CHECK(rInk.right <= 60 && rInk.bottom <= 14);
    Clear();
    DrawText(dc, "HHHHHH", 6, &r, DT_SINGLELINE | DT_NOCLIP);
    Ink();
    CHECK(rInk.right > 60 && rInk.bottom > 14);

    /* Enumeration. */
    nFonts = nTrue = 0;
    EnumFontFamilies(dc, NULL, PROC(FONTENUMPROC, FontProc), 0L);
    CHECK(nFonts >= 5 && nTrue >= 1);
    nFonts = 0;
    EnumFontFamilies(dc, "Arial", PROC(FONTENUMPROC, FontProc), 0L);
    EQ(nFonts, 4);                                           /* regular, bold, italic, bold italic */
    nFonts = 0;
    EnumFonts(dc, "Courier", PROC(OLDFONTENUMPROC, FontProc), NULL);
    CHECK(nFonts >= 1);
    nFonts = 0;
    EnumFonts(dc, "No Such Face", PROC(OLDFONTENUMPROC, FontProc), NULL);
    EQ(nFonts, 0);
    EQ(AddFontResource("NOSUCH.FON"), 0);
    CHECK(!RemoveFontResource("NOSUCH.FON"));
    pt.x = pt.y = 0;
    GetAspectRatioFilterEx(dc, (SIZE FAR *)&pt);

    /* Turned by 90 degrees the text runs upwards. */
    f = CreateFont(16, 0, 900, 900, FW_NORMAL, 0, 0, 0, 0, 0, 0, 0, VARIABLE_PITCH | FF_SWISS, "Arial");
    SelectObject(dc, f);
    Clear();
    TextOut(dc, 100, 55, "HHH", 3);
    Ink();
    CHECK(rInk.bottom <= 56 && rInk.bottom - rInk.top > rInk.right - rInk.left && rInk.left >= 100);
    DeleteObject(SelectObject(dc, sys));
    Close();
}

/* ---- metafiles ------------------------------------------------------------------------------------------- */
static int nRec;
static WORD aFunc[20];
int CALLBACK _export MetaProc(HDC h, HANDLETABLE FAR *t, METARECORD FAR *r, int n, LPARAM l)
{
    if (nRec < 20) aFunc[nRec] = r->rdFunction;
    nRec++;
    PlayMetaFileRecord(h, t, r, n);
    return 1;
}

void TestMetafile(void)
{
    HDC m;
    HMETAFILE mf, copy;
    HBRUSH br;
    RECT r;
    HGLOBAL bits;
    METAHEADER FAR *mh;

    Open();
    m = CreateMetaFile(NULL);
    CHECK(m != NULL);
    SetWindowOrg(m, 0, 0);
    SetWindowExt(m, 100, 100);
    br = CreateSolidBrush(RGB(255, 0, 0));
    SelectObject(m, br);
    SelectObject(m, GetStockObject(NULL_PEN));
    Rectangle(m, 0, 0, 101, 101);
    SelectObject(m, GetStockObject(WHITE_BRUSH));
    PatBlt(m, 25, 25, 50, 50, PATCOPY);
    EQ(GetDeviceCaps(m, TECHNOLOGY), 0);                     /* information cannot be had from it */
    mf = CloseMetaFile(m);
    CHECK(mf != NULL);
    DeleteObject(br);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetViewportOrg(dc, 10, 10);
    SetViewportExt(dc, 40, 40);
    SaveDC(dc);
    CHECK(PlayMetaFile(dc, mf));
    RestoreDC(dc, -1);
    SetMapMode(dc, MM_TEXT);
    SetViewportOrg(dc, 0, 0);
    EQ(GetPixel(dc, 12, 12), RGB(255, 0, 0));
    EQ(GetPixel(dc, 47, 47), RGB(255, 0, 0));
    EQ(GetPixel(dc, 30, 30), WHITE);
    EQ(GetPixel(dc, 52, 52), WHITE);
    CHECK(SelectObject(dc, GetStockObject(WHITE_BRUSH)) == GetStockObject(WHITE_BRUSH));     /* playing leaves no trace */

    nRec = 0;
    CHECK(EnumMetaFile(dc, mf, PROC(MFENUMPROC, MetaProc), 0L));
    CHECK(nRec >= 8);
    EQW(aFunc[0], META_SETWINDOWORG);
    EQW(aFunc[1], META_SETWINDOWEXT);
    EQW(aFunc[2], META_CREATEBRUSHINDIRECT);
    EQW(aFunc[3], META_SELECTOBJECT);

    bits = GetMetaFileBits(mf);
    CHECK(bits != NULL);
    mh = (METAHEADER FAR *)GlobalLock(bits);
    CHECK(mh->mtType == 1 && mh->mtHeaderSize == 9 && mh->mtVersion == 0x300);
    CHECK(mh->mtNoObjects >= 1 && mh->mtMaxRecord >= 7);
    CHECK(GlobalSize(bits) >= mh->mtSize * 2);
    GlobalUnlock(bits);
    mf = SetMetaFileBitsBetter(bits);
    CHECK(mf != NULL);

    wsprintf(b, "%sTEST.WMF", (LPSTR)gDir);
    copy = CopyMetaFile(mf, b);
    CHECK(copy != NULL);
    CHECK(DeleteMetaFile(copy));                             /* only forgets about the file */
    copy = GetMetaFile(b);
    CHECK(copy != NULL);
    Clear();
    SetRect(&r, 0, 0, 0, 0);
    SaveDC(dc);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetViewportExt(dc, 20, 20);
    CHECK(PlayMetaFile(dc, copy));
    RestoreDC(dc, -1);
    EQ(GetPixel(dc, 1, 1), RGB(255, 0, 0));
    EQ(GetPixel(dc, 10, 10), WHITE);
    DeleteMetaFile(copy);
    CHECK(DeleteMetaFile(mf));
    CHECK(!PlayMetaFile(dc, mf));
    Close();
}
