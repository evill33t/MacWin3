// Runs the emulated common dialogs with the documented hook and template protocol, and contains the Find
// and Replace dialogs, which exist in this form only.
#include "ext/commdlg_internal.h"

#include <map>

#include "common/log.h"

namespace commdlg {

// ---- controls ------------------------------------------------------------------------------------
HWND16 Dialog::item(u16 id) const {
    user::Wnd* w = user::wnd(h);
    user::Wnd* c = w ? user::childFromId(w, id) : nullptr;
    return c ? c->h : 0;
}
std::string Dialog::itemText(u16 id, u16 getTextMsg, u16 index) const {
    const HWND16 c = item(id);
    if (!c) return {};
    const s32 len = s32(user::sendMsg(c, getTextMsg == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN, index, 0));
    if (len <= 0) return {};
    api::Scratch buf(u32(len) + 2);
    if (s32(user::sendMsg(c, getTextMsg, index, buf.ptr().v)) < 0) return {};
    return mem::str(buf);
}
void Dialog::hide(u16 id) const {
    const HWND16 c = item(id);
    if (!c) return;
    user::enableWindow(c, false);
    user::showWindow(c, SW_HIDE);
}
void Dialog::focusOn(u16 id) const {
    const HWND16 c = item(id);
    if (!c) return;
    user::setFocus(c);
    if (user::sendMsg(c, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL) user::sendMsg(c, EM_SETSEL, 0, make32(0, 0x7FFF));
}
void Dialog::warn(const std::string& s) const {
    user::messageBox(h, s, alive() ? user::windowText(h) : std::string(), MB_OK | MB_ICONEXCLAMATION);
}

void Dialog::drawEntry(FarPtr d, const HostImage* icon, int indent, std::optional<u32> swatch) const {
    const u16 type = mem::rd16(d), id = mem::rd16(d + 2), index = mem::rd16(d + 4), action = mem::rd16(d + 6), state = mem::rd16(d + 8);
    const HWND16 ctl = mem::rd16(d + 10);
    const HDC16 dc = mem::rd16(d + 12);
    const Rect r = mem::rdRect(d + 14);
    if (index == 0xFFFF || action == ODA_FOCUS) return;
    const bool combo = type == ODT_COMBOBOX, selected = state & ODS_SELECTED;
    const std::string s = itemText(id, combo ? CB_GETLBTEXT : LB_GETTEXT, index);
    if (!alive()) return;
    const bool focused = user::focus() == ctl;
    user::Wnd* cw = user::wnd(ctl);
    const bool popup = combo && cw && (cw->style & 3) != CBS_SIMPLE;       // rows of a pop-up list, not of one that is always open
    // The list has painted its background only when it draws everything.
    if (action != ODA_DRAWENTIRE) {
        if (combo) gdi::fillRect(dc, r, gdi::sysColorBrush(COLOR_WINDOW));
        else user::paintFieldBack(ctl, dc, focused, gdi::sysColorBrush(COLOR_WINDOW), r);
    }
    u32 color = gdi::sysColor(state & ODS_DISABLED ? COLOR_GRAYTEXT : COLOR_WINDOWTEXT);
    if (selected) {
        gdi::PartState ps;
        ps.focused = focused || popup;
        ps.windowActive = popup || (focused && user::activeWindow() == h);
        gdi::drawPart(dc, popup ? gdi::Part::MenuSelection : gdi::Part::SelectionRow, ps, popup ? r : Rect{r.left + 2, r.top, r.right - 2, r.bottom});
        if (ps.windowActive) color = gdi::sysColor(COLOR_HIGHLIGHTTEXT);
    }
    int x = r.left + 5 + indent;
    if (icon) { gdi::drawImage(dc, x, r.top + (r.h() - 16) / 2, 16, 16, *icon); x += 20; }
    if (swatch) {
        const Rect box{x, r.top + 3, x + 20, r.bottom - 3};
        gdi::fillRectColor(dc, box, *swatch);
        gdi::frameRect(dc, box, gdi::sysColorBrush(COLOR_GRAYTEXT));
        x += 26;
    }
    const int oldMode = gdi::setBkMode(dc, 1);
    const u32 oldColor = gdi::setTextColor(dc, color);
    gdi::textOut(dc, x, r.top + (r.h() - gdi::fontInfo(dc).height) / 2, s, &r);
    gdi::setTextColor(dc, oldColor);
    gdi::setBkMode(dc, oldMode);
}

// ---- registered messages -------------------------------------------------------------------------
u16 registered(const char* name) {
    static std::map<std::string, u16> known;
    u16& m = known[name];
    if (!m) { api::Scratch s{std::string_view(name)}; m = u16(guest::call("USER", "REGISTERWINDOWMESSAGE", api::Args().p(s))); }
    return m;
}

// ---- dispatch ------------------------------------------------------------------------------------
namespace {
struct Pending { HTASK16 task; std::shared_ptr<Dialog> dlg; };
std::vector<Pending> g_pending;                    // being created, window not known yet
std::map<HWND16, std::shared_ptr<Dialog>> g_open;

std::shared_ptr<Dialog> lookup(HWND16 h) {
    auto it = g_open.find(h);
    if (it != g_open.end()) return it->second;
    Task* t = sched::cur();
    for (size_t i = g_pending.size(); i-- > 0;)
        if (t && g_pending[i].task == t->h) {
            auto d = g_pending[i].dlg;
            g_pending.erase(g_pending.begin() + long(i));
            d->h = h;
            return g_open[h] = d;
        }
    return nullptr;
}
// Removes what is left when creation fails before the window exists or the task dies meanwhile.
struct PendingScope {
    std::shared_ptr<Dialog> d;
    explicit PendingScope(std::shared_ptr<Dialog> x) : d(std::move(x)) { g_pending.push_back({sched::cur()->h, d}); }
    ~PendingScope() { std::erase_if(g_pending, [&](const Pending& p) { return p.dlg == d; }); }
};
void prune() { std::erase_if(g_open, [](const auto& e) { return !user::wnd(e.first); }); }
}  // namespace

Dialog* dialogOf(HWND16 h) {
    auto it = g_open.find(h);
    return it == g_open.end() ? nullptr : it->second.get();
}

u16 dialogProc(u16 h, u16 msg, u16 wp, u32 lp) {
    const std::shared_ptr<Dialog> d = lookup(h);
    if (!d) return 0;
    if (msg == WM_INITDIALOG) {
        bool focus = d->init();
        if (!d->alive()) return 0;
        d->ready = true;             // notifications caused by init() are not the hook's business
        if (d->hook) {
            focus = lo16(d->callHook(WM_INITDIALOG, wp, d->params.v));
            d->hookShows = !focus;
        }
        return focus;
    }
    u16 result = 0;
    // Two messages come before WM_INITDIALOG; an owner-drawn control the program added needs the second one.
    if (d->hook && (d->ready || msg == WM_SETFONT || msg == WM_MEASUREITEM)) result = lo16(d->callHook(msg, wp, lp));
    if (msg == WM_NCDESTROY) { g_open.erase(h); return result; }
    if (result || !d->alive()) return result;
    if (msg != WM_COMMAND) return d->message(msg, wp, lp);
    switch (wp) {
    case IDCANCEL: d->cancel(); break;
    case IDABORT: d->end(s16(lo16(lp))); break;    // how a hook closes the dialog: PostMessage(IDABORT, result)
    case pshHelp:
        if (user::wnd(d->owner)) user::sendMsg(d->owner, registered("commdlg_help"), h, d->params.v);
        break;
    default: d->command(wp, hi16(lp)); break;
    }
    return 1;
}

// ---- templates -----------------------------------------------------------------------------------
bool checkStruct(FarPtr p, u32 size) {
    setError(0);
    if (!p.sel() || !mem::valid(p, size, true)) {
        setError(p.sel() && mem::valid(p, 4) && mem::rd32(p) != size ? CDERR_STRUCTSIZE : CDERR_INITIALIZATION);
        return false;
    }
    if (mem::rd32(p) != size) { setError(CDERR_STRUCTSIZE); return false; }
    return true;
}
bool checkCustom(const Custom& c) {
    u16 e = 0;
    if (c.owner && !user::wnd(c.owner)) e = CDERR_DIALOGFAILURE;
    else if (c.enableHook && !c.hook) e = CDERR_NOHOOK;
    else if (c.byName && !c.templateName) e = CDERR_NOTEMPLATE;
    else if (c.byName && !c.inst) e = CDERR_NOHINSTANCE;
    else if (c.byHandle && !c.byName && !c.templateHandle) e = CDERR_NOTEMPLATE;
    setError(e);
    return !e;
}
std::optional<Template> chooseTemplate(const Custom& c, const std::vector<u8>& standard) {
    Task* t = sched::cur();
    if (c.byName) {
        const ResId id = ResId::fromGuest(c.templateName);
        const kernel::ResView v = kernel::findResource(c.inst, ::RT_DIALOG, id);
        if (!v) { WARN("commdlg", "dialog template %s not found", id.debug().c_str()); setError(CDERR_FINDRESFAILURE); return std::nullopt; }
        return Template{std::vector<u8>(v.data, v.data + v.size), c.inst};
    }
    if (c.byHandle) {
        // Either GlobalAlloc'd by the program or the result of LoadResource.
        FarPtr p = kernel::globalLock(c.templateHandle);
        const bool locked = bool(p);
        if (!p) p = FarPtr(guest::call("KERNEL", "LOCKRESOURCE", api::Args().w(c.templateHandle)));
        const u32 n = locked ? std::min<u32>(kernel::globalSize(c.templateHandle), 0xFFF0) : guest::room(p, 0xFFF0);
        if (!p || n < 18 || !mem::valid(p, n)) { if (locked) kernel::globalUnlock(c.templateHandle); setError(CDERR_LOCKRESFAILURE); return std::nullopt; }
        const u8* b = mem::ptr(p, n);
        Template out{std::vector<u8>(b, b + n), t->hInst};
        if (locked) kernel::globalUnlock(c.templateHandle);
        return out;
    }
    return Template{standard, t->hInst};
}

namespace {
bool prepare(Dialog& d, const Custom& c) {
    d.owner = c.owner;
    d.params = c.params;
    d.hook = c.enableHook ? c.hook : FarPtr();
    prune();
    return true;
}
}  // namespace
u16 runModal(std::shared_ptr<Dialog> d, const Custom& c, const std::vector<u8>& standard, u16 procOrdinal) {
    const auto t = chooseTemplate(c, standard);
    if (!t || !prepare(*d, c)) return 0;
    s16 r;
    {
        PendingScope pending(d);
        r = user::dialogBox(t->inst, t->bytes.data(), u32(t->bytes.size()), c.owner, api::lookup("COMMDLG", procOrdinal), c.params.v);
    }
    if (d->h) g_open.erase(d->h);
    if (r == -1) { if (!lastError()) setError(CDERR_DIALOGFAILURE); return 0; }
    return u16(r);
}
HWND16 openModeless(std::shared_ptr<Dialog> d, const Custom& c, const std::vector<u8>& standard, u16 procOrdinal) {
    const auto t = chooseTemplate(c, standard);
    if (!t || !prepare(*d, c)) return 0;
    PendingScope pending(d);
    const HWND16 h = user::createDialog(t->inst, t->bytes.data(), u32(t->bytes.size()), c.owner, api::lookup("COMMDLG", procOrdinal), c.params.v);
    if (!h) { if (d->h) g_open.erase(d->h); setError(CDERR_DIALOGFAILURE); }
    // Templates of programs are not always WS_VISIBLE (Cardfile). The library shows the dialog, unless a hook that
    // answered WM_INITDIALOG with FALSE took over that job.
    else if (user::Wnd* w = user::wnd(h); w && !w->visible() && !d->hookShows) {
        user::showWindow(h, SW_SHOWNORMAL);
        if (user::wnd(h)) user::updateWindow(h);
    }
    return h;
}

HostWin panelOwner(HWND16 owner) {
    user::cancelModes();
    Task* me = sched::cur();
    user::forEachTopLevel([&](user::Wnd* t) { if (t->task == me && t->visible()) user::paintPending(t); });
    user::flushPresents();
    user::Wnd* w = user::wnd(owner);
    user::Wnd* top = w ? user::topLevel(w) : nullptr;
    return top && top->visible() ? top->host : 0;
}

// ---- subclassing ---------------------------------------------------------------------------------
namespace {
std::map<HWND16, FarPtr> g_subclassed;             // original procedures
}
void subclass(const Dialog& d, u16 id, u16 procOrdinal) {
    const HWND16 h = d.item(id);
    if (!h || g_subclassed.count(h)) return;
    user::Wnd* w = user::wnd(h);
    g_subclassed[h] = w->proc;
    w->proc = api::lookup("COMMDLG", procOrdinal);
    // Templates made for the original DLL often hide the statics that only mark where something is painted.
    if (procOrdinal == kWantArrows && !(w->style & WS_VISIBLE)) user::showWindow(h, SW_SHOWNA);
}
u32 subclassProc(u16 h, u16 msg, u16 wp, u32 lp) {
    auto it = g_subclassed.find(h);
    const FarPtr old = it == g_subclassed.end() ? FarPtr() : it->second;
    if (msg == WM_NCDESTROY) g_subclassed.erase(h);
    user::Wnd* w = user::wnd(h);
    if (old && w && w->parent)
        if (auto* host = dynamic_cast<ControlHost*>(dialogOf(w->parent->h)))
            if (auto r = host->controlMessage(h, w->id, msg, wp, lp)) return *r;
    return old ? user::callProc(old, h, msg, wp, lp) : user::defWindowProc(h, msg, wp, lp);
}

// ---- Find and Replace ----------------------------------------------------------------------------
namespace {
namespace fr { constexpr int kOwner = 4, kInst = 6, kFlags = 8, kFind = 12, kReplace = 16, kFindLen = 20, kReplaceLen = 22, kHook = 28, kTemplate = 32, kSize = 36; }

class FindDialog : public Dialog {
public:
    bool replace = false;

    bool init() override {
        const u32 f = mem::rd32(params + fr::kFlags);
        setText(edt1, guest::str(mem::rdFar(params + fr::kFind)));
        if (replace) setText(edt2, guest::str(mem::rdFar(params + fr::kReplace)));
        const u16 findLen = mem::rd16(params + fr::kFindLen), replaceLen = mem::rd16(params + fr::kReplaceLen);
        send(edt1, EM_LIMITTEXT, u16(findLen - 1));
        if (replace && replaceLen) send(edt2, EM_LIMITTEXT, u16(replaceLen - 1));
        check(chx1, f & FR_WHOLEWORD);
        check(chx2, f & FR_MATCHCASE);
        checkRadio(rad1, rad2, f & FR_DOWN ? rad2 : rad1);
        if (f & FR_NOWHOLEWORD) enable(chx1, false);
        if (f & FR_NOMATCHCASE) enable(chx2, false);
        if (f & FR_NOUPDOWN) { enable(rad1, false); enable(rad2, false); enable(grp1, false); }
        if (f & FR_HIDEWHOLEWORD) hide(chx1);
        if (f & FR_HIDEMATCHCASE) hide(chx2);
        if (f & FR_HIDEUPDOWN) { hide(rad1); hide(rad2); hide(grp1); }
        if (!(f & FR_SHOWHELP)) hide(pshHelp);
        enableButtons();
        return true;
    }
    void command(u16 id, u16 code) override {
        switch (id) {
        case edt1: if (code == EN_CHANGE) enableButtons(); break;
        case IDOK: notify(FR_FINDNEXT); break;
        case psh1: if (replace) notify(FR_REPLACE); break;
        case psh2: if (replace) notify(FR_REPLACEALL); break;
        default: break;
        }
    }
    void cancel() override { end(0); }
    void end(s16) override {                       // the structure may be gone after the notification
        if (ended_) return;
        ended_ = true;
        const HWND16 me = h;
        const HWND16 o = owner;
        if (alive()) user::showWindow(me, SW_HIDE);
        if (valid()) store(FR_DIALOGTERM);
        if (user::wnd(o)) user::sendMsg(o, registered("commdlg_FindReplace"), 0, params.v);
        if (user::wnd(me)) user::destroyWindow(me);
    }

private:
    bool ended_ = false;

    bool valid() const { return mem::valid(params, fr::kSize, true) && mem::rd32(params) == fr::kSize; }
    void enableButtons() const {
        const bool any = !text(edt1).empty();
        enable(IDOK, any);
        enable(psh1, any);
        enable(psh2, any);
    }
    void store(u32 action) const {
        u32 f = mem::rd32(params + fr::kFlags) & ~u32(FR_FINDNEXT | FR_REPLACE | FR_REPLACEALL | FR_DIALOGTERM | FR_DOWN | FR_WHOLEWORD | FR_MATCHCASE);
        // A dialog without direction buttons searches forwards.
        if (!item(rad2) || checked(rad2)) f |= FR_DOWN;
        if (checked(chx1)) f |= FR_WHOLEWORD;
        if (checked(chx2)) f |= FR_MATCHCASE;
        mem::wr32(params + fr::kFlags, f | action);
    }
    void notify(u32 action) {
        if (!valid()) { cancel(); return; }
        const std::string what = text(edt1);
        if (what.empty()) return;
        const FarPtr find = mem::rdFar(params + fr::kFind), with = mem::rdFar(params + fr::kReplace);
        if (const u32 cap = guest::room(find, mem::rd16(params + fr::kFindLen))) mem::putStr(find, what, cap);
        if (replace)
            if (const u32 cap = guest::room(with, mem::rd16(params + fr::kReplaceLen))) mem::putStr(with, text(edt2), cap);
        store(action);
        if (user::wnd(owner)) user::sendMsg(owner, registered("commdlg_FindReplace"), 0, params.v);
    }
};

std::vector<u8> findTemplate() {
    user::DlgBuilder b("Find", 30, 60, 246, 66, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "Fi&nd What:", 0xFFFF, 8, 10, 44, 9, SS_LEFT | WS_GROUP)
        .item("EDIT", "", edt1, 54, 8, 122, 12, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Match &Whole Word Only", chx1, 8, 32, 96, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Match &Case", chx2, 8, 46, 96, 11, BS_AUTOCHECKBOX | WS_TABSTOP)
        .item("BUTTON", "Direction", grp1, 108, 25, 68, 34, BS_GROUPBOX | WS_GROUP)
        .item("BUTTON", "&Up", rad1, 113, 40, 26, 11, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "&Down", rad2, 141, 40, 32, 11, BS_AUTORADIOBUTTON)
        .item("BUTTON", "&Find Next", IDOK, 186, 7, 52, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 186, 25, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 186, 45, 52, 14, BS_PUSHBUTTON | WS_TABSTOP);
    return b.build();
}
std::vector<u8> replaceTemplate() {
    user::DlgBuilder b("Replace", 30, 50, 246, 86, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "Fi&nd What:", 0xFFFF, 8, 10, 50, 9, SS_LEFT | WS_GROUP)
        .item("EDIT", "", edt1, 62, 8, 114, 12, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP)
        .item("STATIC", "Re&place With:", 0xFFFF, 8, 28, 52, 9, SS_LEFT | WS_GROUP)
        .item("EDIT", "", edt2, 62, 26, 114, 12, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Match &Whole Word Only", chx1, 8, 48, 110, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Match &Case", chx2, 8, 62, 110, 11, BS_AUTOCHECKBOX | WS_TABSTOP)
        .item("BUTTON", "&Find Next", IDOK, 186, 7, 52, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "&Replace", psh1, 186, 25, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "Replace &All", psh2, 186, 43, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "Cancel", IDCANCEL, 186, 61, 52, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 124, 61, 52, 14, BS_PUSHBUTTON | WS_TABSTOP);
    return b.build();
}

u16 findReplace(FarPtr lp, bool replace) {
    if (!checkStruct(lp, fr::kSize)) return 0;
    const u32 f = mem::rd32(lp + fr::kFlags);
    Custom c;
    c.owner = mem::rd16(lp + fr::kOwner);
    c.params = lp;
    c.enableHook = f & FR_ENABLEHOOK;
    c.byName = f & FR_ENABLETEMPLATE;
    c.byHandle = f & FR_ENABLETEMPLATEHANDLE;
    c.hook = mem::rdFar(lp + fr::kHook);
    c.inst = c.templateHandle = mem::rd16(lp + fr::kInst);
    c.templateName = mem::rdFar(lp + fr::kTemplate);
    // Without an owner nobody would hear about the user's commands.
    if (!user::wnd(c.owner)) { setError(CDERR_DIALOGFAILURE); return 0; }
    if (!checkCustom(c)) return 0;
    const FarPtr find = mem::rdFar(lp + fr::kFind), with = mem::rdFar(lp + fr::kReplace);
    if (!guest::room(find, 1) || !mem::rd16(lp + fr::kFindLen) || (replace && (!guest::room(with, 1) || !mem::rd16(lp + fr::kReplaceLen)))) {
        setError(FRERR_BUFFERLENGTHZERO);
        return 0;
    }
    auto d = std::make_shared<FindDialog>();
    d->replace = replace;
    return openModeless(d, c, replace ? replaceTemplate() : findTemplate(), replace ? kReplaceProc : kFindProc);
}
}  // namespace
u16 FindText(FarPtr lp) { return findReplace(lp, false); }
u16 ReplaceText(FarPtr lp) { return findReplace(lp, true); }
}  // namespace commdlg
