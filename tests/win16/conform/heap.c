/* Global and local memory, selectors, pointers. */
#include "conform.h"
#include <string.h>

MODULE("heap.c")

DWORD FAR PASCAL GetSelectorBase(UINT);
DWORD FAR PASCAL GetSelectorLimit(UINT);
WORD FAR PASCAL SetSelectorBase(UINT, DWORD);
WORD FAR PASCAL SetSelectorLimit(UINT, DWORD);
extern int FAR PASCAL __AHINCR;             /* its address is the value */
#define AHINCR ((WORD)(DWORD)(LPVOID)&__AHINCR)

static BOOL AllBytes(BYTE FAR *p, UINT n, BYTE v)
{
    while (n--) if (*p++ != v) return FALSE;
    return TRUE;
}

void TestGlobal(void)
{
    HGLOBAL h, h2;
    BYTE FAR *p;
    BYTE FAR *q;
    BYTE _huge *hp;
    DWORD dw;
    WORD sel;

    h = GlobalAlloc(GMEM_MOVEABLE, 100);
    CHECK(h != NULL);
    CHECK(GlobalSize(h) >= 100 && GlobalSize(h) <= 160);
    EQW(GlobalFlags(h) & GMEM_LOCKCOUNT, 0);
    p = GlobalLock(h);
    CHECK(p != NULL);
    EQW(LOWORD(p), 0);
    CHECK(GlobalLock(h) == (LPVOID)p);
    GlobalUnlock(h);
    /* Whether plain movable blocks count their locks in protected mode is not checked; the last unlock
       returns FALSE in any case. */
    CHECK(!GlobalUnlock(h));
    dw = GlobalHandle(HIWORD(p));
    EQW(LOWORD(dw), h);
    EQW(HIWORD(dw), HIWORD(p));
    dw = GlobalHandle((UINT)h);                              /* handles are accepted, too */
    EQW(LOWORD(dw), h);
    CHECK(GlobalFree(h) == NULL);
    EQ(GlobalSize(h), 0);
    CHECK(GlobalLock(h) == NULL);
    EQ(GlobalHandle(HIWORD(p)), 0);

    h = GlobalAlloc(GPTR, 64);                               /* fixed: the handle is the selector */
    CHECK(h != NULL);
    p = GlobalLock(h);
    EQW(HIWORD(p), h);
    CHECK(AllBytes(p, 64, 0));
    GlobalUnlock(h);
    p[0] = 1;
    CHECK(GlobalFree(h) == NULL);

    h = GlobalAlloc(GHND, 1000);
    p = GlobalLock(h);
    CHECK(AllBytes(p, 1000, 0));
    _fmemset(p, 0x55, 1000);
    GlobalUnlock(h);
    h2 = GlobalReAlloc(h, 5000, GMEM_MOVEABLE | GMEM_ZEROINIT);
    CHECK(h2 == h);
    CHECK(GlobalSize(h) >= 5000);
    p = GlobalLock(h);
    CHECK(AllBytes(p, 1000, 0x55));
    CHECK(AllBytes(p + 1100, 3900, 0));
    GlobalUnlock(h);
    CHECK(GlobalReAlloc(h, 10, GMEM_MOVEABLE) == h);
    CHECK(GlobalSize(h) >= 10 && GlobalSize(h) < 100);
    p = GlobalLock(h);
    CHECK(AllBytes(p, 10, 0x55));
    GlobalUnlock(h);
    GlobalFree(h);

    /* Discardable memory counts its locks. */
    h = GlobalAlloc(GMEM_MOVEABLE | GMEM_DISCARDABLE, 256);
    CHECK(GlobalFlags(h) & GMEM_DISCARDABLE);
    CHECK(!(GlobalFlags(h) & GMEM_DISCARDED));
    GlobalLock(h);
    EQW(GlobalFlags(h) & GMEM_LOCKCOUNT, 1);
    GlobalLock(h);
    EQW(GlobalFlags(h) & GMEM_LOCKCOUNT, 2);
    CHECK(GlobalUnlock(h));
    CHECK(!GlobalUnlock(h));
    CHECK(GlobalDiscard(h) == h);
    CHECK(GlobalFlags(h) & GMEM_DISCARDED);
    CHECK(GlobalLock(h) == NULL);
    EQ(GlobalSize(h), 0);
    CHECK(GlobalReAlloc(h, 300, GMEM_MOVEABLE) == h);        /* the handle can be filled again */
    CHECK(GlobalSize(h) >= 300);
    CHECK(GlobalLock(h) != NULL);
    GlobalUnlock(h);
    GlobalFree(h);
    h = GlobalAlloc(GMEM_MOVEABLE | GMEM_DISCARDABLE, 0);
    CHECK(h != NULL);
    CHECK(GlobalFlags(h) & GMEM_DISCARDED);
    GlobalFree(h);

    h = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 32);
    CHECK(GlobalFlags(h) & GMEM_DDESHARE);
    GlobalFree(h);
    h = GlobalAlloc(GMEM_MOVEABLE, 32);
    CHECK(GlobalReAlloc(h, 0, GMEM_MODIFY | GMEM_MOVEABLE | GMEM_DISCARDABLE) == h);
    CHECK(GlobalFlags(h) & GMEM_DISCARDABLE);
    CHECK(GlobalSize(h) >= 32);
    GlobalFree(h);

    /* Above 64 KB consecutive selectors cover the block. */
    h = GlobalAlloc(GHND, 200000L);
    CHECK(h != NULL);
    CHECK(GlobalSize(h) >= 200000L);
    hp = (BYTE _huge *)GlobalLock(h);
    hp[0] = 1;
    hp[65536L] = 2;
    hp[199999L] = 3;
    sel = HIWORD((LPVOID)hp);
    p = MAKELP(sel + AHINCR, 0);
    EQ(p[0], 2);
    p = MAKELP(sel + 3 * AHINCR, 0);
    EQ(p[(UINT)(199999L - 3 * 65536L)], 3);
    EQ(GetSelectorBase(sel + AHINCR) - GetSelectorBase(sel), 65536L);
    CHECK(GetSelectorLimit(sel) >= 199999L);
    EQ(p[0], 0);
    GlobalUnlock(h);
    h2 = GlobalReAlloc(h, 300000L, GMEM_MOVEABLE | GMEM_ZEROINIT);
    CHECK(h2 != NULL);
    hp = (BYTE _huge *)GlobalLock(h2);
    CHECK(hp[0] == 1 && hp[65536L] == 2 && hp[199999L] == 3 && hp[299999L] == 0);
    GlobalUnlock(h2);
    GlobalFree(h2);

    CHECK(GetFreeSpace(0) > 500000L);
    CHECK(GlobalCompact(0) > 100000L);
    CHECK(GlobalAlloc(GMEM_MOVEABLE, 0x7FFF0000L) == NULL);
    CHECK((GetWinFlags() & (WF_PMODE | WF_ENHANCED | WF_80x87)) == (WF_PMODE | WF_ENHANCED | WF_80x87));

    /* Selector functions. */
    h = GlobalAlloc(GPTR, 256);
    p = GlobalLock(h);
    p[16] = 0x77;
    sel = AllocSelector(HIWORD(p));
    CHECK(sel != 0 && sel != HIWORD(p));
    EQ(GetSelectorBase(sel), GetSelectorBase(HIWORD(p)));
    SetSelectorBase(sel, GetSelectorBase(HIWORD(p)) + 16);
    q = MAKELP(sel, 0);
    EQ(*q, 0x77);
    SetSelectorLimit(sel, 7);
    EQ(GetSelectorLimit(sel), 7);
    CHECK(!IsBadReadPtr(q, 8));
    CHECK(IsBadReadPtr(q, 9));
    EQW(FreeSelector(sel), 0);
    CHECK(IsBadReadPtr(q, 1));
    GlobalFree(h);

    CHECK(IsBadReadPtr(NULL, 1));
    CHECK(IsBadWritePtr(NULL, 1));
    CHECK(IsBadStringPtr(NULL, 10));
    CHECK(!IsBadReadPtr("text", 4));
    CHECK(!IsBadStringPtr("text", 100));
    CHECK(!IsBadCodePtr((FARPROC)TestGlobal));
    CHECK(IsBadCodePtr((FARPROC)gDir));
    CHECK(IsBadHugeWritePtr((LPVOID)TestGlobal, 1));         /* code cannot be written */
    CHECK(!IsBadReadPtr((LPVOID)TestGlobal, 1));             /* but read */

    p = MAKELP(HIWORD(GlobalDosAlloc(64)), 0);
    CHECK(HIWORD(p) != 0);
}

void TestLocal(void)
{
    HLOCAL h, h2;
    char NEAR *p;
    char NEAR *q;
    int i;
    UINT cb;
    HGLOBAL hg;
    WORD wSeg;

    p = (char NEAR *)LocalAlloc(LPTR, 50);                   /* fixed: handle and pointer are the same */
    CHECK(p != NULL);
    CHECK((char NEAR *)LocalLock((HLOCAL)p) == p);
    for (i = 0; i < 50 && !p[i]; i++) ;
    EQ(i, 50);
    CHECK(LocalSize((HLOCAL)p) >= 50 && LocalSize((HLOCAL)p) < 60);
    CHECK(LocalHandle((void NEAR *)p) == (HLOCAL)p);
    LocalUnlock((HLOCAL)p);
    CHECK(LocalFree((HLOCAL)p) == NULL);

    h = LocalAlloc(LHND, 100);
    CHECK(h != NULL);
    EQW(LocalFlags(h) & LMEM_LOCKCOUNT, 0);
    p = LocalLock(h);
    CHECK(p != NULL && (HLOCAL)p != h);
    EQW(LocalFlags(h) & LMEM_LOCKCOUNT, 1);
    CHECK(LocalLock(h) == (void NEAR *)p);
    EQW(LocalFlags(h) & LMEM_LOCKCOUNT, 2);
    CHECK(LocalHandle((void NEAR *)p) == h);
    CHECK(LocalUnlock(h));
    CHECK(!LocalUnlock(h));
    EQW(LocalFlags(h) & LMEM_LOCKCOUNT, 0);
    p = LocalLock(h);
    lstrcpy(p, "content");
    LocalUnlock(h);
    q = (char NEAR *)LocalAlloc(LPTR, 10);                   /* something behind it, so it has to move */
    h2 = LocalReAlloc(h, 400, LMEM_MOVEABLE | LMEM_ZEROINIT);
    CHECK(h2 == h);
    p = LocalLock(h);
    EQS(p, "content");
    for (i = 100; i < 400 && !p[i]; i++) ;
    EQ(i, 400);
    LocalUnlock(h);
    cb = LocalSize(h);
    CHECK(cb >= 400 && cb < 410);
    CHECK(LocalReAlloc(h, 20, LMEM_MOVEABLE) == h);
    CHECK(LocalSize(h) >= 20 && LocalSize(h) < 40);
    EQS(LocalLock(h), "content");
    LocalUnlock(h);
    CHECK(LocalFree(h) == NULL);
    LocalFree((HLOCAL)q);

    h = LocalAlloc(LMEM_MOVEABLE | LMEM_DISCARDABLE, 64);
    CHECK(LocalFlags(h) & LMEM_DISCARDABLE);
    CHECK(LocalDiscard(h) == h);
    CHECK(LocalFlags(h) & LMEM_DISCARDED);
    CHECK(LocalLock(h) == NULL);
    CHECK(LocalReAlloc(h, 64, LMEM_MOVEABLE) == h);
    CHECK(LocalLock(h) != NULL);
    LocalUnlock(h);
    LocalFree(h);

    CHECK(LocalCompact(0) > 0);
    CHECK(LocalAlloc(LMEM_FIXED, 0xFF00) == NULL);
    /* The heap grows beyond HEAPSIZE. */
    h = LocalAlloc(LMEM_FIXED, 9000);
    CHECK(h != NULL);
    LocalFree(h);

    /* A local heap in a global block. */
    hg = GlobalAlloc(GHND, 4096);
    wSeg = HIWORD(GlobalLock(hg));
    CHECK(LocalInit(wSeg, 0, 4000));
    _asm push ds
    _asm mov ds, wSeg
    h = LocalAlloc(LMEM_FIXED, 100);
    _asm pop ds
    CHECK(h != NULL);
    CHECK((UINT)h < 4000);
    GlobalUnlock(hg);
    GlobalFree(hg);
}
