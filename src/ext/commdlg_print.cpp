// PrintDlg: the Mac print and page setup panels, and dialogs with the controls of Windows 3.1 for programs
// that hook them, extend a template or want a "Selection" choice.
#include <algorithm>
#include <cmath>

#include "ext/commdlg_internal.h"
#include "ext/shell.h"
#include "gdi/print.h"

namespace commdlg {
namespace {
namespace pd {
constexpr int kOwner = 4, kDevMode = 6, kDevNames = 8, kDC = 10, kFlags = 12, kFrom = 16, kTo = 18, kMin = 20, kMax = 22, kCopies = 24, kInst = 26,
              kPrintHook = 32, kSetupHook = 36, kPrintName = 40, kSetupName = 44, kPrintHandle = 48, kSetupHandle = 50, kSize = 52;
}
constexpr u16 kNoPage = 0xFFFF;
constexpr u32 kDevModeSize = 68;

struct Job {
    gdi::PrintSetup setup;
    bool all = true, selection = false, collate = false, toFile = false;
    int from = 1, to = 1, copies = 1;
    bool havePages = false;                        // the caller supplied from and to
};

// ---- DEVMODE and DEVNAMES ------------------------------------------------------------------------
u16 storeBlock(FarPtr field, const std::vector<u8>& data) {
    u16 h = mem::rd16(field);
    if (h && kernel::globalSize(h) < data.size()) {
        if (const u16 bigger = kernel::globalReAlloc(h, u32(data.size()), GMEM_MOVEABLE | GMEM_ZEROINIT)) h = bigger;
        else { kernel::globalFree(h); h = 0; }
    }
    if (!h || !kernel::globalSize(h)) h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, u32(data.size()));
    if (!h) { setError(CDERR_MEMALLOCFAILURE); return 0; }
    const FarPtr p = kernel::globalLock(h);
    if (!mem::valid(p, u32(data.size()), true)) { setError(CDERR_MEMLOCKFAILURE); return 0; }
    std::memcpy(mem::ptr(p, u32(data.size())), data.data(), data.size());
    kernel::globalUnlock(h);
    mem::wr16(field, h);
    return h;
}
std::vector<u8> devNames(bool toFile) {
    const std::string parts[] = {gdi::kPrinterDriver, gdi::kPrinterName, toFile ? "FILE:" : gdi::kPrinterPort};
    std::vector<u8> d(8);
    for (int i = 0; i < 3; i++) {
        d[size_t(i) * 2] = u8(d.size());
        d[size_t(i) * 2 + 1] = u8(d.size() >> 8);
        d.insert(d.end(), parts[i].begin(), parts[i].end());
        d.push_back(0);
    }
    d[6] = u8(DN_DEFAULTPRN);
    return d;
}
// Settings the caller passed in a DEVMODE block; false when the handle is bad.
bool loadDevMode(u16 h, gdi::PrintSetup& s) {
    if (!h) return true;
    const FarPtr p = kernel::globalLock(h);
    if (!p) return false;
    const u32 n = std::min<u32>(kernel::globalSize(h), 0xFFFF);
    // A block of another printer driver still says which paper and orientation were wanted.
    if (n && mem::valid(p, n)) gdi::decodeDevMode(mem::ptr(p, n), n, s);
    kernel::globalUnlock(h);
    return true;
}

bool finish(FarPtr lp, Job& j) {
    u32 flags = mem::rd32(lp + pd::kFlags);
    const bool setupOnly = flags & PD_PRINTSETUP, driverCopies = flags & PD_USEDEVMODECOPIES;
    gdi::PrintSetup s = j.setup;
    s.copies = driverCopies ? j.copies : 1;
    std::vector<u8> mode(kDevModeSize);
    gdi::encodeDevMode(s, mode.data());
    if (!storeBlock(lp + pd::kDevMode, mode) || !storeBlock(lp + pd::kDevNames, devNames(j.toFile))) return false;
    gdi::printSetup() = s;
    if (setupOnly) {
        // The next job still shows the print panel: only paper and orientation were chosen.
        gdi::printSetup().confirmed = false;
    } else if (!(flags & PD_RETURNDEFAULT)) {
        gdi::printSetup().confirmed = true;
        flags &= ~u32(PD_SELECTION | PD_PAGENUMS | PD_COLLATE | PD_PRINTTOFILE);
        if (j.selection) flags |= PD_SELECTION;
        else if (!j.all) flags |= PD_PAGENUMS;
        if (j.collate) flags |= PD_COLLATE;
        if (j.toFile) flags |= PD_PRINTTOFILE;
        mem::wr32(lp + pd::kFlags, flags);
        if (!j.all && !j.selection) { mem::wr16(lp + pd::kFrom, u16(j.from)); mem::wr16(lp + pd::kTo, u16(j.to)); }
        mem::wr16(lp + pd::kCopies, u16(driverCopies ? 1 : j.copies));
    }
    if (flags & (PD_RETURNDC | PD_RETURNIC)) {
        api::Scratch driver{std::string_view(gdi::kPrinterDriver)}, device{std::string_view(gdi::kPrinterName)}, port{std::string_view(j.toFile ? "FILE:" : gdi::kPrinterPort)}, dm(kDevModeSize);
        std::memcpy(mem::ptr(dm, kDevModeSize), mode.data(), mode.size());
        const u16 dc = u16(guest::call("GDI", flags & PD_RETURNDC ? "CREATEDC" : "CREATEIC", api::Args().p(driver).p(device).p(port).p(dm)));
        if (!dc) { setError(PDERR_CREATEICFAILURE); return false; }
        mem::wr16(lp + pd::kDC, dc);
    }
    return true;
}

// ---- the Mac panels ------------------------------------------------------------------------------
// nullopt = no panel available, else whether the user accepted.
std::optional<bool> nativePanel(HWND16 owner, bool setupOnly, Job& j, int lo, int hi) {
    PrintDialogReq r;
    r.owner = panelOwner(owner);
    r.setupOnly = setupOnly;
    r.landscape = j.setup.landscape;
    r.paperWpt = j.setup.paperWpt;
    r.paperHpt = j.setup.paperHpt;
    r.printer = j.setup.printer;
    r.copies = j.copies;
    r.collate = j.collate;
    r.allPages = j.all;
    r.minPage = lo;
    r.maxPage = hi;
    r.fromPage = j.from;
    r.toPage = j.to;
    if (!platform().printDialog(r)) return std::nullopt;
    if (!r.ok) return false;
    j.setup.landscape = r.landscape;
    j.setup.paperWpt = r.paperWpt;
    j.setup.paperHpt = r.paperHpt;
    j.setup.printer = r.printer;
    if (setupOnly) return true;
    j.copies = std::clamp(r.copies, 1, 999);
    j.collate = r.collate;
    j.all = r.allPages;
    if (!j.all) { j.from = r.fromPage; j.to = std::max(r.fromPage, r.toPage); }
    j.toFile = false;
    return true;
}

// ---- the emulated dialogs ------------------------------------------------------------------------
struct PaperName { u16 id; const char* name; };
constexpr PaperName kPapers[] = {{DMPAPER_LETTER, "Letter 8 1/2 x 11 in"}, {DMPAPER_LEGAL, "Legal 8 1/2 x 14 in"}, {DMPAPER_EXECUTIVE, "Executive 7 1/4 x 10 1/2 in"},
                                 {DMPAPER_TABLOID, "Tabloid 11 x 17 in"}, {DMPAPER_A3, "A3 297 x 420 mm"}, {DMPAPER_A4, "A4 210 x 297 mm"}, {DMPAPER_A5, "A5 148 x 210 mm"},
                                 {DMPAPER_B5, "B5 182 x 257 mm"}, {DMPAPER_ENV_10, "Envelope #10 4 1/8 x 9 1/2 in"}, {DMPAPER_ENV_DL, "Envelope DL 110 x 220 mm"}};
bool applyPaper(gdi::PrintSetup& s, u16 id) {
    u8 b[kDevModeSize];
    gdi::encodeDevMode(s, b);
    const u32 fields = DM_PAPERSIZE;
    b[40] = u8(fields); b[41] = u8(fields >> 8); b[42] = b[43] = 0;
    b[46] = u8(id); b[47] = u8(id >> 8);
    return gdi::decodeDevMode(b, sizeof b, s);
}
std::string printerLine() { return std::string(gdi::kPrinterName) + " on " + gdi::kPrinterPort; }

class SetupDialog : public Dialog, public ControlHost {
public:
    gdi::PrintSetup setup;
    u32 flags = 0;

    bool init() override {
        if (!(flags & PD_SHOWHELP)) hide(pshHelp);
        hide(psh1);                                // "Options": there is one driver and it has none
        const std::string printer = printerLine();
        setText(stc1, "(currently " + printer + ")");
        sendStr(cmb1, CB_ADDSTRING, 0, printer);
        send(cmb1, CB_SETCURSEL, 0);
        checkRadio(rad3, rad4, rad3);
        gdi::PrintSetup probe = setup;
        int sel = -1;
        for (const PaperName& p : kPapers) {
            const u16 i = u16(sendStr(cmb2, CB_INSERTSTRING, 0xFFFF, p.name));
            if (applyPaper(probe, p.id) && std::fabs(probe.paperWpt - setup.paperWpt) < 3 && std::fabs(probe.paperHpt - setup.paperHpt) < 3) sel = i;
        }
        if (sel < 0) {
            const std::string own = "Current " + std::to_string(std::lround(setup.paperWpt * 25.4 / 72)) + " x " + std::to_string(std::lround(setup.paperHpt * 25.4 / 72)) + " mm";
            sel = u16(sendStr(cmb2, CB_INSERTSTRING, 0xFFFF, own));
        }
        send(cmb2, CB_SETCURSEL, u16(sel));
        sendStr(cmb3, CB_ADDSTRING, 0, "Automatic");
        send(cmb3, CB_SETCURSEL, 0);
        checkRadio(rad1, rad2, setup.landscape ? rad2 : rad1);
        subclass(*this, ico1, kWantArrows);
        return true;
    }
    void command(u16 id, u16 code) override {
        switch (id) {
        case rad1: case rad2:
            setup.landscape = checked(rad2);
            if (HWND16 c = item(ico1)) user::invalidate(c, nullptr, true);
            break;
        case cmb2:
            if (code == CBN_SELCHANGE) {
                const s16 i = s16(send(cmb2, CB_GETCURSEL));
                if (i >= 0 && size_t(i) < std::size(kPapers)) applyPaper(setup, kPapers[i].id);
                if (HWND16 c = item(ico1)) user::invalidate(c, nullptr, true);
            }
            break;
        case IDOK: setup.landscape = checked(rad2); end(1); break;
        default: break;
        }
    }
    // The picture of the page next to the orientation buttons.
    std::optional<u32> controlMessage(HWND16 ctl, u16 id, u16 msg, u16, u32) override {
        if (id != ico1 || (msg != WM_PAINT && msg != WM_ERASEBKGND)) return std::nullopt;
        if (msg == WM_ERASEBKGND) return 1;
        user::PaintScope ps(ctl);
        user::Wnd* w = user::wnd(ctl);
        if (!w) return 0;
        const Rect r{0, 0, w->client.w(), w->client.h()};
        gdi::fillRect(ps.dc, r, gdi::sysColorBrush(COLOR_BTNFACE));
        const double pw = setup.landscape ? setup.paperHpt : setup.paperWpt, ph = setup.landscape ? setup.paperWpt : setup.paperHpt;
        const double k = std::min(r.w() / pw, r.h() / ph);
        const int pxw = std::max(6, int(pw * k)), pxh = std::max(6, int(ph * k)), x = (r.w() - pxw) / 2, y = (r.h() - pxh) / 2;
        const Rect page{x, y, x + pxw, y + pxh};
        gdi::fillRectColor(ps.dc, page, 0xFFFFFF);
        gdi::frameRect(ps.dc, page, gdi::sysColorBrush(COLOR_GRAYTEXT));
        for (int ly = page.top + 5; ly < page.bottom - 4; ly += 4) gdi::fillRectColor(ps.dc, {page.left + 4, ly, page.right - 4, ly + 1}, 0xC0C0C0);
        return 0;
    }
};

std::vector<u8> setupTemplate() {
    user::DlgBuilder b("Print Setup", 0, 0, 268, 130, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("BUTTON", "Printer", grp1, 8, 4, 190, 60, BS_GROUPBOX | WS_GROUP)
        .item("BUTTON", "&Default Printer", rad3, 14, 15, 90, 11, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP)
        .item("STATIC", "", stc1, 24, 27, 168, 9, SS_LEFT | SS_NOPREFIX | WS_GROUP)
        .item("BUTTON", "&Specific Printer:", rad4, 14, 38, 90, 11, BS_AUTORADIOBUTTON | WS_GROUP)
        .item("COMBOBOX", "", cmb1, 24, 49, 166, 60, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Orientation", grp2, 8, 70, 86, 52, BS_GROUPBOX | WS_GROUP)
        .item("BUTTON", "Po&rtrait", rad1, 46, 84, 44, 11, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "&Landscape", rad2, 46, 99, 46, 11, BS_AUTORADIOBUTTON)
        .item("STATIC", "", ico1, 14, 81, 28, 36, SS_LEFT | WS_GROUP)
        .item("BUTTON", "Paper", grp3, 100, 70, 160, 52, BS_GROUPBOX | WS_GROUP)
        .item("STATIC", "Si&ze:", stc2, 106, 86, 26, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb2, 134, 84, 120, 90, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("STATIC", "S&ource:", stc3, 106, 104, 28, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb3, 134, 102, 120, 60, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "OK", IDOK, 208, 8, 52, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 208, 26, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Options...", psh1, 208, 44, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 208, 44, 52, 14, BS_PUSHBUTTON | WS_TABSTOP);
    return b.build();
}

Custom customFor(FarPtr lp, bool setup) {
    const u32 f = mem::rd32(lp + pd::kFlags);
    Custom c;
    c.owner = mem::rd16(lp + pd::kOwner);
    c.params = lp;
    c.enableHook = f & (setup ? PD_ENABLESETUPHOOK : PD_ENABLEPRINTHOOK);
    c.byName = f & (setup ? PD_ENABLESETUPTEMPLATE : PD_ENABLEPRINTTEMPLATE);
    c.byHandle = f & (setup ? PD_ENABLESETUPTEMPLATEHANDLE : PD_ENABLEPRINTTEMPLATEHANDLE);
    c.hook = mem::rdFar(lp + (setup ? pd::kSetupHook : pd::kPrintHook));
    c.inst = mem::rd16(lp + pd::kInst);
    c.templateName = mem::rdFar(lp + (setup ? pd::kSetupName : pd::kPrintName));
    c.templateHandle = mem::rd16(lp + (setup ? pd::kSetupHandle : pd::kPrintHandle));
    return c;
}
// Page setup in whatever form the caller's flags call for; owner may be the print dialog.
bool runSetup(FarPtr lp, HWND16 owner, Job& j) {
    Custom c = customFor(lp, true);
    c.owner = owner;
    if (!checkCustom(c)) return false;
    if (!c.any()) if (const auto r = nativePanel(owner, true, j, 1, 1)) return *r;
    auto d = std::make_shared<SetupDialog>();
    d->setup = j.setup;
    d->flags = mem::rd32(lp + pd::kFlags);
    if (!runModal(d, c, setupTemplate(), kSetupProc)) return false;
    j.setup = d->setup;
    return true;
}

class PrintDialog : public Dialog, public ControlHost {
public:
    Job job;
    u32 flags = 0;
    int lo = 1, hi = 9999;

    bool init() override {
        if (!(flags & PD_SHOWHELP)) hide(pshHelp);
        showPrinter();
        if (flags & PD_NOSELECTION) enable(rad2, false);
        if (flags & PD_NOPAGENUMS) for (u16 id : {rad3, stc2, stc3, edt1, edt2}) enable(id, false);
        const bool selection = job.selection && !(flags & PD_NOSELECTION), pages = !job.all && !selection && !(flags & PD_NOPAGENUMS);
        checkRadio(rad1, rad3, selection ? rad2 : pages ? rad3 : rad1);
        for (u16 id : {edt1, edt2, edt3}) { send(id, EM_LIMITTEXT, 5); subclass(*this, id, kEditIntegerOnly); }
        if (job.havePages) { setText(edt1, std::to_string(job.from)); setText(edt2, std::to_string(job.to)); }
        setText(edt3, std::to_string(job.copies));
        if (flags & PD_HIDEPRINTTOFILE) hide(chx1);
        if (flags & PD_DISABLEPRINTTOFILE) enable(chx1, false);
        check(chx1, job.toFile);
        check(chx2, job.collate);
        const HWND16 first = item(selection ? rad2 : pages ? rad3 : rad1);
        if (first) user::setFocus(first);
        return !first;
    }
    void command(u16 id, u16 code) override {
        switch (id) {
        case edt1: case edt2:
            // Typing a page number means that range.
            if (code == EN_CHANGE && ready_ && !text(id).empty()) checkRadio(rad1, rad3, rad3);
            break;
        case rad3:
            if (code == BN_CLICKED && checked(rad3) && text(edt1).empty()) focusOn(edt1);
            break;
        case psh1:
            if (runSetup(params, h, job) && alive()) showPrinter();
            break;
        case IDOK: ok(); break;
        default: break;
        }
        ready_ = true;
    }
    std::optional<u32> controlMessage(HWND16, u16, u16, u16, u32) override { return std::nullopt; }

private:
    bool ready_ = false;

    void showPrinter() {
        setText(stc1, "Printer: " + printerLine() + (job.setup.landscape ? ", landscape" : ", portrait"));
        send(cmb1, CB_RESETCONTENT);
        u8 b[kDevModeSize];
        gdi::encodeDevMode(job.setup, b);
        sendStr(cmb1, CB_ADDSTRING, 0, std::to_string(b[58] | b[59] << 8) + " dpi");
        send(cmb1, CB_SETCURSEL, 0);
    }
    bool number(u16 id, int min, int max, int& out) {
        const std::string s = text(id);
        const int v = std::atoi(s.c_str());
        if (!s.empty() && v >= min && v <= max) { out = v; return true; }
        return false;
    }
    void ok() {
        job.selection = checked(rad2) && !(flags & PD_NOSELECTION);
        job.all = !job.selection && !checked(rad3);
        if (!job.all && !job.selection) {
            int from = 0, to = 0;
            const bool okFrom = number(edt1, lo, hi, from), okTo = text(edt2).empty() ? (to = hi, okFrom) : number(edt2, lo, hi, to);
            if (!okFrom || !okTo || to < from) {
                warn(okFrom && okTo ? "The first page must come before the last page." : "The pages must be between " + std::to_string(lo) + " and " + std::to_string(hi) + ".");
                if (alive()) focusOn(okFrom ? edt2 : edt1);
                return;
            }
            job.from = from;
            job.to = to;
        }
        if (item(edt3) && !number(edt3, 1, 999, job.copies)) { warn("The number of copies must be between 1 and 999."); if (alive()) focusOn(edt3); return; }
        job.collate = checked(chx2);
        job.toFile = checked(chx1);
        end(1);
    }
};

std::vector<u8> printTemplate() {
    constexpr u32 kNum = ES_LEFT | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP;
    user::DlgBuilder b("Print", 0, 0, 268, 124, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "", stc1, 8, 8, 190, 10, SS_LEFT | SS_NOPREFIX | WS_GROUP)
        .item("BUTTON", "Print Range", grp1, 8, 22, 190, 56, BS_GROUPBOX | WS_GROUP)
        .item("BUTTON", "&All", rad1, 14, 34, 60, 11, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "S&election", rad2, 14, 47, 60, 11, BS_AUTORADIOBUTTON)
        .item("BUTTON", "&Pages", rad3, 14, 60, 40, 11, BS_AUTORADIOBUTTON)
        .item("STATIC", "&From:", stc2, 62, 62, 24, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", edt1, 89, 60, 28, 12, kNum)
        .item("STATIC", "&To:", stc3, 124, 62, 18, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", edt2, 145, 60, 28, 12, kNum)
        .item("STATIC", "Print &Quality:", stc4, 8, 87, 48, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb1, 58, 85, 62, 50, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("STATIC", "&Copies:", stc5, 134, 87, 30, 9, SS_RIGHT | WS_GROUP)
        .item("EDIT", "", edt3, 168, 85, 28, 12, kNum)
        .item("BUTTON", "Print to Fi&le", chx1, 8, 105, 80, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Collate Cop&ies", chx2, 134, 105, 80, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "OK", IDOK, 208, 8, 52, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 208, 26, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Setup...", psh1, 208, 44, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 208, 62, 52, 14, BS_PUSHBUTTON | WS_TABSTOP);
    return b.build();
}
}  // namespace

u16 PrintDlg(FarPtr lp) {
    if (!checkStruct(lp, pd::kSize)) return 0;
    const u32 flags = mem::rd32(lp + pd::kFlags);
    mem::wr16(lp + pd::kDC, 0);
    const u16 hMode = mem::rd16(lp + pd::kDevMode), hNames = mem::rd16(lp + pd::kDevNames);
    Job j;
    j.setup = gdi::printSetup();
    j.setup.confirmed = false;
    j.setup.copies = 1;
    if (flags & PD_RETURNDEFAULT) {
        if (hMode || hNames) { setError(PDERR_RETDEFFAILURE); return 0; }
        return finish(lp, j);
    }
    if (!loadDevMode(hMode, j.setup)) { setError(CDERR_MEMLOCKFAILURE); return 0; }

    if (flags & PD_PRINTSETUP) return runSetup(lp, mem::rd16(lp + pd::kOwner), j) && finish(lp, j);

    const Custom c = customFor(lp, false);
    if (!checkCustom(c)) return 0;
    int lo = mem::rd16(lp + pd::kMin), hi = mem::rd16(lp + pd::kMax);
    const u16 from = mem::rd16(lp + pd::kFrom), to = mem::rd16(lp + pd::kTo);
    if (!(flags & PD_NOPAGENUMS)) {
        auto outside = [&](u16 v) { return v != kNoPage && (v < lo || v > hi); };
        if (lo > hi || ((flags & PD_PAGENUMS) && (outside(from) || outside(to)))) { setError(PDERR_INITFAILURE); return 0; }
    }
    if (hi <= lo && hi <= 1) hi = 9999;            // left empty by the program
    lo = std::max(lo, 1);
    hi = std::clamp(hi, lo, 9999);
    j.havePages = from && from != kNoPage && to && to != kNoPage;
    j.from = j.havePages ? std::clamp(int(from), lo, hi) : lo;
    j.to = j.havePages ? std::clamp(int(to), j.from, hi) : hi;
    j.selection = (flags & PD_SELECTION) && !(flags & PD_NOSELECTION);
    j.all = !(flags & PD_PAGENUMS) || (flags & PD_NOPAGENUMS);
    j.collate = flags & PD_COLLATE;
    j.toFile = (flags & PD_PRINTTOFILE) && !(flags & PD_HIDEPRINTTOFILE);
    j.copies = std::clamp(int(flags & PD_USEDEVMODECOPIES ? std::max<int>(j.setup.copies, mem::rd16(lp + pd::kCopies)) : mem::rd16(lp + pd::kCopies)), 1, 999);

    // The Mac panel knows no "Selection": a program that asks for it first gets the dialog that has it.
    if (!c.any() && !j.selection) {
        if (const auto r = nativePanel(c.owner, false, j, lo, hi)) {
            if (!*r) return 0;
            if (flags & PD_NOPAGENUMS) j.all = true;
            return finish(lp, j);
        }
    }
    auto d = std::make_shared<PrintDialog>();
    d->job = j;
    d->flags = flags;
    d->lo = lo;
    d->hi = hi;
    if (!runModal(d, c, printTemplate(), kPrintProc)) return 0;
    return finish(lp, d->job);
}
}  // namespace commdlg
