// EDIT: single and multi line text fields with the Windows 3.1 message interface.
//
// The text is kept natively; multi line controls additionally mirror it into a block of the local heap
// of their data segment, because programs such as Notepad lock and resize that block directly
// (EM_GETHANDLE / EM_SETHANDLE).
#include <algorithm>

#include "user/controls.h"
#include "user/edit_layout.h"

namespace user {
namespace {
constexpr u32 kErr = 0xFFFFFFFFu;
constexpr int kMaxText = 0xFFFE;
constexpr u16 kDragTimer = 0x7E02;
constexpr u8 kBullet = 0x95;

enum class CharClass { Space, Word, Punct };
CharClass classOf(u8 c) {
    if (c <= ' ' || c == 0xA0) return CharClass::Space;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0xC0 || c == 0x8A || c == 0x9A || c == 0x8C ||
        c == 0x9C || c == 0x9F || c == 0x92)
        return CharClass::Word;
    return CharClass::Punct;
}

class Edit : public Ctl {
public:
    static constexpr Kind kKind = Kind::Edit;
    explicit Edit(HWND16 hw) : Ctl(kKind, hw) {}
    u32 proc(u16 msg, u16 wp, u32 lp);
    HWND16 combo = 0;

private:
    std::string text_;
    EditLayout lay_;
    int anchor_ = 0, caret_ = 0;
    bool eol_ = false;               // caret shown at the end of a soft-wrapped line
    int top_ = 0, xoff_ = 0;
    int wantX_ = -1;                 // column kept while moving up and down
    Rect fmt_, custom_;
    bool hasCustom_ = false;
    int lineH_ = 16, avgW_ = 7;
    int limit_ = 32767;
    bool modified_ = false, readOnly_ = false, focused_ = false, inDialog_ = false;
    bool ready_ = false, fmtLines_ = false;
    u8 passChar_ = 0;
    FarPtr breakProc_;

    // caret bookkeeping
    bool haveCaret_ = false, caretHidden_ = false;

    // mouse
    bool drag_ = false;
    int dragUnit_ = 0;               // 0 characters, 1 words, 2 paragraphs
    int unitA_ = 0, unitB_ = 0;      // the unit first clicked
    u32 dblAt_ = 0;
    Point dblPt_;
    u16 timer_ = 0;

    struct UndoRec {
        bool valid = false, typing = false, erasing = false;
        int pos = 0, inserted = 0;
        std::string removed;
    } undo_;

    bool breaking_ = false;          // the program's word break procedure is running

    // text block in the program's local heap
    u16 hText_ = 0;
    bool exposed_ = false;

    bool multi() const { return style() & ES_MULTILINE; }
    bool wraps() const { return multi() && !(style() & (ES_AUTOHSCROLL | WS_HSCROLL)); }
    int size() const { return int(text_.size()); }
    int selMin() const { return std::min(anchor_, caret_); }
    int selMax() const { return std::max(anchor_, caret_); }
    bool hasSel() const { return anchor_ != caret_; }
    bool selShown() const { return hasSel() && (focused_ || (style() & ES_NOHIDESEL)); }
    int visibleLines() const { return std::max(1, fmt_.h() / lineH_); }
    int maxTop() const { return std::max(0, lay_.count() - visibleLines()); }

    void notify(u16 code) { if (alive() && ready_) notifyParent(h, code); }

    // layout
    void setupFont();
    void setupTabs(int count, FarPtr p);
    void computeFormat();
    void relayout();
    template <class F> auto layOut(F f);
    int caretLine() const;
    int lineX(int i) const;          // client x of the first character
    Point pointOf(int index, bool eol) const;
    int indexAt(Point p, bool* eol) const;
    int columnIndex(int line, int x, bool* eol) const;

    // local heap mirror
    u16 seg() const { Wnd* w = self(); return w ? w->hInst : u16(0); }
    std::string formatted() const;
    static std::string unformatted(std::string s);
    bool store(const std::string& t);
    void pull();
    std::string readBlock() const;

    // editing
    std::string filter(std::string s) const;
    bool replace(int a, int b, std::string_view ins, bool undoable);
    bool userReplace(int a, int b, std::string_view ins, bool typing, bool erasing);
    void insertUser(std::string s, bool typing);
    bool setText(std::string s, bool fromBlock);
    void undo();
    void emptyUndo() { undo_ = {}; }
    void eraseSelection() { if (hasSel()) userReplace(selMin(), selMax(), {}, false, false); }

    // selection and caret
    void setSel(int anchor, int caret, bool scroll, bool eol = false);
    void moveTo(int index, bool extend, bool eol = false);
    void scrollToCaret();
    void updateCaret();
    void hideCaret(bool hide);
    int wordLeft(int i) const;
    int wordRight(int i) const;
    int callBreak(int i, int code) const;
    void unitAround(int i, int unit, int& a, int& b) const;

    // view
    void setTop(int t, bool tell = true);
    void setXoff(int x, bool tell = true);
    void updateScroll();
    void updateParentScroll();
    int thumb(bool vertical) const;
    int maxX() const { return std::max(0, lay_.maxWidth() + avgW_ - fmt_.w()); }
    void redrawLines(int from, int to);  // inclusive; to = -1 for the rest of the view
    void paint(HDC16 dc, const Rect& area);
    void drawRun(HDC16 dc, int line, int x, int y, const Rect& clip) const;

    void onKeyDown(u16 vk, bool sys, u32 lp);
    void onChar(u8 c);
    void onScroll(bool vertical, u16 code, int pos);
    void onMouseDown(Point p, u16 keys, bool dbl);
    void onMouseMove(Point p);
    void endDrag();
    void contextMenu(Point p);
    void copy();
    void paste();
    u32 lineLength(s16 index) const;
};

// ---- font and geometry ---------------------------------------------------------------------------
void Edit::setupFont() {
    CtlDC dc(h, font);
    if (!dc) return;
    const gdi::FontInfo fi = gdi::fontInfo(dc);
    lineH_ = std::max(1, fi.height);
    avgW_ = std::max(1, fi.aveCharWidth);
    for (int c = 0; c < 256; c++) {
        const char ch = char(c);
        int w = 0, hh = 0;
        gdi::textExtent(dc, std::string_view(&ch, 1), w, hh);
        lay_.adv[c] = w;
    }
    lay_.adv['\r'] = lay_.adv['\n'] = lay_.adv['\r'] > 0 ? lay_.adv['\r'] : avgW_;
    // Character widths normally add up; otherwise ask GDI for every run.
    static const char kSample[] = "AVATo WAY, fi-ffl. Tyr 1147 'LT' jigging";
    const std::string_view sample(kSample, sizeof kSample - 1);
    const std::vector<int> p = gdi::caretPositions(dc, sample);
    bool additive = p.size() == sample.size() + 1;
    for (size_t i = 0, x = 0; additive && i < sample.size(); i++) {
        x += size_t(lay_.adv[u8(sample[i])]);
        additive = p[i + 1] == int(x);
    }
    if (additive) lay_.measure = nullptr;
    else lay_.measure = [this](std::string_view s) {
        CtlDC d(h, font);
        return d ? gdi::caretPositions(d, s) : std::vector<int>(s.size() + 1, 0);
    };
    if (lay_.tabs.empty()) lay_.defaultTab = 8 * dialogUnitX(dc);
}
void Edit::setupTabs(int count, FarPtr p) {
    CtlDC dc(h, font);
    const int unit = dc ? dialogUnitX(dc) : 8;
    lay_.tabs.clear();
    for (int i = 0; i < count && p; i++) lay_.tabs.push_back(mem::rd16(p + i * 2) * unit / 4);
    lay_.defaultTab = 8 * unit;
}
void Edit::computeFormat() {
    Wnd* w = self();
    if (!w) return;
    const Rect c{0, 0, w->client.w(), w->client.h()};
    if (hasCustom_ && multi()) { fmt_ = custom_; return; }
    const bool framed = nativeFramed(w);
    fmt_ = c;
    if (multi()) {
        // Content that fills its parent gets the same breathing room as a native text view.
        const bool content = !framed && w->parent && w->window.w() >= w->parent->client.w() && c.w() > 120;
        const int dx = framed ? 5 : content ? 6 : (w->style & WS_BORDER) ? 3 : 0, dy = framed ? 3 : content ? 4 : (w->style & WS_BORDER) ? 1 : 0;
        if (c.w() > 4 * dx) { fmt_.left += dx; fmt_.right -= dx; }
        if (c.h() > lineH_ + 2 * dy) { fmt_.top += dy; fmt_.bottom -= dy; }
    } else {
        const bool border = w->style & WS_BORDER;
        const int dx = !border ? 0 : c.w() < 36 ? 3 : 6;
        fmt_.left += dx;
        fmt_.right = std::max(fmt_.left + 1, fmt_.right - dx);
        if (border || c.h() < lineH_) fmt_.top = (c.h() - lineH_) / 2;
        fmt_.bottom = fmt_.top + lineH_;
    }
}
// Runs a function that brings lay_ up to date. The layout has to fit the text even when the word break procedure
// does not return, because the program keeps running after a Throw.
template <class F> auto Edit::layOut(F f) {
    try {
        return f();
    } catch (...) {
        lay_.wordBreak = nullptr;
        breakProc_ = {};
        lay_.rebuild(text_);
        anchor_ = std::min(anchor_, size());
        caret_ = std::min(caret_, size());
        top_ = std::min(top_, maxTop());
        throw;
    }
}
void Edit::relayout() {
    lay_.multi = multi();
    lay_.wrapWidth = wraps() ? std::max(1, fmt_.w() - 1) : 0;
    lay_.mask = passChar_ && !multi() ? (passChar_ == '*' ? kBullet : passChar_) : u8(0);
    if (breakProc_) {
        lay_.wordBreak = [this](std::string_view para, int i, int code) {
            breaking_ = true;
            struct Running { bool& on; ~Running() { on = false; } } running{breaking_};
            api::Scratch s(para);
            return int(s16(api::callFar(breakProc_, api::Args().p(s).w(u16(i)).w(u16(para.size())).w(u16(code)), {.ax = seg()})));
        };
    } else {
        lay_.wordBreak = nullptr;
    }
    layOut([&] { lay_.rebuild(text_); });
}
int Edit::caretLine() const {
    int l = lay_.lineOf(caret_);
    if (eol_ && l > 0 && lay_.line(l).start == caret_ && !lay_.line(l - 1).hard) l--;
    return l;
}
int Edit::lineX(int i) const {
    const u32 st = style();
    int x = fmt_.left;
    if (st & (ES_CENTER | ES_RIGHT)) {
        const int slack = fmt_.w() - 1 - lay_.line(i).width;
        if (slack > 0) x += (st & ES_CENTER) ? slack / 2 : slack;
    }
    return x - xoff_;
}
Point Edit::pointOf(int index, bool eol) const {
    int l = lay_.lineOf(index);
    if (eol && l > 0 && lay_.line(l).start == index && !lay_.line(l - 1).hard) l--;
    const EditLine& ln = lay_.line(l);
    const std::vector<int> p = lay_.positions(text_, ln);
    const size_t k = size_t(std::clamp(index - ln.start, 0, ln.end - ln.start));
    return {lineX(l) + p[k], fmt_.top + (l - top_) * lineH_};
}
int Edit::columnIndex(int line, int x, bool* eol) const {
    const EditLine& ln = lay_.line(line);
    const std::vector<int> p = lay_.positions(text_, ln);
    x -= lineX(line);
    int k = 0;
    const int n = ln.end - ln.start;
    while (k < n && x >= (p[size_t(k)] + p[size_t(k) + 1] + 1) / 2) k++;
    if (eol) *eol = !ln.hard && k == n;
    return ln.start + k;
}
int Edit::indexAt(Point p, bool* eol) const {
    if (eol) *eol = false;
    int l = 0;
    if (multi()) {
        const int rel = p.y - fmt_.top;
        l = top_ + (rel >= 0 ? rel / lineH_ : -((-rel + lineH_ - 1) / lineH_));
        l = std::clamp(l, 0, lay_.count() - 1);
    }
    return columnIndex(l, p.x, eol);
}

// ---- the block in the local heap -----------------------------------------------------------------
std::string Edit::formatted() const {
    if (!fmtLines_ || !wraps()) return text_;
    std::string r;
    r.reserve(text_.size() + size_t(lay_.count()) * 3);
    for (const EditLine& l : lay_.lines()) {
        r.append(text_, size_t(l.start), size_t(l.next - l.start));
        if (!l.hard) r += "\r\r\n";
    }
    return r;
}
std::string Edit::unformatted(std::string s) {
    for (size_t p = s.find("\r\r\n"); p != std::string::npos; p = s.find("\r\r\n", p)) s.erase(p, 3);
    return s;
}
bool Edit::store(const std::string& t) {
    if (!hText_) return true;
    const u32 need = u32(t.size()) + 1;
    if (need > 0xFFF0) return false;
    const u16 ds = seg();
    if (kernel::localSize(ds, hText_) < need) {
        // Grow in steps so that typing does not move the block for every character.
        u16 nh = kernel::localReAlloc(ds, hText_, u16(std::min<u32>(need + 32, 0xFFF0)), LMEM_MOVEABLE | LMEM_ZEROINIT);
        if (!nh) nh = kernel::localReAlloc(ds, hText_, u16(need), LMEM_MOVEABLE | LMEM_ZEROINIT);
        if (!nh) return false;
        hText_ = nh;
    }
    const u16 near = kernel::localLock(ds, hText_);
    if (!near) return false;
    std::memcpy(mem::ptr(FarPtr(ds, near), need), t.c_str(), need);
    kernel::localUnlock(ds, hText_);
    return true;
}
std::string Edit::readBlock() const {
    const u16 ds = seg(), near = kernel::localLock(ds, hText_);
    if (!near) return {};
    const u16 cap = kernel::localSize(ds, hText_);
    std::string s = cap && mem::valid(FarPtr(ds, near)) ? mem::str(FarPtr(ds, near), cap) : std::string();
    kernel::localUnlock(ds, hText_);
    return s;
}
// A program that holds the handle may have changed the block without telling.
void Edit::pull() {
    if (!hText_ || !exposed_ || fmtLines_) return;
    const u16 ds = seg(), near = kernel::localLock(ds, hText_);
    if (!near) return;
    const u32 n = u32(text_.size()) + 1;
    const bool same = kernel::localSize(ds, hText_) >= n && mem::valid(FarPtr(ds, near), n) && !std::memcmp(mem::ptr(FarPtr(ds, near), n), text_.c_str(), n);
    kernel::localUnlock(ds, hText_);
    if (same) return;
    text_ = readBlock();
    layOut([&] { lay_.rebuild(text_); });
    anchor_ = std::min(anchor_, size());
    caret_ = std::min(caret_, size());
    top_ = std::min(top_, maxTop());
    emptyUndo();
}

// ---- editing -------------------------------------------------------------------------------------
std::string Edit::filter(std::string s) const {
    const u32 st = style();
    if (st & ES_UPPERCASE) for (char& c : s) c = char(text::upper(u8(c)));
    else if (st & ES_LOWERCASE) for (char& c : s) c = char(text::lower(u8(c)));
    if (st & ES_OEMCONVERT) s = text::oemToAnsi(text::ansiToOem(s));
    return s;
}

bool Edit::replace(int a, int b, std::string_view ins, bool undoable) {
    a = std::clamp(a, 0, size());
    b = std::clamp(b, a, size());
    if (a == b && ins.empty()) return true;
    if (size() - (b - a) + int(ins.size()) > kMaxText) { notify(EN_ERRSPACE); return false; }
    std::string removed = text_.substr(size_t(a), size_t(b - a));
    const std::string before = hText_ && !fmtLines_ ? std::string() : text_;
    text_.replace(size_t(a), size_t(b - a), ins);
    if (hText_ && !fmtLines_ && !store(text_)) {
        text_.replace(size_t(a), ins.size(), removed);
        notify(EN_ERRSPACE);
        return false;
    }
    const EditLayout::Change ch = layOut([&] { return lay_.update(text_, a, b - a, int(ins.size())); });
    if (hText_ && fmtLines_) store(formatted());
    if (undoable) {
        undo_.valid = true;
        undo_.typing = undo_.erasing = false;
        undo_.pos = a;
        undo_.removed = std::move(removed);
        undo_.inserted = int(ins.size());
    }
    anchor_ = caret_ = a + int(ins.size());
    eol_ = false;
    wantX_ = -1;
    top_ = std::min(top_, std::max(0, lay_.count() - 1));
    if (ch.before == ch.after) redrawLines(ch.first, ch.first + ch.after - 1);
    else redrawLines(ch.first, -1);
    return true;
}

// Every change made by the user: undo coalescing, notifications, scrolling.
bool Edit::userReplace(int a, int b, std::string_view ins, bool typing, bool erasing) {
    UndoRec prev = undo_;
    const std::string gone = text_.substr(size_t(std::clamp(a, 0, size())), size_t(std::max(0, b - a)));
    if (!replace(a, b, ins, true)) return false;
    if (typing && prev.valid && prev.typing && gone.empty() && prev.pos + prev.inserted == a) {
        prev.inserted += int(ins.size());
        undo_ = std::move(prev);
    } else if (erasing && prev.valid && prev.typing && prev.inserted >= b - a && prev.pos + prev.inserted == b) {
        prev.inserted -= b - a;          // rubbing out what was just typed
        undo_ = std::move(prev);
    } else if (erasing && prev.valid && prev.erasing && !prev.inserted && (b == prev.pos || a == prev.pos)) {
        if (b == prev.pos) { prev.removed = gone + prev.removed; prev.pos = a; }
        else prev.removed += gone;
        undo_ = std::move(prev);
    } else {
        undo_.typing = typing;
        undo_.erasing = erasing;
    }
    modified_ = true;
    notify(EN_UPDATE);
    if (!alive()) return true;
    updateScroll();
    if (alive()) scrollToCaret();
    if (alive()) updateCaret();
    if (alive()) updateWindow(h);
    notify(EN_CHANGE);
    return true;
}

void Edit::insertUser(std::string s, bool typing) {
    if (readOnly_) return;
    s = filter(std::move(s));
    const int a = selMin(), b = selMax();
    int room = limit_ - (size() - (b - a));
    bool cut = false;
    if (int(s.size()) > room) {
        s.resize(size_t(std::max(0, room)));
        if (!s.empty() && s.back() == '\r') s.pop_back();
        cut = true;
    }
    const u32 st = style();
    if (!cut && !(st & ES_AUTOHSCROLL) && !multi() && !s.empty()) {
        // Without automatic scrolling the field takes no more than it can show. Be lenient: what
        // counts is the number of characters the classic font had room for.
        std::string t = text_;
        t.replace(size_t(a), size_t(b - a), s);
        EditLine whole{0, int(t.size()), int(t.size()), 0, true};
        const std::vector<int> p = lay_.positions(t, whole);
        const int classic = std::max(1, self()->client.w() / std::max(1, avgW_ - 1));
        while (!s.empty() && int(t.size()) > classic && p[t.size()] > fmt_.w()) { s.pop_back(); t.pop_back(); cut = true; }
    }
    if (s.empty() && (cut || a == b)) {
        if (cut) { platform().beep(0); notify(EN_MAXTEXT); }
        return;
    }
    if (multi() && !(st & (ES_AUTOVSCROLL | WS_VSCROLL))) {
        // Refuse text that would not fit into the control.
        EditLayout trial = lay_;
        std::string t = text_;
        t.replace(size_t(a), size_t(b - a), s);
        trial.rebuild(t);
        if (trial.count() > lay_.count() && trial.count() * lineH_ > fmt_.h() + lineH_ / 3) {
            platform().beep(0);
            notify(EN_MAXTEXT);
            return;
        }
    }
    if (!userReplace(a, b, s, typing, false)) return;
    if (cut && alive()) { platform().beep(0); notify(EN_MAXTEXT); }
}

bool Edit::setText(std::string s, bool fromBlock) {
    std::string old = std::move(text_);
    text_ = fromBlock ? std::move(s) : filter(std::move(s));
    if (int(text_.size()) > kMaxText) text_.resize(size_t(kMaxText));
    relayout();
    if (!fromBlock && !store(formatted())) {
        // Growing the block needs room for a second copy unless the old one goes first.
        const u16 nh = kernel::localReAlloc(seg(), hText_, 1, LMEM_MOVEABLE);
        if (nh) hText_ = nh;
        if (!store(formatted())) {
            text_ = std::move(old);
            relayout();
            store(formatted());
            notify(EN_ERRSPACE);
            return false;
        }
    }
    anchor_ = caret_ = top_ = xoff_ = 0;
    eol_ = false;
    wantX_ = -1;
    modified_ = false;
    emptyUndo();
    return true;
}

void Edit::undo() {
    if (!undo_.valid || readOnly_) return;
    UndoRec u = undo_;
    if (!replace(u.pos, u.pos + u.inserted, u.removed, true)) return;
    // What came back is selected, as after a native undo.
    anchor_ = u.pos;
    caret_ = u.pos + int(u.removed.size());
    modified_ = true;
    redrawLines(lay_.lineOf(anchor_), lay_.lineOf(caret_));
    notify(EN_UPDATE);
    if (!alive()) return;
    updateScroll();
    if (alive()) scrollToCaret();
    if (alive()) updateCaret();
    if (alive()) updateWindow(h);
    notify(EN_CHANGE);
}

// ---- selection and caret -------------------------------------------------------------------------
int Edit::callBreak(int i, int code) const {
    const int l = lay_.lineOf(i);
    int a = l;
    while (a > 0 && !lay_.line(a - 1).hard) a--;
    int b = l;
    while (b < lay_.count() - 1 && !lay_.line(b).hard) b++;
    const int s = lay_.line(a).start, e = lay_.line(b).end;
    return s + std::clamp(lay_.wordBreak(std::string_view(text_).substr(size_t(s), size_t(e - s)), i - s, code), 0, e - s);
}
int Edit::wordLeft(int i) const {
    if (breakProc_ && i > lay_.line(lay_.lineOf(i)).start) { const int r = callBreak(i, EditLayout::kLeft); if (r < i) return r; }
    auto cls = [&](int k) { return classOf(u8(text_[size_t(k)])); };
    while (i > 0 && cls(i - 1) == CharClass::Space) i--;
    if (i > 0) { const CharClass c = cls(i - 1); while (i > 0 && cls(i - 1) == c) i--; }
    return i;
}
int Edit::wordRight(int i) const {
    if (breakProc_ && i < lay_.line(lay_.lineOf(i)).end) { const int r = callBreak(i, EditLayout::kRight); if (r > i) return r; }
    auto cls = [&](int k) { return classOf(u8(text_[size_t(k)])); };
    const int n = size();
    if (i < n) { const CharClass c = cls(i); if (c != CharClass::Space) while (i < n && cls(i) == c) i++; }
    while (i < n && cls(i) == CharClass::Space) i++;
    return i;
}
void Edit::unitAround(int i, int unit, int& a, int& b) const {
    a = b = std::clamp(i, 0, size());
    if (unit == 0) return;
    if (unit == 2) {
        int l = lay_.lineOf(a), m = l;
        while (l > 0 && !lay_.line(l - 1).hard) l--;
        while (m < lay_.count() - 1 && !lay_.line(m).hard) m++;
        a = lay_.line(l).start;
        b = lay_.line(m).next;
        return;
    }
    if (passChar_) { a = 0; b = size(); return; }
    if (!size()) return;
    int k = std::min(a, size() - 1);
    // A click behind the last character of a line belongs to that character.
    if (k > 0 && (text_[size_t(k)] == '\r' || text_[size_t(k)] == '\n' || a == size())) k = std::max(0, a - 1);
    if (text_[size_t(k)] == '\r' || text_[size_t(k)] == '\n') return;
    const CharClass c = classOf(u8(text_[size_t(k)]));
    auto same = [&](int q) { const char ch = text_[size_t(q)]; return ch != '\r' && ch != '\n' && classOf(u8(ch)) == c; };
    a = b = k;
    while (a > 0 && same(a - 1)) a--;
    while (b < size() && same(b)) b++;
}

void Edit::hideCaret(bool hide) {
    if (!haveCaret_ || caretHidden_ == hide) return;
    caretHidden_ = hide;
    callNumbered(hide ? 166 : 167, api::Args().w(h));
}
void Edit::updateCaret() {
    if (!haveCaret_ || !alive()) return;
    Point p = pointOf(caret_, eol_);
    const Rect c = clientRect();
    const bool visible = p.x >= fmt_.left - 1 && p.x <= std::max(fmt_.right, fmt_.left) && p.y > -lineH_ && p.y < c.bottom;
    p.x = std::clamp(p.x, fmt_.left, std::max(fmt_.left, std::min(fmt_.right, c.right) - 1));
    callNumbered(165, api::Args().w(u16(s16(p.x))).w(u16(s16(std::clamp(p.y, -1000, 5000)))));
    // The native insertion point disappears while text is selected.
    hideCaret(!visible || hasSel());
}

void Edit::setSel(int anchor, int caret, bool scroll, bool eol) {
    anchor = std::clamp(anchor, 0, size());
    caret = std::clamp(caret, 0, size());
    // Never between CR and LF.
    auto fix = [&](int i) { return i > 0 && i < size() && text_[size_t(i - 1)] == '\r' && text_[size_t(i)] == '\n' ? i - 1 : i; };
    if (multi()) { anchor = fix(anchor); caret = fix(caret); }
    const int a0 = selMin(), b0 = selMax();
    const bool shown0 = selShown();
    anchor_ = anchor;
    caret_ = caret;
    eol_ = eol;
    const int a1 = selMin(), b1 = selMax();
    if (shown0 || selShown()) {
        // Repaint only what changed its colour.
        if (a0 == b0) redrawLines(lay_.lineOf(a1), lay_.lineOf(b1));
        else if (a1 == b1) redrawLines(lay_.lineOf(a0), lay_.lineOf(b0));
        else {
            if (a0 != a1) redrawLines(lay_.lineOf(std::min(a0, a1)), lay_.lineOf(std::max(a0, a1)));
            if (b0 != b1) redrawLines(lay_.lineOf(std::min(b0, b1)), lay_.lineOf(std::max(b0, b1)));
        }
    }
    undo_.typing = undo_.erasing = false;
    if (scroll) scrollToCaret();
    if (alive()) updateCaret();
    if (alive() && (style() & WS_VISIBLE)) updateWindow(h);
}
void Edit::moveTo(int index, bool extend, bool eol) {
    index = std::clamp(index, 0, size());
    setSel(extend ? anchor_ : index, index, true, eol);
}

void Edit::scrollToCaret() {
    if (!alive()) return;
    if (multi()) {
        const int l = caretLine(), vis = visibleLines();
        if (l < top_) setTop(l);
        else if (l >= top_ + vis) setTop(l - vis + 1);
        if (!alive() || wraps()) return;
    }
    const int x = pointOf(caret_, eol_).x;
    const int step = std::max(avgW_, fmt_.w() / 4);
    if (x < fmt_.left) setXoff(std::max(0, xoff_ - (fmt_.left - x) - step));
    else if (x > fmt_.right - 1) setXoff(xoff_ + (x - fmt_.right + 1) + (caret_ == size() && !multi() ? 0 : step));
    else if (!multi() && xoff_ > 0) {
        // Do not leave a gap at the right end after deleting.
        const int need = std::max(0, lay_.line(0).width + 1 - fmt_.w());
        if (xoff_ > need) setXoff(need);
    }
}

// ---- view ----------------------------------------------------------------------------------------
void Edit::redrawLines(int from, int to) {
    if (!alive()) return;
    if (!multi()) { invalidate(h, nullptr, false); return; }
    const Rect c = clientRect();
    Rect r{0, fmt_.top + (from - top_) * lineH_, c.right, to < 0 ? c.bottom : fmt_.top + (to - top_ + 1) * lineH_};
    r = r.intersect(c);
    if (!r.empty()) invalidate(h, &r, false);
}
// EN_VSCROLL and EN_HSCROLL come before the screen changes, but the control already answers with its new
// position: a program with scroll bars of its own asks for the thumb right there. They are sent for every
// way of scrolling, also when the caret drags the text along, or such a thumb would stand still.
void Edit::setTop(int t, bool tell) {
    t = std::clamp(t, 0, maxTop());
    if (!multi() || t == top_) return;
    top_ = t;
    invalidate(h, nullptr, false);
    updateScroll();
    if (tell) notify(EN_VSCROLL);
    if (alive()) updateCaret();
}
void Edit::setXoff(int x, bool tell) {
    x = std::max(0, x);
    if (x == xoff_) return;
    xoff_ = x;
    invalidate(h, nullptr, false);
    updateScroll();
    if (tell && multi()) notify(EN_HSCROLL);
    if (alive()) updateCaret();
}
// Notepad and its relatives put the scroll bars on the main window around a bare edit control and move the
// thumb in percent. The parent then never knows how much text there is, but the knob should.
void Edit::updateParentScroll() {
    Wnd* w = self();
    Wnd* p = w ? w->parent : nullptr;
    if (!p || p == desktop() || w->client.w() * 10 < p->client.w() * 9 || w->client.h() * 10 < p->client.h() * 9) return;
    for (int bar : {int(SB_VERT), int(SB_HORZ)}) {
        const u32 bit = bar == SB_VERT ? WS_VSCROLL : WS_HSCROLL;
        ScrollState& s = p->sb[bar];
        if (!(p->style & bit) || (w->style & bit) || s.max - s.min != 100) continue;
        const int over = bar == SB_VERT ? maxTop() : wraps() ? 0 : maxX(), seen = bar == SB_VERT ? visibleLines() : fmt_.w();
        const int page = over > 0 ? std::max(1, 100 * seen / over) : kPageAll;
        if (page == s.page) continue;
        s.page = page;
        redrawScrollBar(p->h, bar);
        if (!(w = self()) || w->parent != p) return;
    }
}
int Edit::thumb(bool vertical) const {
    Wnd* w = self();
    if (!w || !multi()) return 0;
    if (w->style & (vertical ? WS_VSCROLL : WS_HSCROLL)) return w->sb[vertical ? SB_VERT : SB_HORZ].pos;
    const int range = vertical ? maxTop() : maxX(), pos = vertical ? top_ : xoff_;
    return range > 0 ? std::min(100, (pos * 100 + range / 2) / range) : 0;
}
void Edit::updateScroll() {
    Wnd* w = self();
    if (!w || !multi()) return;
    updateParentScroll();
    if (!(w = self())) return;
    if (top_ > maxTop()) { top_ = maxTop(); invalidate(h, nullptr, false); }
    auto put = [&](int bar, int maximum, int page, int pos) {
        Wnd* x = self();
        if (!x || !(x->style & (bar == SB_VERT ? WS_VSCROLL : WS_HSCROLL))) return;
        ScrollState& s = x->sb[bar];
        const ScrollState old = s;
        s.min = 0;
        s.max = std::max(0, maximum);
        s.page = page;
        s.pos = std::clamp(pos, 0, s.max);
        if (old.min != s.min || old.max != s.max || old.pos != s.pos || old.page != s.page) redrawScrollBar(h, bar);
    };
    put(SB_VERT, maxTop(), visibleLines(), top_);
    if (!wraps()) {
        const int widest = lay_.maxWidth() + avgW_;
        put(SB_HORZ, std::max(widest - fmt_.w(), xoff_), fmt_.w(), xoff_);
    }
}
void Edit::onScroll(bool vertical, u16 code, int pos) {
    if (!multi() || code == SB_ENDSCROLL) return;
    // Without a bar of its own the control is moved from outside, in percent.
    if ((code == SB_THUMBTRACK || code == SB_THUMBPOSITION) && !(style() & (vertical ? WS_VSCROLL : WS_HSCROLL)))
        pos = (std::clamp(pos, 0, 100) * (vertical ? maxTop() : maxX()) + 50) / 100;
    if (vertical) {
        int t = top_;
        const int page = std::max(1, visibleLines() - 1);
        switch (code) {
        case SB_LINEUP: t--; break;
        case SB_LINEDOWN: t++; break;
        case SB_PAGEUP: t -= page; break;
        case SB_PAGEDOWN: t += page; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: t = pos; break;
        case SB_TOP: t = 0; break;
        case SB_BOTTOM: t = maxTop(); break;
        default: return;
        }
        setTop(t);
    } else {
        if (wraps()) return;
        int x = xoff_;
        switch (code) {
        case SB_LINEUP: x -= avgW_ * 2; break;
        case SB_LINEDOWN: x += avgW_ * 2; break;
        case SB_PAGEUP: x -= fmt_.w() * 3 / 4; break;
        case SB_PAGEDOWN: x += fmt_.w() * 3 / 4; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: x = pos; break;
        case SB_TOP: x = 0; break;
        case SB_BOTTOM: x = maxX(); break;
        default: return;
        }
        setXoff(std::clamp(x, 0, maxX()));
    }
    if (alive()) updateWindow(h);
}

void Edit::drawRun(HDC16 dc, int line, int x, int y, const Rect& clip) const {
    const EditLine& ln = lay_.line(line);
    if (ln.end == ln.start) return;
    const std::vector<int> p = lay_.positions(text_, ln);
    const int n = ln.end - ln.start;
    // Skip what is scrolled out: lines can be very long.
    int a = int(std::upper_bound(p.begin(), p.end(), clip.left - x) - p.begin()) - 2;
    int b = int(std::lower_bound(p.begin(), p.end(), clip.right - x) - p.begin()) + 1;
    a = std::clamp(a, 0, n);
    b = std::clamp(b, a, n);
    while (a < b) {
        if (!lay_.mask && text_[size_t(ln.start + a)] == '\t') { a++; continue; }
        int e = a;
        while (e < b && (lay_.mask || text_[size_t(ln.start + e)] != '\t')) e++;
        const std::string run = lay_.mask ? std::string(size_t(e - a), char(lay_.mask)) : text_.substr(size_t(ln.start + a), size_t(e - a));
        gdi::textOut(dc, x + p[size_t(a)], y, run, &clip);
        a = e;
    }
}

void Edit::paint(HDC16 dc, const Rect& area) {
    HGDIOBJ16 brush = ctlColor(h, dc, CTLCOLOR_EDIT);
    Wnd* w = self();
    if (!w) return;
    u32 textColor = gdi::setTextColor(dc, 0);
    if (!w->enabled()) textColor = gdi::sysColor(COLOR_GRAYTEXT);
    const bool custom = !defaultWindowBrush(brush);
    paintFieldBack(h, dc, focused_, brush, area);
    if (!alive()) return;
    gdi::setBkMode(dc, 1);
    const Rect c = clientRect();
    Rect clip = area.intersect({fmt_.left - (xoff_ ? 0 : 1), 0, fmt_.right + 1, c.bottom});
    if (multi()) clip = clip.intersect({0, fmt_.top, c.right, hasCustom_ ? std::min(fmt_.bottom, c.bottom) : c.bottom});
    if (clip.empty()) return;
    const bool sel = selShown();
    const int a = selMin(), b = selMax();
    const u32 selBack = custom ? gdi::sysColor(COLOR_HIGHLIGHT) : textSelectionColor(focused_ && windowActive());
    const int first = multi() ? top_ + std::max(0, (clip.top - fmt_.top) / lineH_) : 0;
    for (int i = first; i < lay_.count(); i++) {
        const int y = fmt_.top + (i - top_) * lineH_;
        if (y >= clip.bottom || (!multi() && i > 0)) break;
        const EditLine& ln = lay_.line(i);
        const int x = lineX(i);
        Rect hot;
        if (sel && b > ln.start && a < std::max(ln.next, ln.end + (i == lay_.count() - 1 ? 0 : 1)) && b != a) {
            const std::vector<int> p = lay_.positions(text_, ln);
            const int n = ln.end - ln.start;
            const int xa = x + p[size_t(std::clamp(a - ln.start, 0, n))], xb = x + p[size_t(std::clamp(b - ln.start, 0, n))];
            // A selection that includes the line break runs to the edge.
            hot = Rect{xa, y, b > ln.end && multi() ? fmt_.right : xb, y + lineH_}.intersect(clip);
            gdi::fillRectColor(dc, hot, selBack);
        }
        gdi::setTextColor(dc, textColor);
        if (custom && !hot.empty()) {
            drawRun(dc, i, x, y, clip.intersect({clip.left, y, hot.left, y + lineH_}));
            drawRun(dc, i, x, y, clip.intersect({hot.right, y, clip.right, y + lineH_}));
            gdi::setTextColor(dc, gdi::sysColor(COLOR_HIGHLIGHTTEXT));
            drawRun(dc, i, x, y, hot);
            gdi::setTextColor(dc, textColor);
        } else {
            drawRun(dc, i, x, y, clip);
        }
    }
}

// ---- keyboard ------------------------------------------------------------------------------------
void Edit::onKeyDown(u16 vk, bool sys, u32 lp) {
    const bool shift = keyState(VK_SHIFT), ctrl = keyState(VK_CONTROL);
    if (combo) {
        switch (vk) {
        case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT: case VK_F4: case VK_RETURN: case VK_ESCAPE:
            if (comboEditKey(combo, sys ? WM_SYSKEYDOWN : WM_KEYDOWN, vk) || !alive()) return;
            break;
        default: break;
        }
    }
    if (sys) {
        // Alt+Backspace is the classic undo key; Option+arrows move by words as on the Mac.
        if (vk == VK_BACK) { undo(); return; }
        if (vk == VK_LEFT) { moveTo(wordLeft(caret_), shift); return; }
        if (vk == VK_RIGHT) { moveTo(wordRight(caret_), shift); return; }
        defWindowProc(h, WM_SYSKEYDOWN, vk, lp);
        return;
    }
    const int wasX = wantX_;
    wantX_ = -1;
    auto vertical = [&](int delta) {
        const int from = caretLine();
        const int to = std::clamp(from + delta, 0, lay_.count() - 1);
        const int x = wasX >= 0 ? wasX : pointOf(caret_, eol_).x + xoff_;
        bool eol = false;
        const int idx = to == from ? caret_ : columnIndex(to, x - xoff_, &eol);
        if (to != from || !shift) moveTo(idx, shift, eol);
        wantX_ = x;
    };
    switch (vk) {
    case VK_LEFT:
        if (hasSel() && !shift && !ctrl) moveTo(selMin(), false);
        else {
            int i = ctrl ? wordLeft(caret_) : caret_ - 1;
            if (i > 0 && multi() && text_[size_t(i)] == '\n' && text_[size_t(i - 1)] == '\r') i--;
            moveTo(i, shift);
        }
        return;
    case VK_RIGHT:
        if (hasSel() && !shift && !ctrl) moveTo(selMax(), false);
        else {
            int i = ctrl ? wordRight(caret_) : caret_ + 1;
            if (i < size() && i > 0 && multi() && text_[size_t(i)] == '\n' && text_[size_t(i - 1)] == '\r') i++;
            moveTo(i, shift);
        }
        return;
    case VK_UP:
        if (!multi()) { moveTo(caret_ - 1, shift); return; }
        vertical(-1);
        return;
    case VK_DOWN:
        if (!multi()) { moveTo(caret_ + 1, shift); return; }
        vertical(1);
        return;
    case VK_PRIOR:
    case VK_NEXT: {
        if (!multi()) return;
        const int page = std::max(1, visibleLines() - 1), dir = vk == VK_PRIOR ? -1 : 1;
        if (ctrl) { onScroll(false, dir < 0 ? SB_PAGEUP : SB_PAGEDOWN, 0); return; }
        setTop(top_ + dir * page);
        if (alive()) vertical(dir * page);
        return;
    }
    case VK_HOME:
        moveTo(ctrl || !multi() ? 0 : lay_.line(caretLine()).start, shift);
        return;
    case VK_END: {
        if (ctrl || !multi()) { moveTo(size(), shift); return; }
        const EditLine& ln = lay_.line(caretLine());
        moveTo(ln.end, shift, !ln.hard);
        return;
    }
    case VK_DELETE:
        if (readOnly_) { if (shift) copy(); return; }
        if (shift) { copy(); if (alive()) eraseSelection(); return; }
        if (hasSel()) { eraseSelection(); return; }
        if (caret_ < size()) {
            int e = ctrl ? lay_.line(caretLine()).end : caret_ + 1;
            if (e <= caret_) e = caret_ + 1;
            if (e == caret_ + 1 && text_[size_t(caret_)] == '\r' && e < size() && text_[size_t(e)] == '\n') e++;
            userReplace(caret_, e, {}, false, true);
        }
        return;
    case VK_INSERT:
        if (shift) paste();
        else if (ctrl) copy();
        return;
    case VK_RETURN:
        if (multi() && inDialog_ && !(style() & ES_WANTRETURN) && !ctrl) {
            Wnd* w = self();
            Wnd* p = w->parent;
            if (!p) return;
            const u32 def = sendMsg(p->h, DM_GETDEFID, 0, 0);
            const u16 id = hi16(def) == DC_HASDEFID ? lo16(def) : u16(IDOK);
            p = wnd(p->h);
            Wnd* b = p ? childFromId(p, id) : nullptr;
            if (p) postMsg(p->h, WM_COMMAND, id, make32(b ? b->h : u16(0), BN_CLICKED));
        }
        return;
    case VK_TAB:
        if (multi() && inDialog_ && !ctrl) if (Wnd* p = self()->parent) postMsg(p->h, WM_NEXTDLGCTL, shift, 0);
        return;
    case VK_ESCAPE:
        if (multi() && inDialog_) if (Wnd* p = self()->parent) postMsg(p->h, WM_CLOSE, 0, 0);
        return;
    default:
        defWindowProc(h, WM_KEYDOWN, vk, lp);
    }
}

void Edit::onChar(u8 c) {
    const bool ctrl = keyState(VK_CONTROL);
    switch (c) {
    case 0x01: setSel(0, size(), false); return;                        // Ctrl+A
    case 0x03: copy(); return;
    case 0x16: paste(); return;
    case 0x18: if (!passChar_) { copy(); if (alive() && !readOnly_) eraseSelection(); } return;
    case 0x1A: undo(); return;
    case VK_BACK:
        if (readOnly_) return;
        if (hasSel()) { eraseSelection(); return; }
        if (caret_ > 0) {
            int a = caret_ - 1;
            if (a > 0 && text_[size_t(a)] == '\n' && text_[size_t(a - 1)] == '\r') a--;
            userReplace(a, caret_, {}, false, true);
        }
        return;
    case 0x7F:                                                          // Ctrl+Backspace
        if (readOnly_) return;
        if (hasSel()) eraseSelection();
        else if (caret_ > 0) userReplace(wordLeft(caret_), caret_, {}, false, true);
        return;
    case '\r':
    case '\n':
        if (!multi() || (inDialog_ && !(style() & ES_WANTRETURN) && !ctrl)) return;
        insertUser("\r\n", true);
        return;
    case '\t':
        if (!multi() || (inDialog_ && !ctrl)) return;
        insertUser("\t", true);
        return;
    default:
        if (c < 0x20) return;
        if (readOnly_) return;
        insertUser(std::string(1, char(c)), true);
    }
}

void Edit::copy() {
    if (!hasSel() || passChar_) return;
    clipboardSetText(h, std::string_view(text_).substr(size_t(selMin()), size_t(selMax() - selMin())));
}
void Edit::paste() {
    if (readOnly_) return;
    std::optional<std::string> t = clipboardGetText();
    if (!t || !alive()) return;
    if (size_t z = t->find('\0'); z != std::string::npos) t->resize(z);
    std::string s;
    if (multi()) {
        for (size_t i = 0; i < t->size(); i++) {
            const char c = (*t)[i];
            if (c == '\r' || c == '\n') {
                if (c == '\r' && i + 1 < t->size() && (*t)[i + 1] == '\n') i++;
                s += "\r\n";
            } else s += c;
        }
    } else {
        s = t->substr(0, t->find_first_of("\r\n"));
    }
    insertUser(std::move(s), false);
}

// ---- mouse ---------------------------------------------------------------------------------------
void Edit::onMouseDown(Point p, u16 keys, bool dbl) {
    setKeyboardCues(false);
    const u32 now = sched::ticks();
    const bool triple = !dbl && dblAt_ && now - dblAt_ < 500 && std::abs(p.x - dblPt_.x) < 4 && std::abs(p.y - dblPt_.y) < 4;
    if (focus() != h) { setFocus(h); if (!alive()) return; }
    if (comboDropped(combo)) { comboListCancel(combo); if (!alive()) return; }
    bool eol = false;
    const int i = indexAt(p, &eol);
    wantX_ = -1;
    drag_ = true;
    setCapture(h);
    if (dbl || triple) {
        dragUnit_ = triple ? 2 : 1;
        dblAt_ = dbl ? now : 0;
        dblPt_ = p;
        unitAround(i, dragUnit_, unitA_, unitB_);
        setSel(unitA_, unitB_, false);
        return;
    }
    dblAt_ = 0;
    dragUnit_ = 0;
    setSel((keys & MK_SHIFT) ? anchor_ : i, i, true, eol);
}
void Edit::onMouseMove(Point p) {
    if (!drag_) return;
    const Rect c = clientRect();
    const bool outside = multi() ? (p.y < 0 || p.y >= c.bottom || (!wraps() && (p.x < 0 || p.x >= c.right))) : (p.x < 0 || p.x >= c.right);
    if (outside && !timer_) timer_ = setTimer(h, kDragTimer, 60, FarPtr());
    if (!outside && timer_) { killTimer(h, timer_); timer_ = 0; }
    bool eol = false;
    int i = indexAt(p, &eol);
    if (multi() && p.y < 0) i = top_ > 0 ? indexAt({p.x, fmt_.top - lineH_ / 2}, &eol) : 0;
    if (dragUnit_) {
        int a, b;
        unitAround(i, dragUnit_, a, b);
        if (a < unitA_) setSel(unitB_, a, true);
        else setSel(unitA_, std::max(b, unitB_), true);
    } else if (i != caret_) {
        setSel(anchor_, i, true, eol);
    }
}
void Edit::endDrag() {
    if (timer_) { killTimer(h, timer_); timer_ = 0; }
    if (!drag_) return;
    drag_ = false;
    if (capture() == h) releaseCapture();
}
void Edit::contextMenu(Point p) {
    Wnd* w = self();
    Wnd* top = w ? topLevel(w) : nullptr;
    if (!top || !top->host) return;
    if (focus() != h) { setFocus(h); if (!alive()) return; }
    enum { kUndo = 1, kCut, kCopy, kPaste, kClear, kAll };
    auto m = std::make_shared<MenuModel>();
    auto add = [&](u16 id, const char* t, const char* accel, bool on) {
        MenuItemModel it;
        it.id = id;
        it.text = t;
        it.accel = accel;
        it.enabled = on;
        it.separator = !id;
        m->items.push_back(std::move(it));
    };
    const bool sel = hasSel(), secret = passChar_ != 0;
    add(kUndo, "Undo", "Ctrl+Z", undo_.valid && !readOnly_);
    add(0, "", "", false);
    add(kCut, "Cut", "Ctrl+X", sel && !readOnly_ && !secret);
    add(kCopy, "Copy", "Ctrl+C", sel && !secret);
    add(kPaste, "Paste", "Ctrl+V", !readOnly_ && clipboardGetText().has_value());
    add(kClear, "Delete", "", sel && !readOnly_);
    add(0, "", "", false);
    add(kAll, "Select All", "Ctrl+A", size() > 0);
    const Point sp = clientToScreen(w, p);
    const u16 id = platform().trackPopup(top->host, m, sp.x, sp.y, true, {});
    if (!alive()) return;
    switch (id) {
    case kUndo: sendMsg(h, WM_UNDO, 0, 0); break;
    case kCut: sendMsg(h, WM_CUT, 0, 0); break;
    case kCopy: sendMsg(h, WM_COPY, 0, 0); break;
    case kPaste: sendMsg(h, WM_PASTE, 0, 0); break;
    case kClear: sendMsg(h, WM_CLEAR, 0, 0); break;
    case kAll: setSel(0, size(), false); break;
    default: break;
    }
}

// ---- messages ------------------------------------------------------------------------------------
u32 Edit::lineLength(s16 index) const {
    // One line has no line index: programs size a buffer with -1 while everything is selected.
    if (!multi()) return u32(size());
    if (index == -1) {
        // Characters of the selected lines that are not selected.
        const EditLine& a = lay_.line(lay_.lineOf(selMin()));
        const EditLine& b = lay_.line(lay_.lineOf(selMax()));
        return u32(std::max(0, selMin() - a.start) + std::max(0, b.end - selMax()));
    }
    const int i = u16(index);
    if (i > size()) return 0;
    const EditLine& l = lay_.line(lay_.lineOf(i));
    return u32(l.end - l.start);
}

u32 Edit::proc(u16 msg, u16 wp, u32 lp) {
    Wnd* w = self();
    // The word break procedure is called while text and lines do not fit together yet.
    if (breaking_ && msg != WM_NCDESTROY) return msg < WM_USER ? defWindowProc(h, msg, wp, lp) : 0;
    if (exposed_) pull();
    switch (msg) {
    case WM_NCCREATE:
        readOnly_ = w->style & ES_READONLY;
        if (w->style & ES_PASSWORD) passChar_ = '*';
        w->sb[0] = w->sb[1] = {};
        {
            const u32 r = defWindowProc(h, msg, wp, lp);
            if ((w = self())) { text_ = filter(w->text); w->text.clear(); lay_.rebuild(text_); }
            return r;
        }
    case WM_CREATE: {
        // A handle is only useful when the instance has a local heap; without one the text is native only.
        if (multi() && seg() && mem::valid(FarPtr(seg(), 0), 16)) {
            hText_ = kernel::localAlloc(seg(), LMEM_MOVEABLE | LMEM_ZEROINIT, u16(std::min<size_t>(text_.size() + 33, 0xFFF0)));
            store(text_);
        }
        setupFont();
        computeFormat();
        relayout();
        if (alive()) updateScroll();
        ready_ = true;
        return 0;
    }
    case WM_NCDESTROY:
        if (timer_) killTimer(h, timer_);
        if (hText_) kernel::localFree(seg(), hText_);
        w->ctl.reset();
        return defWindowProc(h, msg, wp, lp);
    case WM_ERASEBKGND:
        return 1;
    case WM_NCPAINT:
        if (!nativeFramed(w)) return defWindowProc(h, msg, wp, lp);
        paintFrameNc(h, focused_);
        return 0;
    case WM_PAINT: {
        CtlPaint ps(h, wp);
        if (!ready_) return 0;
        gdi::saveLayer(ps.dc);
        gdi::selectObject(ps.dc, fontOrSystem(font));
        paint(ps.dc, ps.rcPaint);
        gdi::selectObject(ps.dc, gdi::stock(SYSTEM_FONT));
        gdi::restoreLayer(ps.dc);
        return 0;
    }
    case WM_SIZE: {
        if (!ready_) return 0;
        const int oldWrap = lay_.wrapWidth;
        hasCustom_ = false;    // a new size resets the formatting rectangle; programs set theirs again
        computeFormat();
        if (wraps() && std::max(1, fmt_.w() - 1) != oldWrap) {
            const int firstChar = lay_.line(top_).start;
            relayout();
            top_ = lay_.lineOf(firstChar);
            if (fmtLines_) store(formatted());
        }
        updateScroll();
        if (alive() && !multi()) scrollToCaret();
        if (alive()) updateCaret();
        if (alive()) invalidate(h, nullptr, false);
        return 0;
    }
    case WM_SETCURSOR:
        return defWindowProc(h, msg, wp, lp);
    case WM_GETDLGCODE: {
        inDialog_ = true;
        u32 c = DLGC_WANTCHARS | DLGC_HASSETSEL | DLGC_WANTARROWS;
        if (multi()) c |= DLGC_WANTALLKEYS;
        if (combo && (wp == VK_RETURN || wp == VK_ESCAPE) && comboDropped(combo)) c |= DLGC_WANTALLKEYS;
        return c;
    }
    case WM_SETFONT:
        font = wp;
        setupFont();
        computeFormat();
        relayout();
        if (haveCaret_) {
            callNumbered(163, api::Args().w(h).w(0).w(1).w(u16(lineH_)));
            caretHidden_ = true;
            hideCaret(false);
        }
        updateScroll();
        if (alive()) { updateCaret(); invalidate(h, nullptr, false); }
        if (alive() && lo16(lp)) updateWindow(h);
        return 0;
    case WM_GETFONT:
        return font;
    case WM_ENABLE:
        repaint(false);
        if (alive() && nativeFramed(w)) redrawFrame(h, focused_);
        return 0;
    case WM_SETFOCUS:
        focused_ = true;
        callNumbered(163, api::Args().w(h).w(0).w(1).w(u16(lineH_)));  // CreateCaret
        haveCaret_ = true;
        caretHidden_ = true;                                           // a new caret starts hidden
        updateCaret();
        redrawFrame(h, true);
        if (hasSel()) redrawLines(lay_.lineOf(selMin()), lay_.lineOf(selMax()));
        notify(EN_SETFOCUS);
        return 0;
    case WM_KILLFOCUS:
        focused_ = false;
        endDrag();
        if (haveCaret_) { haveCaret_ = false; callNumbered(164, {}); }  // DestroyCaret
        redrawFrame(h, false);
        if (alive() && hasSel()) redrawLines(lay_.lineOf(selMin()), lay_.lineOf(selMax()));
        notify(EN_KILLFOCUS);
        return 0;
    case WM_KEYDOWN:
        onKeyDown(wp, false, lp);
        return 0;
    case WM_SYSKEYDOWN:
        onKeyDown(wp, true, lp);
        return 0;
    case WM_SYSCHAR:
        if (wp == VK_BACK) return 0;
        return defWindowProc(h, msg, wp, lp);
    case WM_CHAR:
        for (u16 n = std::clamp<u16>(lo16(lp), 1, 64); n-- && alive();) onChar(u8(wp));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        onMouseDown({s16(lo16(lp)), s16(hi16(lp))}, wp, msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_MOUSEMOVE:
        onMouseMove({s16(lo16(lp)), s16(hi16(lp))});
        return 0;
    case WM_LBUTTONUP:
        endDrag();
        return 0;
    case WM_CANCELMODE:
        endDrag();
        return alive() ? defWindowProc(h, msg, wp, lp) : 0;
    case WM_RBUTTONUP:
        contextMenu({s16(lo16(lp)), s16(hi16(lp))});
        return 0;
    case WM_TIMER:
        if (wp != kDragTimer) return defWindowProc(h, msg, wp, lp);
        if (drag_) onMouseMove(screenToClient(w, cursorPos()));
        else if (timer_) { killTimer(h, timer_); timer_ = 0; }
        return 0;
    case WM_VSCROLL:
    case WM_HSCROLL:
        if (wp == EM_GETTHUMB) return u32(thumb(msg == WM_VSCROLL));
        if (wp == EM_LINESCROLL) return sendMsg(h, EM_LINESCROLL, 0, msg == WM_VSCROLL ? make32(lo16(lp), 0) : make32(0, lo16(lp)));
        onScroll(msg == WM_VSCROLL, wp, s16(lo16(lp)));
        return 0;

    case WM_SETTEXT: {
        if (!setText(lp ? unformatted(mem::str(FarPtr(lp))) : std::string(), false)) return 0;
        if (!multi()) notify(EN_UPDATE);
        if (!alive()) return 1;
        updateScroll();
        if (alive()) { updateCaret(); invalidate(h, nullptr, false); }
        if (alive() && shown()) updateWindow(h);
        if (!multi()) notify(EN_CHANGE);
        return 1;
    }
    case WM_GETTEXT:
        if (!wp || !lp) return 0;
        return u32(mem::putStr(FarPtr(lp), formatted(), wp));
    case WM_GETTEXTLENGTH:
        return u32(formatted().size());
    case WM_CUT:
        if (passChar_) return 0;
        copy();
        if (alive() && !readOnly_) eraseSelection();
        return 0;
    case WM_COPY:
        copy();
        return 0;
    case WM_PASTE:
        paste();
        return 0;
    case WM_CLEAR:
        if (!readOnly_) eraseSelection();
        return 0;
    case WM_UNDO:
    case EM_UNDO:
        if (!undo_.valid || readOnly_) return 0;
        undo();
        return 1;

    case EM_GETSEL:
        return make32(u16(selMin()), u16(selMax()));
    case EM_SETSEL: {
        const u16 a = lo16(lp), b = hi16(lp);
        if (a == 0xFFFF) setSel(caret_, caret_, false);
        else setSel(a, b == 0xFFFF ? size() : b, !wp);
        return 1;
    }
    case EM_GETRECT:
        if (lp) mem::wrRect(FarPtr(lp), fmt_);
        return 1;
    case EM_SETRECT:
    case EM_SETRECTNP:
        if (!multi()) return 0;
        hasCustom_ = lp != 0;
        if (lp) {
            custom_ = mem::rdRect(FarPtr(lp));
            if (custom_.right <= custom_.left) custom_.right = custom_.left + 1;
            if (custom_.bottom <= custom_.top) custom_.bottom = custom_.top + 1;
        }
        computeFormat();
        relayout();
        updateScroll();
        if (alive()) updateCaret();
        if (alive() && msg == EM_SETRECT) repaint(false);
        return 1;
    case EM_SCROLL: {
        const int before = top_;
        onScroll(true, wp, s16(lo16(lp)));
        return u32(s32(top_ - before));
    }
    case EM_LINESCROLL:
        if (!multi()) return 0;
        setTop(top_ + s16(lo16(lp)), false);
        if (alive() && hi16(lp) && !wraps())
            setXoff(std::clamp(xoff_ + s16(hi16(lp)) * avgW_, 0, maxX()), false);
        if (alive()) updateWindow(h);
        return 1;
    case EM_GETMODIFY:
        return modified_;
    case EM_SETMODIFY:
        modified_ = wp;
        return 0;
    case EM_GETLINECOUNT:
        return u32(lay_.count());
    case EM_LINEINDEX: {
        const int l = s16(wp) == -1 ? caretLine() : int(wp);
        return l < lay_.count() ? u32(lay_.line(l).start) : kErr;
    }
    case EM_SETHANDLE:
        if (!multi() || !wp) return 0;
        hText_ = wp;
        exposed_ = true;
        setText(unformatted(readBlock()), true);
        updateScroll();
        if (alive()) { updateCaret(); repaint(false); }
        return 0;
    case EM_GETHANDLE:
        if (!multi() || !hText_) return 0;
        exposed_ = true;
        store(formatted());
        return hText_;
    case EM_GETTHUMB:
        return u32(thumb(true));
    case EM_LINELENGTH:
        return lineLength(s16(wp));
    case EM_REPLACESEL: {
        std::string s = lp ? filter(mem::str(FarPtr(lp))) : std::string();
        if (!multi()) s = s.substr(0, s.find_first_of("\r\n"));
        const int a = selMin(), b = selMax();
        if (a != b || !s.empty()) userReplace(a, b, s, false, false);
        return 0;
    }
    case EM_SETFONT:
        return 0;
    case EM_GETLINE: {
        if (!lp) return 0;
        if (!multi()) wp = 0;          // documented: a single line control ignores the line number
        if (wp >= lay_.count()) return 0;
        const EditLine& l = lay_.line(wp);
        const FarPtr p(lp);
        const u16 n = u16(std::min<int>(mem::rd16(p), l.end - l.start));
        if (n) std::memcpy(mem::ptr(p, n), text_.data() + l.start, n);
        return n;
    }
    case EM_LIMITTEXT:
        limit_ = wp ? wp : kMaxText;
        return 0;
    case EM_CANUNDO:
        return undo_.valid && !readOnly_;
    case EM_EMPTYUNDOBUFFER:
        emptyUndo();
        return 0;
    case EM_FMTLINES:
        if (!multi()) return 0;
        fmtLines_ = wp;
        store(formatted());
        return wp != 0;
    case EM_LINEFROMCHAR: {
        const int i = wp == 0xFFFF ? selMin() : int(wp);
        return u32(lay_.lineOf(std::min(i, size())));
    }
    case EM_SETWORDBREAK:
    case EM_SETWORDBREAKPROC:
        breakProc_ = FarPtr(lp);
        relayout();
        updateScroll();
        if (alive()) repaint(false);
        return 1;
    case EM_GETWORDBREAKPROC:
        return breakProc_.v;
    case EM_SETTABSTOPS:
        if (!multi()) return 0;
        setupTabs(wp, FarPtr(lp));
        relayout();
        updateScroll();
        if (alive()) { updateCaret(); invalidate(h, nullptr, false); }
        return 1;
    case EM_SETPASSWORDCHAR:
        passChar_ = u8(wp);
        if (wp) w->style |= ES_PASSWORD; else w->style &= ~ES_PASSWORD;
        relayout();
        updateCaret();
        repaint(false);
        return 1;
    case EM_GETPASSWORDCHAR:
        return passChar_;
    case EM_GETFIRSTVISIBLELINE:
        if (multi()) return u32(top_);
        {   // single line: first visible character
            const std::vector<int> p = lay_.positions(text_, lay_.line(0));
            return u32(std::lower_bound(p.begin(), p.end(), xoff_) - p.begin());
        }
    case EM_SETREADONLY:
        readOnly_ = wp;
        if (wp) w->style |= ES_READONLY; else w->style &= ~ES_READONLY;
        return 1;
    default:
        return defWindowProc(h, msg, wp, lp);
    }
}
}  // namespace

u32 editProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    auto c = ctlEnsure<Edit>(h);
    return c ? c->proc(msg, wp, lp) : defWindowProc(h, msg, wp, lp);
}
void editSetCombo(HWND16 edit, HWND16 combo) { if (auto c = ctlAs<Edit>(edit)) c->combo = combo; }

void registerEditClass() { registerBuiltinClass("EDIT", CS_DBLCLKS | CS_GLOBALCLASS, editProc, 6, IDC_IBEAM); }
}  // namespace user
