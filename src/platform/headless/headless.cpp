// HeadlessPlatform: window state and services; no drawing, no script logic.
#include "platform/headless/headless_internal.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "core/memory.h"
#include "core/task.h"
#include "platform/mainqueue.h"

namespace headless {

HeadlessPlatform* g_headless = nullptr;

std::string oneLine(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == '\n') r += "\\n";
        else if (c != '\r') r += c;
    }
    return r;
}

std::string itemKey(const std::string& s) {
    std::string r;
    for (char c : s) if (c != '&') r += char(c >= 'A' && c <= 'Z' ? c + 32 : c);
    size_t tab = r.find('\t');
    if (tab != std::string::npos) r.resize(tab);
    while (!r.empty() && (r.back() == '.' || r.back() == ' ')) r.pop_back();
    if (r.size() >= 3 && r.compare(r.size() - 3, 3, "\xE2\x80\xA6") == 0) r.resize(r.size() - 3);
    return r;
}

HeadlessPlatform::HeadlessPlatform(const Options& o) : opt(o) {
    g_headless = this;
    // Same threading as on the desktop: main thread work is queued and served by the script loop.
    mainqueue::install({});
}

void HeadlessPlatform::out(const char* tag, const std::string& line) {
    std::string l = std::string(tag) + (line.empty() ? "" : " ") + oneLine(line);
    {
        std::lock_guard<std::mutex> lk(mu);
        log.push_back(l);
    }
    puts(l.c_str());
    fflush(stdout);
    ++activity;
}

std::optional<std::string> HeadlessPlatform::takeAnswer() {
    std::lock_guard<std::mutex> lk(mu);
    if (answers.empty()) return {};
    std::string a = std::move(answers.front());
    answers.pop_front();
    return a;
}

// ---- windows -------------------------------------------------------------------------------------
HWinRef HeadlessPlatform::find(HostWin w) const {
    for (const HWinRef& h : z) if (h->id == w) return h;
    return nullptr;
}
HWinRef HeadlessPlatform::topWindow() const {
    if (HWinRef a = find(active); a && a->visible && !a->minimized) return a;
    for (const HWinRef& h : z) if (h->visible && !h->minimized) return h;
    return nullptr;
}
HWinRef HeadlessPlatform::windowAt(Point p) const {
    for (const HWinRef& h : z) if (h->visible && !h->minimized && h->desc.frame.contains(p.x, p.y)) return h;
    return nullptr;
}
HWinRef HeadlessPlatform::menuOwner(bool* enabled) const {
    if (enabled) *enabled = true;
    HWinRef w = topWindow();
    for (int hop = 0; w && !w->menu && hop < 16; ++hop) w = find(w->desc.owner);
    if (!w) for (const HWinRef& h : z) if (h->visible && h->menu) { w = h; break; }
    if (w && enabled) *enabled = w->enabled;
    return w;
}

HostWin HeadlessPlatform::createWindow(const HostWindowDesc& d, std::shared_ptr<Surface> s) {
    std::lock_guard<std::mutex> lk(mu);
    auto w = std::make_shared<HWin>();
    w->id = nextId++;
    w->desc = d;
    w->surface = std::move(s);
    z.insert(z.begin(), w);
    ++activity;
    return w->id;
}
void HeadlessPlatform::destroyWindow(HostWin id) {
    std::lock_guard<std::mutex> lk(mu);
    std::erase_if(z, [&](const HWinRef& h) { return h->id == id; });
    if (capture == id) capture = 0;
    if (active == id) { active = 0; activePending = true; activeLost = std::chrono::steady_clock::now(); }
    ++activity;
}
void HeadlessPlatform::updateWindow(HostWin id, const HostWindowDesc& d, std::shared_ptr<Surface> s) {
    std::lock_guard<std::mutex> lk(mu);
    if (HWinRef w = find(id)) {
        w->desc = d;
        if (s) w->surface = std::move(s);
        ++activity;
    }
}

// Moves a window directly below `after` (0 = top) together with everything it owns.
void HeadlessPlatform::raiseLocked(HostWin id, HostWin after) {
    auto owns = [&](const HWinRef& h) {
        HostWin o = h->desc.owner;
        for (int hop = 0; o && hop < 16; ++hop) {
            if (o == id) return true;
            HWinRef p = find(o);
            o = p ? p->desc.owner : 0;
        }
        return false;
    };
    HWinRef self = find(id);
    if (!self) return;
    std::vector<HWinRef> group, rest;
    for (const HWinRef& h : z) (h != self && owns(h) ? group : rest).push_back(h);
    std::erase(rest, self);
    group.push_back(self);
    size_t pos = 0;
    if (after) for (size_t i = 0; i < rest.size(); ++i) if (rest[i]->id == after) pos = i + 1;
    if (!self->desc.topmost) while (pos < rest.size() && rest[pos]->desc.topmost) ++pos;
    rest.insert(rest.begin() + long(pos), group.begin(), group.end());
    z = std::move(rest);
}

void HeadlessPlatform::showWindow(HostWin id, bool show, bool act, bool minimized, bool maximized) {
    std::lock_guard<std::mutex> lk(mu);
    HWinRef w = find(id);
    if (!w) return;
    bool first = !w->visible && show;
    w->visible = show;
    w->minimized = show && minimized;
    w->maximized = show && maximized;
    if (show && !minimized) {
        if (act) active = id;
        if (act || first) raiseLocked(id, act || !active || w->desc.owner || w->desc.popup ? 0 : active);
    } else if (active == id) {
        active = 0;
        activePending = true;
        activeLost = std::chrono::steady_clock::now();
    }
    ++activity;
}
void HeadlessPlatform::raise(HostWin id, HostWin after) {
    std::lock_guard<std::mutex> lk(mu);
    raiseLocked(id, after);
    ++activity;
}
void HeadlessPlatform::activate(HostWin id) {
    std::lock_guard<std::mutex> lk(mu);
    if (!find(id)) return;
    active = id;
    raiseLocked(id, 0);
    ++activity;
}
void HeadlessPlatform::enable(HostWin id, bool on) {
    std::lock_guard<std::mutex> lk(mu);
    if (HWinRef w = find(id)) w->enabled = on;
    ++activity;
}
void HeadlessPlatform::present(HostWin, Rect) { ++activity; }
void HeadlessPlatform::setDocumentPath(HostWin id, const std::string& p) {
    std::lock_guard<std::mutex> lk(mu);
    if (HWinRef w = find(id)) w->documentPath = p;
}
void HeadlessPlatform::setMenu(HostWin id, std::shared_ptr<MenuModel> m) {
    std::lock_guard<std::mutex> lk(mu);
    if (HWinRef w = find(id)) w->menu = std::move(m);
    ++activity;
}

u16 HeadlessPlatform::trackPopup(HostWin owner, std::shared_ptr<MenuModel> m, int x, int y, bool, const sched::Serve& serve) {
    if (!m) return 0;
    auto p = std::make_shared<Popup>();
    p->owner = owner;
    p->model = m;
    p->at = {x, y};
    std::string items;
    for (const auto& i : m->items) items += (items.empty() ? "" : "|") + (i.separator ? "-" : i.text);
    out("POPUP", items);
    if (auto a = takeAnswer()) {
        for (const auto& i : m->items) if (itemKey(i.text) == itemKey(*a)) return i.enabled ? i.id : 0;
        return u16(atoi(a->c_str()));
    }
    if (!scripted) return 0;
    sched::awaitHost([&](std::function<void()> finish) {
        std::lock_guard<std::mutex> lk(mu);
        p->finish = std::move(finish);
        p->below = std::exchange(popup, p);
    }, serve, [&] { closeMenu(m); });
    ++activity;
    return p->result;
}
void HeadlessPlatform::closeMenu(std::shared_ptr<MenuModel> m) {
    std::function<void()> finish;
    {
        std::lock_guard<std::mutex> lk(mu);
        std::shared_ptr<Popup>* at = &popup;
        while (*at && (*at)->model != m) at = &(*at)->below;
        if (!m || !*at) return;                              // the scripts open no menus in the menu bar
        finish = std::move((*at)->finish);
        *at = std::shared_ptr<Popup>((*at)->below);
    }
    out("POPUP", "closed");
    if (m->hmenu) hostevents::popupClosed();
    finish();
}
bool HeadlessPlatform::answerPopup(u16 id) {
    std::function<void()> finish;
    bool program = false;
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!popup) return false;
        popup->result = id;
        program = popup->model->hmenu;
        finish = std::move(popup->finish);
        popup = std::shared_ptr<Popup>(popup->below);
    }
    if (program) hostevents::popupClosed();
    finish();
    return true;
}

// ---- input state ---------------------------------------------------------------------------------
void HeadlessPlatform::setCapture(HostWin w) { std::lock_guard<std::mutex> lk(mu); capture = w; }
void HeadlessPlatform::setCursor(const HostCursor& c) { std::lock_guard<std::mutex> lk(mu); cursorShape = c; }
Point HeadlessPlatform::cursorPos() { std::lock_guard<std::mutex> lk(mu); return cursor; }
void HeadlessPlatform::warpCursor(Point p) { std::lock_guard<std::mutex> lk(mu); cursor = p; }

// ---- services ------------------------------------------------------------------------------------
void HeadlessPlatform::beep(u16 t) { out("BEEP", std::to_string(t)); }

bool HeadlessPlatform::messageBox(MessageBoxReq& r) {
    if (emulateDialogs) return false;
    out("MSGBOX", r.title + "|" + r.text + "|" + std::to_string(r.type));
    static constexpr int kSets[6][3] = {{1, 0, 0}, {1, 2, 0}, {3, 4, 5}, {6, 7, 2}, {6, 7, 0}, {4, 2, 0}};
    const int* set = kSets[(r.type & 15) < 6 ? r.type & 15 : 0];
    int def = (r.type >> 8) & 3;
    r.result = def < 3 && set[def] ? set[def] : set[0];
    if (auto a = takeAnswer()) {
        static constexpr const char* kNames[] = {"", "ok", "cancel", "abort", "retry", "ignore", "yes", "no"};
        std::string k = itemKey(*a);
        int id = atoi(k.c_str());
        for (int i = 1; i < 8; ++i) if (k == kNames[i]) id = i;
        bool offered = false;
        for (int i = 0; i < 3; ++i) offered |= id && set[i] == id;
        if (offered) r.result = id;
        else out("WARNING", "answer \"" + *a + "\" is no button of this message box");
    }
    sched::blocking([] {});   // other tasks may run while the box is "open"
    return true;
}

bool HeadlessPlatform::fileDialog(FileDialogReq& r) {
    if (emulateDialogs) return false;
    std::string f;
    for (const auto& x : r.filters) {
        f += (f.empty() ? "" : ",") + x.label + "=";
        for (size_t i = 0; i < x.patterns.size(); ++i) f += (i ? ";" : "") + x.patterns[i];
    }
    out("FILEDLG", std::string(r.save ? "save" : "open") + "|" + r.title + "|" + r.initialHostDir + "|" + r.initialName + "|" + f);
    r.results.clear();
    if (auto a = takeAnswer(); a && itemKey(*a) != "cancel" && !a->empty()) {
        std::filesystem::path p(*a);
        if (p.is_relative()) p = std::filesystem::absolute(r.initialHostDir.empty() ? p : std::filesystem::path(r.initialHostDir) / p);
        r.results.push_back(p.lexically_normal().string());
    }
    sched::blocking([] {});
    return true;
}
bool HeadlessPlatform::colorDialog(ColorDialogReq& r) {
    if (emulateDialogs) return false;
    char b[16];
    snprintf(b, sizeof b, "#%06X", r.rgb & 0xFFFFFF);
    out("COLORDLG", b);
    r.ok = true;
    if (auto a = takeAnswer()) {
        if (itemKey(*a) == "cancel") r.ok = false;
        else r.rgb = u32(strtoul(a->c_str() + (a->starts_with("#") ? 1 : 0), nullptr, 16)) & 0xFFFFFF;
    }
    return true;
}
bool HeadlessPlatform::fontDialog(FontDialogReq& r) {
    if (emulateDialogs) return false;
    out("FONTDLG", r.face + "|" + std::to_string(r.pointSize) + (r.bold ? "|bold" : "") + (r.italic ? "|italic" : ""));
    r.ok = true;
    // "Arial,12,bold,italic"
    if (auto a = takeAnswer()) {
        if (itemKey(*a) == "cancel") { r.ok = false; return true; }
        size_t pos = 0;
        for (int field = 0; pos <= a->size(); ++field) {
            size_t c = std::min(a->find(',', pos), a->size());
            std::string v = a->substr(pos, c - pos);
            if (field == 0) { if (!v.empty()) r.face = v; r.bold = r.italic = false; }
            else if (v == "bold") r.bold = true;
            else if (v == "italic") r.italic = true;
            else if (atof(v.c_str()) > 0) r.pointSize = atof(v.c_str());
            pos = c + 1;
        }
    }
    return true;
}
bool HeadlessPlatform::printDialog(PrintDialogReq& r) {
    if (emulateDialogs) return false;
    out("PRINTDLG", r.setupOnly ? "setup" : "print");
    r.ok = true;
    if (r.printer.empty()) r.printer = "Headless";
    if (auto a = takeAnswer()) r.ok = itemKey(*a) != "cancel";
    return true;
}
void HeadlessPlatform::submitPrintJob(const std::string& pdf, const std::string& title, int copies, bool) {
    std::string where = pdf;
    if (!opt.screenshotDir.empty()) {
        std::filesystem::path to = std::filesystem::path(opt.screenshotDir) / ("print-" + std::to_string(++printed) + ".pdf");
        std::error_code ec;
        std::filesystem::copy_file(pdf, to, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) where = to.string();
    }
    out("PRINT", title + "|" + std::to_string(copies) + "|" + where);
}
void HeadlessPlatform::setClipboard(const ClipboardData& d) {
    std::lock_guard<std::mutex> lk(mu);
    clip = d;
    ++clipSerial;
}
ClipboardData HeadlessPlatform::getClipboard() { std::lock_guard<std::mutex> lk(mu); return clip; }
bool HeadlessPlatform::openExternal(const std::string& w) { out("OPEN", w); return true; }
void HeadlessPlatform::setAppIdentity(const std::string& n, const HostImage& icon) {
    out("APP", n + "|" + std::to_string(icon.w) + "x" + std::to_string(icon.h));
    std::lock_guard<std::mutex> lk(mu);
    if (!n.empty()) appName = n;
    if (icon) appIcon = icon;
}
void HeadlessPlatform::appCrashed(const std::string& n, const std::string& details) {
    out("CRASH", n + "|" + details);
    std::lock_guard<std::mutex> lk(mu);
    crashed = true;
}

}  // namespace headless
