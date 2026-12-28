// Menus. An HMENU is a plain list of items; nothing is ever drawn here. The menu of a top-level window is
// handed to the host as a MenuModel and appears in the Mac menu bar, popups are tracked by the host.
//
// Models travel to the host in three ways: attachMenu (window got a menu), flushMenus (a program changed
// items; collected and sent when it is idle) and hostevents::menuWillOpen (the user opens a menu and the
// program gets its WM_INITMENU / WM_INITMENUPOPUP first).
#include <algorithm>
#include <atomic>
#include <map>

#include "platform/keymap.h"
#include "platform/mainwait.h"
#include "user/controls.h"
#include "user/msgq.h"
#include "user/wnd_private.h"

namespace user {
namespace {

using sched::Clock;
using std::chrono::milliseconds;

struct Item {
    u16 flags = 0;                 // MF_* without position/command bits
    u16 id = 0;                    // command, or the popup's handle with MF_POPUP
    std::string text;              // raw: '&' and tab included
    u32 data = 0;                  // owner-draw value or bitmap handle
    u16 bmpUnchecked = 0, bmpChecked = 0;
    HostImage image;               // last owner-draw rendering
    u16 imageState = 0xFFFF;
};
struct Menu {
    HMENU16 h = 0;
    std::vector<Item> items;
    Task* owner = nullptr;
    HWND16 sysOf = 0;              // system menu of this window
    u32 walk = 0;                  // the last walk that came by, see firstVisit()
};
std::map<HMENU16, std::unique_ptr<Menu>> g_menus;
u16 g_nextHandle = 0x4000;         // 0x4000..0x7FFC, away from window and GDI handles
std::set<HMENU16> g_dirty;

constexpr u16 kStateBits = MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_POPUP | MF_MENUBARBREAK | MF_MENUBREAK | MF_BITMAP |
                           MF_OWNERDRAW | MF_SEPARATOR | MF_USECHECKBITMAPS | MF_HELP;

// What the main thread may look at while the guest is busy.
std::mutex g_modelMu;
std::map<HMENU16, std::shared_ptr<MenuModel>> g_lastModel;
struct Attached { HostWin host = 0; std::shared_ptr<MenuModel> model; };
std::map<HWND16, Attached> g_attached;                     // guest side: what the host shows

// The pop-up menu a program has opened with TrackPopupMenu. There is never more than one on the screen in the whole system.
struct Popup {
    HWND16 h;                                                // who hears of it
    u32 serial;
    std::shared_ptr<MenuModel> model;                        // set as soon as the host has it
    bool ended = false;                                      // nothing more is reported: EndMenu, or its window is gone
    bool idle = true;                                        // WM_ENTERIDLE is due when there is nothing else to do
    std::optional<u16> quit;                                 // a WM_QUIT that came meanwhile, for the program's own loop
    std::pair<HMENU16, u16> selected{};                      // what the last WM_MENUSELECT was about
    explicit Popup(HWND16 h_);
    ~Popup();
    void end();
};
// The host closes a menu before the program is back from TrackPopupMenu, which may take long: a message it handles
// meanwhile can have a dialog box open. All that time other menus work as usual, so there are two answers to "is a menu
// open?": the serial says it for the host, g_popup is the latest one whose TrackPopupMenu still runs.
Popup* g_popup = nullptr;
std::atomic<u32> g_popupSerial{0};                          // of the menu on the screen or about to be; 0 = none
Popup* openPopup() { return g_popupSerial ? g_popup : nullptr; }
Popup::Popup(HWND16 h_) : h(h_) { static u32 serials; g_popup = this; g_popupSerial = serial = ++serials ? serials : ++serials; }
Popup::~Popup() {
    if (g_popup == this) { g_popup = nullptr; g_popupSerial = 0; }
    if (!quit) return;
    Queue& q = myQueue();
    q.quit = true;
    q.quitCode = *quit;
}
void Popup::end() {
    if (ended) return;
    ended = true;
    if (model) platform().closeMenu(model);
}
struct {                                                     // user is in the menu bar
    HWND16 h = 0;
    bool active = false;
    Clock::time_point last;
    std::set<HMENU16> opened;                                // the program was told about these; kept for the command that follows
} g_session;

Menu* menu(HMENU16 h) { auto it = g_menus.find(h); return it == g_menus.end() ? nullptr : it->second.get(); }
bool isSep(const Item& i) { return (i.flags & MF_SEPARATOR) || (i.text.empty() && !(i.flags & (MF_POPUP | MF_BITMAP | MF_OWNERDRAW))); }
bool isOff(const Item& i) { return i.flags & (MF_GRAYED | MF_DISABLED); }

Menu* newMenu() {
    for (int tries = 0; tries < 0x1000; tries++) {
        u16 h = g_nextHandle;
        g_nextHandle = g_nextHandle >= 0x7FFC ? 0x4000 : u16(g_nextHandle + 4);
        if (g_menus.count(h)) continue;
        auto m = std::make_unique<Menu>();
        m->h = h;
        m->owner = sched::cur();
        return (g_menus[h] = std::move(m)).get();
    }
    return nullptr;
}

struct Found { Menu* m = nullptr; int pos = -1; explicit operator bool() const { return m && pos >= 0; } Item& item() const { return m->items[size_t(pos)]; } };

// A program can use the same popup in many places and even put a menu into its own popup. Whoever searches a menu
// with its popups looks at each of them once: startWalk(), then firstVisit() for every menu on the way.
u32 g_walk = 0;
void startWalk() { g_walk++; }
bool firstVisit(Menu* m) {
    if (!m || m->walk == g_walk) return false;
    m->walk = g_walk;
    return true;
}

Found findBelow(Menu* m, u16 id) {
    if (!firstVisit(m)) return {};
    for (size_t i = 0; i < m->items.size(); i++) {
        Item& it = m->items[i];
        if (it.flags & MF_POPUP) {
            if (Found f = findBelow(menu(it.id), id)) return f;
        } else if (it.id == id && !(id == 0 && isSep(it))) {
            return {m, int(i)};
        }
    }
    return {};
}
Found findId(Menu* m, u16 id) {
    if (!m) return {};
    startWalk();
    if (Found f = findBelow(m, id)) return f;
    for (size_t i = 0; i < m->items.size(); i++)            // a popup's handle also names its item
        if ((m->items[i].flags & MF_POPUP) && m->items[i].id == id) return {m, int(i)};
    return {};
}
Found find(HMENU16 h, u16 item, u16 flags) {
    Menu* m = menu(h);
    if (!m) return {};
    if (flags & MF_BYPOSITION) return item < m->items.size() ? Found{m, int(item)} : Found{};
    return findId(m, item);
}
bool containsBelow(HMENU16 root, const std::function<bool(HMENU16)>& pred) {
    Menu* m = menu(root);
    if (!firstVisit(m)) return false;
    if (pred(root)) return true;
    for (const Item& i : m->items) if ((i.flags & MF_POPUP) && containsBelow(i.id, pred)) return true;
    return false;
}
bool contains(HMENU16 root, const std::function<bool(HMENU16)>& pred) { startWalk(); return containsBelow(root, pred); }

// ---- labels --------------------------------------------------------------------------------------
std::string stripLabel(std::string_view raw, std::string* accel) {
    std::string out;
    size_t tab = raw.find('\t');
    if (accel) *accel = tab == std::string_view::npos ? "" : text::toUtf8(raw.substr(tab + 1));
    raw = raw.substr(0, tab);
    for (size_t i = 0; i < raw.size(); i++) {
        if (raw[i] == '\b' || raw[i] == '\a') continue;         // right-alignment marks
        if (raw[i] == '&') {
            if (i + 1 < raw.size() && raw[i + 1] == '&') { out += '&'; i++; }
            continue;
        }
        out += raw[i];
    }
    return text::toUtf8(out);
}
char mnemonicOf(std::string_view raw) {
    for (size_t i = 0; i + 1 < raw.size() && raw[i] != '\t'; i++) {
        if (raw[i] != '&') continue;
        if (raw[i + 1] == '&') { i++; continue; }
        return raw[i + 1];
    }
    return 0;
}

struct AccelLabel { u8 vk = 0; bool ctrl = false, shift = false, alt = false; };
AccelLabel parseAccel(std::string_view label) {
    AccelLabel a;
    std::string s = text::upperStr(label);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    static const std::pair<const char*, int> kMods[] = {{"CTRL", 1}, {"CTL", 1}, {"CONTROL", 1}, {"STRG", 1}, {"SHIFT", 2}, {"UMSCHALT", 2},
                                                        {"UMSCH", 2}, {"MAJ", 2}, {"ALT", 4}};
    for (;;) {
        while (!s.empty() && s[0] == ' ') s.erase(0, 1);
        if (s.size() > 1 && s[0] == '^') { a.ctrl = true; s.erase(0, 1); continue; }
        size_t plus = s.find_first_of("+-", 1);
        if (plus == std::string::npos || plus + 1 >= s.size()) break;
        std::string word = s.substr(0, plus);
        while (!word.empty() && word.back() == ' ') word.pop_back();
        int mod = 0;
        for (auto& [n, v] : kMods) if (word == n) mod = v;
        if (!mod) break;
        if (mod == 1) a.ctrl = true; else if (mod == 2) a.shift = true; else a.alt = true;
        s.erase(0, plus + 1);
    }
    static const std::pair<const char*, u8> kKeys[] = {{"ENTF", u8(VK_DELETE)}, {"EINFG", u8(VK_INSERT)}, {"R\xDC" "CK", u8(VK_BACK)}, {"EINGABE", u8(VK_RETURN)},
                                                       {"POS1", u8(VK_HOME)}, {"ENDE", u8(VK_END)}, {"BILD AUF", u8(VK_PRIOR)}, {"BILD AB", u8(VK_NEXT)},
                                                       {"LEERTASTE", u8(VK_SPACE)}, {"ENTFERNEN", u8(VK_DELETE)}};
    for (auto& [n, v] : kKeys) if (s == n) a.vk = v;
    if (!a.vk && !s.empty()) a.vk = keymap::fromName(s).vk;
    return a;
}

// ---- owner-draw and bitmaps ----------------------------------------------------------------------
HostImage keyOut(HostImage img, u32 key) {       // key colour becomes transparent
    for (u32& p : img.px) if ((p & 0xFFFFFF) == (key & 0xFFFFFF)) p = 0;
    return img;
}

void renderOwnerDrawItem(HMENU16 hm, size_t index, HWND16 owner) {
    auto item = [&]() -> Item* { Menu* m = menu(hm); return m && index < m->items.size() ? &m->items[index] : nullptr; };
    Item* it = item();
    if (!it || !wnd(owner)) return;
    u16 state = 0;
    if (it->flags & MF_GRAYED) state |= ODS_GRAYED;
    if (it->flags & MF_DISABLED) state |= ODS_DISABLED;
    if (it->flags & MF_CHECKED) state |= ODS_CHECKED;
    api::Scratch s(26);
    mem::wr16(s.ptr(0), ODT_MENU);
    mem::wr16(s.ptr(4), it->id);
    mem::wr32(s.ptr(10), it->data);
    sendMsg(owner, WM_MEASUREITEM, 0, s.ptr().v);
    int w = std::clamp<int>(mem::rd16(s.ptr(6)), 1, 1000), h = std::clamp<int>(mem::rd16(s.ptr(8)), 1, 500);
    it = item();
    if (!it || !wnd(owner)) return;

    u32 back = gdi::sysColor(COLOR_MENU);
    u32 px = 0xFF000000u | ((back & 0xFF) << 16) | (back & 0xFF00) | ((back >> 16) & 0xFF);
    auto surf = std::make_shared<Surface>(w, h, 1);
    std::fill(surf->px.begin(), surf->px.end(), px);
    HDC16 dc = gdi::createWindowDC(owner);
    if (!dc) return;
    gdi::bindWindowDC(dc, surf, 0, 0, w, h, Region(Rect{0, 0, w, h}), [](Rect) {});
    gdi::setBkColor(dc, back);
    gdi::setTextColor(dc, gdi::sysColor(it->flags & MF_GRAYED ? COLOR_GRAYTEXT : COLOR_MENUTEXT));
    mem::wr16(s.ptr(0), ODT_MENU);
    mem::wr16(s.ptr(2), 0);
    mem::wr16(s.ptr(4), it->id);
    mem::wr16(s.ptr(6), ODA_DRAWENTIRE);
    mem::wr16(s.ptr(8), state);
    mem::wr16(s.ptr(10), hm);
    mem::wr16(s.ptr(12), dc);
    mem::wrRect(s.ptr(14), Rect{0, 0, w, h});
    mem::wr32(s.ptr(22), it->data);
    sendMsg(owner, WM_DRAWITEM, 0, s.ptr().v);
    gdi::unbindWindowDC(dc);
    gdi::deleteDC(dc);
    it = item();
    if (!it) return;
    HostImage img;
    img.w = w; img.h = h;
    img.px = surf->px;
    it->image = keyOut(std::move(img), px);
    it->imageState = u16(it->flags & kStateBits);
}

void renderOwnerDraw(HMENU16 h, HWND16 owner) {
    Menu* m;
    for (size_t i = 0; (m = menu(h)) && i < m->items.size(); i++)
        if (m->items[i].flags & MF_OWNERDRAW) renderOwnerDrawItem(h, i, owner);
}

// ---- models --------------------------------------------------------------------------------------
// How far owner-draw items are brought up to date: everything, just this level, or not at all.
enum class Render { All, Level, Cached };

// The model holds a popup once for every place it is used in, so its size has a limit of its own.
constexpr int kMaxModelItems = 20000;
std::shared_ptr<MenuModel> buildModel(HMENU16 h, HWND16 owner, Render render, int depth, int& room) {
    Menu* m = menu(h);
    if (!m || depth > 12) return nullptr;
    if (render != Render::Cached) renderOwnerDraw(h, owner);
    auto mm = std::make_shared<MenuModel>();
    mm->hmenu = h;
    Render below = render == Render::All ? Render::All : Render::Cached;
    for (size_t i = 0; (m = menu(h)) && i < m->items.size() && room > 0; i++, room--) {
        const Item& it = m->items[i];
        MenuItemModel x;
        x.id = it.id;
        x.columnBreak = it.flags & (MF_MENUBREAK | MF_MENUBARBREAK);
        x.enabled = !isOff(it);
        x.checked = it.flags & MF_CHECKED;
        if (it.flags & MF_BITMAP) {
            x.image = gdi::bitmapToImage(HGDIOBJ16(it.data));
        } else if (it.flags & MF_OWNERDRAW) {
            x.image = it.image;
            x.checked = false;                              // part of the drawing
            if (!x.image) x.text = "Item " + std::to_string(i + 1);
        } else if (isSep(it)) {
            x.separator = true;
        } else {
            x.text = stripLabel(it.text, &x.accel);
        }
        if ((it.flags & MF_USECHECKBITMAPS) && !x.image) {
            if (u16 b = it.flags & MF_CHECKED ? it.bmpChecked : it.bmpUnchecked) {
                x.image = keyOut(gdi::bitmapToImage(b), 0xFFFFFF);
                x.checked = false;
            }
        }
        if (it.flags & MF_POPUP) {
            x.separator = false;
            HMENU16 sub = it.id;
            x.sub = buildModel(sub, owner, below, depth + 1, room);
            if (!x.sub) { x.sub = std::make_shared<MenuModel>(); x.sub->hmenu = sub; }
        }
        mm->items.push_back(std::move(x));
    }
    std::lock_guard<std::mutex> lk(g_modelMu);
    g_lastModel[h] = mm;
    return mm;
}
std::shared_ptr<MenuModel> buildModel(HMENU16 h, HWND16 owner, Render render) {
    int room = kMaxModelItems;
    return buildModel(h, owner, render, 0, room);
}

bool sameModel(const MenuModel* a, const MenuModel* b) {
    if (!a || !b) return a == b;
    if (a->hmenu != b->hmenu || a->items.size() != b->items.size()) return false;
    for (size_t i = 0; i < a->items.size(); i++) {
        const MenuItemModel &x = a->items[i], &y = b->items[i];
        if (x.id != y.id || x.text != y.text || x.accel != y.accel || x.separator != y.separator || x.enabled != y.enabled ||
            x.checked != y.checked || x.columnBreak != y.columnBreak || x.image.w != y.image.w || x.image.px != y.image.px ||
            !sameModel(x.sub.get(), y.sub.get())) return false;
    }
    return true;
}

// ---- system menus --------------------------------------------------------------------------------
void addItem(Menu* m, u16 flags, u16 id, const char* text) {
    Item i;
    i.flags = flags; i.id = id; i.text = text;
    m->items.push_back(std::move(i));
}
void fillSystemMenu(Menu* m, const Wnd* w) {
    m->items.clear();
    bool dialog = (w->exStyle & WS_EX_DLGMODALFRAME) && !(w->style & (WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX));
    if (dialog) {
        addItem(m, 0, SC_MOVE, "&Move");
        addItem(m, 0, SC_CLOSE, "&Close\tAlt+F4");
        return;
    }
    addItem(m, 0, SC_RESTORE, "&Restore");
    addItem(m, 0, SC_MOVE, "&Move");
    addItem(m, 0, SC_SIZE, "&Size");
    addItem(m, 0, SC_MINIMIZE, "Mi&nimize");
    addItem(m, 0, SC_MAXIMIZE, "Ma&ximize");
    addItem(m, MF_SEPARATOR, 0, "");
    addItem(m, 0, SC_CLOSE, w->isChild() ? "&Close\tCtrl+F4" : "&Close\tAlt+F4");
    addItem(m, MF_SEPARATOR, 0, "");
    if (w->isChild()) addItem(m, 0, SC_NEXTWINDOW, "Nex&t\tCtrl+F6");
    else addItem(m, 0, SC_TASKLIST, "S&witch To...\tCtrl+Esc");
}
void updateSystemMenu(const Wnd* w) {
    Menu* m = menu(w->sysMenu);
    if (!m) return;
    bool min = w->style & WS_MINIMIZE, max = w->style & WS_MAXIMIZE;
    for (Item& i : m->items) {
        bool on;
        switch (i.flags & (MF_POPUP | MF_SEPARATOR) ? 0 : i.id) {
        case SC_RESTORE: on = min || max; break;
        case SC_MOVE: on = !max; break;
        case SC_SIZE: on = (w->style & WS_THICKFRAME) && !min && !max; break;
        case SC_MINIMIZE: on = (w->style & WS_MINIMIZEBOX) && !min; break;
        case SC_MAXIMIZE: on = (w->style & WS_MAXIMIZEBOX) && !max; break;
        default: continue;
        }
        i.flags = u16((i.flags & ~(MF_GRAYED | MF_DISABLED)) | (on ? 0 : MF_GRAYED));
    }
}
// Commands a program added to its system menu ("About ...") have no place in a Mac title bar; they are
// offered in a menu of their own at the end of the menu bar.
std::shared_ptr<MenuModel> systemExtras(const Wnd* w) {
    Menu* m = menu(w->sysMenu);
    if (!m) return nullptr;
    auto full = buildModel(m->h, w->h, Render::Cached);
    auto out = std::make_shared<MenuModel>();
    out->hmenu = m->h;
    for (MenuItemModel& i : full->items) {
        if (i.separator) {
            if (!out->items.empty() && !out->items.back().separator) out->items.push_back(i);
        } else if (i.id < 0xF000 || i.sub) {
            out->items.push_back(i);
        }
    }
    while (!out->items.empty() && out->items.back().separator) out->items.pop_back();
    if (out->items.empty()) return nullptr;
    std::lock_guard<std::mutex> lk(g_modelMu);
    return g_lastModel[m->h] = out;
}

// ---- opening menus -------------------------------------------------------------------------------
// Position of the popup in its parent menu; -1 when it is a root.
int indexBelow(HMENU16 root, HMENU16 popup) {
    Menu* m = menu(root);
    if (!firstVisit(m)) return -1;
    for (size_t i = 0; i < m->items.size(); i++) {
        if (!(m->items[i].flags & MF_POPUP)) continue;
        if (m->items[i].id == popup) return int(i);
        int r = indexBelow(m->items[i].id, popup);
        if (r >= 0) return r;
    }
    return -1;
}
int indexInParent(HMENU16 root, HMENU16 popup) { startWalk(); return indexBelow(root, popup); }
bool belongsToSystem(const Wnd* w, HMENU16 m) {
    return w->sysMenu && contains(w->sysMenu, [&](HMENU16 x) { return x == m; });
}

// The program hears of the menu bar once, before anything else about its menus.
bool beginSession(HWND16 h, bool sys) {
    g_session.last = Clock::now();
    if (g_session.active && g_session.h == h) return true;
    g_session.active = true;
    g_session.h = h;
    g_session.opened.clear();
    sendMsg(h, WM_INITMENU, sys ? wnd(h)->sysMenu : wnd(h)->menu, 0);
    return wnd(h) != nullptr;
}

// Runs on the window's task when the user is about to see a menu.
std::shared_ptr<MenuModel> openMenu(HWND16 h, HMENU16 hm, int pos, bool isBar) {
    Wnd* w = wnd(h);
    if (!w) return nullptr;
    g_session.last = Clock::now();
    if (!w->enabled()) return nullptr;
    if (hm && hm == w->sysMenu) isBar = false;               // the extra "System" menu of attachMenu
    bool sys = !isBar && belongsToSystem(w, hm);
    if (!beginSession(h, sys)) return nullptr;
    w = wnd(h);
    HMENU16 popup = hm;
    if (isBar) {
        popup = 0;
        if (pos >= 0) {
            Menu* bar = menu(w->menu);
            if (bar && size_t(pos) < bar->items.size() && (bar->items[size_t(pos)].flags & MF_POPUP)) popup = bar->items[size_t(pos)].id;
        }
    }
    if (popup && menu(popup)) {
        if (sys) updateSystemMenu(w);
        int index = indexInParent(sys ? w->sysMenu : w->menu, popup);
        if (index < 0) index = pos >= 0 ? pos : 0;
        g_session.opened.insert(popup);
        sendMsg(h, WM_INITMENUPOPUP, popup, make32(u16(index), sys));
        w = wnd(h);
        if (!w) return nullptr;
    }
    g_session.last = Clock::now();
    if (isBar) {
        if (popup) renderOwnerDraw(popup, h);               // what is about to be seen is one level below the bar
        w = wnd(h);
        return w ? buildModel(w->menu, h, Render::Level) : nullptr;
    }
    if (hm == w->sysMenu) return systemExtras(w);
    return buildModel(hm, h, Render::Level);
}

// WM_INITMENU and WM_INITMENUPOPUP for a command reached without opening its menu.
void announceCommand(HWND16 h, HMENU16 root, u16 id, bool sys) {
    if (!menu(root)) return;
    sendMsg(h, WM_INITMENU, root, 0);
    Found f = findId(menu(root), id);
    if (!f || !wnd(h)) return;
    HMENU16 popup = f.m->h;
    if (popup == root && !sys) return;
    int index = std::max(0, indexInParent(root, popup));
    sendMsg(h, WM_INITMENUPOPUP, popup, make32(u16(index), sys));
}

u16 selectFlags(HWND16 h, HMENU16 hm, u16 id, u16 hostFlags) {
    u16 flags = u16(hostFlags & ~MF_BYPOSITION);
    if (Menu* m = menu(hm)) {
        for (const Item& i : m->items) {
            if (i.id != id || isSep(i) || ((hostFlags & MF_POPUP) && !(i.flags & MF_POPUP))) continue;
            flags = u16(i.flags & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_POPUP | MF_BITMAP | MF_OWNERDRAW));
            break;
        }
        if (belongsToSystem(wnd(h), hm)) flags |= MF_SYSMENU;
    }
    return u16(flags | MF_HILITE | MF_MOUSESELECT);
}
void sendMenuSelect(HWND16 h, HMENU16 hm, u16 id, u16 hostFlags) {
    if (!wnd(h) || !beginSession(h, belongsToSystem(wnd(h), hm))) return;
    sendMsg(h, WM_MENUSELECT, id, make32(selectFlags(h, hm, id, hostFlags), hm));
    if (wnd(h)) sendMsg(h, WM_ENTERIDLE, MSGF_MENU, h);
}

// The same while a pop-up menu is open. The item that is chosen in the end was selected before, as a rule.
void popupSelect(Popup& p, HMENU16 hm, u16 id, u16 hostFlags) {
    if (p.ended || !wnd(p.h) || p.selected == std::pair(hm, id)) return;
    p.selected = {hm, id};
    p.idle = true;
    sendMsg(p.h, WM_MENUSELECT, id, make32(selectFlags(p.h, hm, id, hostFlags), hm));
}

// One round of the message loop a program is in while its pop-up menu is open. The host has the menu, with its keys and
// clicks; everything else goes on: windows are painted, timers tick.
bool servePopup(Popup& p, std::optional<Clock::time_point>& until) {
    if (p.ended) {                                           // it closes any moment; what is left is for the program's own loop
        answerSent();
        return false;
    }
    Msg m;
    if (!pollMessage(m, until)) {
        if (!p.idle || p.ended || !wnd(p.h)) return false;
        p.idle = false;
        sendMsg(p.h, WM_ENTERIDLE, MSGF_MENU, p.h);
        return true;
    }
    if (m.message == WM_QUIT) { p.quit = m.wParam; p.end(); return true; }
    const bool input = (m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST) || (m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST) ||
                       (m.message >= WM_NCMOUSEMOVE && m.message <= WM_NCMBUTTONDBLCLK);
    if (!filterMessage(m, MSGF_MENU) && !input) dispatchMsg(m);
    if (m.message != WM_PAINT && m.message != WM_TIMER && m.message != WM_SYSTIMER) p.idle = true;
    return true;
}

// ---- editing -------------------------------------------------------------------------------------
bool setContents(Item& it, u16 flags, u16 id, FarPtr content) {
    it.flags = u16(flags & kStateBits & ~MF_USECHECKBITMAPS);
    it.id = id;
    it.text.clear();
    it.data = 0;
    it.image = {};
    if (flags & MF_OWNERDRAW) it.data = content.v;
    else if (flags & MF_BITMAP) it.data = lo16(content.v);
    else if (!(flags & MF_SEPARATOR)) {
        if (content) {
            if (!mem::valid(content)) return false;
            it.text = mem::str(content, 1023);
        }
        if (it.text.empty() && !(flags & MF_POPUP)) it.flags |= MF_SEPARATOR;
    }
    if ((flags & MF_POPUP) && !menu(id)) return false;
    return true;
}

bool insertItem(HMENU16 h, u16 pos, u16 flags, u16 id, FarPtr content) {
    Menu* m = menu(h);
    if (!m) return false;
    Item it;
    if (!setContents(it, flags, id, content)) return false;
    if ((flags & MF_POPUP) && id == h) return false;
    size_t at = m->items.size();
    if (flags & MF_BYPOSITION) {
        if (pos < m->items.size()) at = pos;
    } else if (pos != 0xFFFF) {
        if (Found f = findId(m, pos)) { m = f.m; at = size_t(f.pos); }
    }
    m->items.insert(m->items.begin() + long(at), std::move(it));
    menuChanged(m->h);
    return true;
}
bool appendItem(HMENU16 h, u16 flags, u16 id, FarPtr content) {
    return insertItem(h, 0xFFFF, u16(flags | MF_BYPOSITION), id, content);
}
bool modifyItem(HMENU16 h, u16 pos, u16 flags, u16 id, FarPtr content) {
    Found f = find(h, pos, flags);
    if (!f) return false;
    Item it = f.item();
    HMENU16 oldPopup = it.flags & MF_POPUP ? it.id : 0;
    u16 keep = it.flags & MF_USECHECKBITMAPS;
    if (!setContents(it, flags, id, content)) return false;
    it.flags |= keep;
    HMENU16 changed = f.m->h;
    f.item() = std::move(it);
    if (oldPopup && !((flags & MF_POPUP) && id == oldPopup)) destroyMenu(oldPopup);
    menuChanged(changed);
    return true;
}
bool removeItem(HMENU16 h, u16 pos, u16 flags, bool destroy) {
    Found f = find(h, pos, flags);
    if (!f) return false;
    HMENU16 popup = f.item().flags & MF_POPUP ? f.item().id : 0;
    HMENU16 changed = f.m->h;
    f.m->items.erase(f.m->items.begin() + f.pos);
    if (popup && destroy) destroyMenu(popup);
    menuChanged(changed);
    return true;
}

// ---- templates -----------------------------------------------------------------------------------
struct Reader {
    const u8* p; const u8* end;
    bool ok = true;
    u8 b() { if (p >= end) { ok = false; return 0; } return *p++; }
    u16 w() { u8 lo = b(); return u16(lo | b() << 8); }
    std::string sz() { std::string s; while (u8 c = b()) s += char(c); return s; }
};
HMENU16 parseItems(Reader& r, bool old, int depth) {
    Menu* m = newMenu();
    if (!m) return 0;
    HMENU16 h = m->h;
    for (int guard = 0; guard < 4096 && depth < 12; guard++) {
        u16 fl = old ? r.b() : r.w();
        if (!r.ok) break;
        Item it;
        if (!(fl & MF_POPUP)) it.id = r.w();
        it.text = r.sz();
        if (!r.ok) break;
        it.flags = u16(fl & kStateBits & ~(MF_BITMAP | MF_OWNERDRAW | MF_USECHECKBITMAPS));
        if (fl & MF_POPUP) {
            it.id = parseItems(r, old, depth + 1);
            if (!it.id) break;
        } else if (it.text.empty()) {
            it.flags |= MF_SEPARATOR;
        }
        menu(h)->items.push_back(std::move(it));
        if (fl & MF_END) break;
    }
    return h;
}
}  // namespace

// ==== user.h ======================================================================================
HMENU16 loadMenuIndirect(const u8* tmpl, u32 size) {
    if (!tmpl || size < 4) return 0;
    Reader r{tmpl, tmpl + size};
    bool old = (tmpl[0] | tmpl[1]) != 0;       // Windows 2.x templates start with the first item
    if (!old) {
        r.w();
        u16 skip = r.w();
        if (skip > size - 4) return 0;
        r.p += skip;
    }
    return parseItems(r, old, 0);
}
HMENU16 loadMenu(HINST16 inst, const ResId& name) {
    kernel::ResView v = kernel::findResource(inst, ResId(::RT_MENU), name);
    return v ? loadMenuIndirect(v.data, v.size) : 0;
}

bool destroyMenu(HMENU16 h) {
    auto it = g_menus.find(h);
    if (it == g_menus.end()) return false;
    std::unique_ptr<Menu> m = std::move(it->second);    // unlinked first: a menu may not contain itself
    g_menus.erase(it);
    g_dirty.erase(h);
    { std::lock_guard<std::mutex> lk(g_modelMu); g_lastModel.erase(h); }
    for (const Item& i : m->items) if (i.flags & MF_POPUP) destroyMenu(i.id);
    return true;
}

std::shared_ptr<MenuModel> menuModel(HMENU16 m, HWND16 owner) { return buildModel(m, owner, Render::All); }

void menuChanged(HMENU16 m) { g_dirty.insert(m); }

void attachMenu(Wnd* w) {
    if (!w || w->isChild() || !w->host) return;
    HWND16 h = w->h;
    auto model = menu(w->menu) ? buildModel(w->menu, h, Render::Level) : nullptr;
    w = wnd(h);
    if (!w || !w->host) return;
    if (auto extra = systemExtras(w)) {
        // The copy keeps the model remembered for the menu itself free of the additional item.
        model = model ? std::make_shared<MenuModel>(*model) : std::make_shared<MenuModel>();
        MenuItemModel item;
        item.text = "System";
        item.sub = extra;
        model->items.push_back(std::move(item));
    }
    Attached& shown = g_attached[h];
    if (shown.host == w->host && sameModel(shown.model.get(), model.get())) return;
    shown = {w->host, model};
    platform().setMenu(w->host, model);
}

void flushMenus() {
    if (g_dirty.empty()) return;
    // Do not replace items under the user's hand; the open menu was refreshed when it opened.
    if (g_session.active) {
        if (Clock::now() - g_session.last < milliseconds(1500)) return;
        g_session.active = false;
    }
    std::set<HMENU16> dirty;
    dirty.swap(g_dirty);
    std::vector<HWND16> tops;
    forEachTopLevel([&](Wnd* w) {
        auto hit = [&](HMENU16 m) { return dirty.count(m) > 0; };
        if (w->host && ((w->menu && contains(w->menu, hit)) || (w->sysMenu && contains(w->sysMenu, hit)))) tops.push_back(w->h);
    });
    for (HWND16 h : tops) attachMenu(wnd(h));
}

HMENU16 systemMenu(Wnd* w) {
    if (!w || !(w->style & WS_SYSMENU)) return 0;
    if (menu(w->sysMenu)) return w->sysMenu;
    Menu* m = newMenu();
    if (!m) return 0;
    m->sysOf = w->h;
    m->owner = w->task;
    fillSystemMenu(m, w);
    w->sysMenu = m->h;
    updateSystemMenu(w);
    return m->h;
}

bool menuCommandFromAccel(Wnd* top, HMENU16 m, u16 id, bool sys) {
    if (!top) return false;
    HWND16 h = top->h;
    Wnd* t = topLevel(top);
    if (!top->enabled() || (t && !t->enabled()) || capture()) return false;
    if (Found f = findId(menu(m), id)) {
        if (!sys && (top->style & WS_MINIMIZE)) return false;
        announceCommand(h, m, id, sys);
        if (!wnd(h)) return false;
        f = findId(menu(m), id);
        if (f && isOff(f.item())) return false;
    }
    sendMsg(h, sys ? WM_SYSCOMMAND : WM_COMMAND, id, 0x00010000);
    return true;
}

static std::optional<u16> accelBelow(HMENU16 h, u8 vk, bool ctrl, bool shift, bool alt) {
    Menu* m = menu(h);
    if (!firstVisit(m)) return {};
    for (const Item& i : m->items) {
        if (i.flags & MF_POPUP) {
            if (auto r = accelBelow(i.id, vk, ctrl, shift, alt)) return r;
            continue;
        }
        size_t tab = i.text.find('\t');
        if (tab == std::string::npos) continue;
        AccelLabel a = parseAccel(std::string_view(i.text).substr(tab + 1));
        if (a.vk && a.vk == vk && a.ctrl == ctrl && a.shift == shift && a.alt == alt) return i.id;
    }
    return {};
}
std::optional<u16> menuAccelLookup(HMENU16 h, u8 vk, bool ctrl, bool shift, bool alt) { startWalk(); return accelBelow(h, vk, ctrl, shift, alt); }

u16 menuMnemonicBar(HMENU16 h, char ch) {
    Menu* m = menu(h);
    if (!m || !ch) return 0xFFFF;
    u8 want = text::upper(u8(ch));
    for (size_t i = 0; i < m->items.size(); i++) {
        char c = mnemonicOf(m->items[i].text);
        if (c && text::upper(u8(c)) == want) return u16(i);
    }
    for (size_t i = 0; i < m->items.size(); i++) {
        const std::string& s = m->items[i].text;
        if (!s.empty() && !mnemonicOf(s) && text::upper(u8(s[0])) == want) return u16(i);
    }
    return 0xFFFF;
}

void hostMenuCommand(Wnd* w, HMENU16 hm, u16 id) {
    HWND16 h = w->h;
    if (!w->enabled()) { platform().beep(0); return; }
    bool sys = belongsToSystem(w, hm);
    HMENU16 root = sys ? w->sysMenu : w->menu;
    // Chosen with a key: the program has not had the chance to update the item yet. After a menu that was open it
    // has, and another WM_INITMENUPOPUP behind the end of the menu would leave a status bar showing menu help.
    // The host reports the end of the menu before the command, so what was opened is remembered until here.
    const bool told = g_session.h == h &&
                      (g_session.active || (g_session.opened.count(hm) && Clock::now() - g_session.last < milliseconds(1500)));
    g_session.opened.clear();
    if (!told) {
        announceCommand(h, root, id, sys);
        w = wnd(h);
        if (!w) return;
    }
    Found f = findId(menu(hm), id);
    if (!f) f = findId(menu(root), id);
    if (!f) return;
    if (isOff(f.item())) { platform().beep(0); return; }
    if (sys) postMsg(h, WM_SYSCOMMAND, id, packPoint(cursorPos()));
    else postMsg(h, WM_COMMAND, id, 0);
}

void menuTaskExit(Task& t) {
    std::vector<HMENU16> mine;
    for (auto& [h, m] : g_menus) if (m->owner == &t) mine.push_back(h);
    for (HMENU16 h : mine) destroyMenu(h);
    std::erase_if(g_attached, [](const auto& x) { return !wnd(x.first); });
    if (!wnd(g_session.h)) g_session.active = false;
}

// ==== API =========================================================================================
namespace {
u16 aLoadMenu(u16 inst, FarPtr name) { return loadMenu(inst, ResId::fromGuest(name)); }
u16 aLoadMenuIndirect(FarPtr p) {
    if (!mem::valid(p, 4)) return 0;
    u32 size = mem::desc(p.sel()).limit + 1 - p.off();
    return loadMenuIndirect(mem::ptr(p, size), size);
}
u16 aCreateMenu() { Menu* m = newMenu(); return m ? m->h : 0; }
u16 aDestroyMenu(u16 h) {
    if (!menu(h)) return 0;
    forEachTopLevel([&](Wnd* w) {
        if (w->sysMenu == h) w->sysMenu = 0;
        if (w->menu == h) { w->menu = 0; attachMenu(w); }
    });
    return destroyMenu(h);
}
u16 aInsertMenu(u16 h, u16 pos, u16 flags, u16 id, FarPtr p) { return insertItem(h, pos, flags, id, p); }
u16 aAppendMenu(u16 h, u16 flags, u16 id, FarPtr p) { return appendItem(h, flags, id, p); }
u16 aModifyMenu(u16 h, u16 pos, u16 flags, u16 id, FarPtr p) { return modifyItem(h, pos, flags, id, p); }
u16 aRemoveMenu(u16 h, u16 pos, u16 flags) { return removeItem(h, pos, flags, false); }
u16 aDeleteMenu(u16 h, u16 pos, u16 flags) { return removeItem(h, pos, flags, true); }
u16 aChangeMenu(u16 h, u16 pos, FarPtr p, u16 id, u16 flags) {
    // The 2.x call behind all of the above. The operation shares its bits with MF_OWNERDRAW and friends.
    if (flags & MF_CHANGE) return modifyItem(h, pos, u16(flags & ~MF_CHANGE), id, p);
    if (flags & MF_DELETE) return removeItem(h, pos, flags, true);
    if (flags & MF_APPEND) return appendItem(h, u16(flags & ~MF_APPEND), id, p);
    if (flags & MF_REMOVE) return removeItem(h, flags & MF_BYPOSITION ? pos : id, flags, false);
    return insertItem(h, pos, flags, id, p);
}
u16 aCheckMenuItem(u16 h, u16 item, u16 flags) {
    Found f = find(h, item, flags);
    if (!f) return 0xFFFF;
    u16 old = f.item().flags & MF_CHECKED;
    if (old != (flags & MF_CHECKED)) { f.item().flags ^= MF_CHECKED; menuChanged(f.m->h); }
    return old;
}
u16 aEnableMenuItem(u16 h, u16 item, u16 flags) {
    Found f = find(h, item, flags);
    if (!f) return 0xFFFF;
    constexpr u16 bits = MF_GRAYED | MF_DISABLED;
    u16 old = f.item().flags & bits, now = flags & bits;
    if (old != now) { f.item().flags = u16((f.item().flags & ~bits) | now); menuChanged(f.m->h); }
    return old;
}
u16 aGetSystemMenu(u16 h, u16 revert) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (!revert) return systemMenu(w);
    if (Menu* m = menu(w->sysMenu)) {
        for (const Item& i : m->items) if (i.flags & MF_POPUP) destroyMenu(i.id);
        fillSystemMenu(m, w);
        updateSystemMenu(w);
        menuChanged(m->h);
    }
    return 0;
}
u16 aSetSystemMenu(u16 h, u16 hm) {
    Wnd* w = wnd(h);
    if (!w || !(w->style & WS_SYSMENU) || !menu(hm)) return 0;
    w->sysMenu = hm;
    menuChanged(hm);
    return 1;
}
u16 aGetMenu(u16 h) {
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (w->isChild()) return w->id;
    return menu(w->menu) ? w->menu : 0;
}
u16 aSetMenu(u16 h, u16 hm) {
    Wnd* w = wnd(h);
    if (!w || w->isChild() || (hm && !menu(hm))) return 0;
    w->menu = hm;
    attachMenu(w);
    return 1;
}
u16 aGetSubMenu(u16 h, s16 pos) {
    Menu* m = menu(h);
    if (!m || pos < 0 || size_t(pos) >= m->items.size()) return 0;
    const Item& i = m->items[size_t(pos)];
    return i.flags & MF_POPUP ? i.id : 0;
}
void aDrawMenuBar(u16 h) {
    Wnd* w = wnd(h);
    if (w && !w->isChild()) attachMenu(w);
}
s16 aGetMenuString(u16 h, u16 item, FarPtr buf, s16 cap, u16 flags) {
    if (cap <= 0 || !buf) return 0;
    Found f = find(h, item, flags);
    if (!f || (f.item().flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))) { mem::wr8(buf, 0); return 0; }
    return s16(mem::putStr(buf, f.item().text, size_t(cap)));
}
u16 aHiliteMenuItem(u16 h, u16 hm, u16 item, u16 flags) {     // nothing to see in a Mac menu bar, but the state can be asked for
    Found f = wnd(h) ? find(hm, item, flags) : Found{};
    if (!f) return 0;
    f.item().flags = u16((f.item().flags & ~MF_HILITE) | (flags & MF_HILITE));
    return 1;
}
u16 aGetMenuState(u16 h, u16 item, u16 flags) {
    Found f = find(h, item, flags);
    if (!f) return 0xFFFF;
    const Item& i = f.item();
    if (i.flags & MF_POPUP) {
        Menu* sub = menu(i.id);
        return u16((i.flags & 0xFF) | (sub ? std::min<size_t>(sub->items.size(), 255) << 8 : 0));
    }
    return i.flags;
}
s16 aGetMenuItemCount(u16 h) { Menu* m = menu(h); return m ? s16(m->items.size()) : -1; }
u16 aGetMenuItemID(u16 h, s16 pos) {
    Menu* m = menu(h);
    if (!m || pos < 0 || size_t(pos) >= m->items.size() || (m->items[size_t(pos)].flags & MF_POPUP)) return 0xFFFF;
    return m->items[size_t(pos)].id;
}
u16 aSetMenuItemBitmaps(u16 h, u16 item, u16 flags, u16 unchecked, u16 checked) {
    Found f = find(h, item, flags);
    if (!f) return 0;
    Item& i = f.item();
    i.bmpUnchecked = unchecked;
    i.bmpChecked = checked;
    i.flags = u16(unchecked || checked ? i.flags | MF_USECHECKBITMAPS : i.flags & ~MF_USECHECKBITMAPS);
    menuChanged(f.m->h);
    return 1;
}
u32 aGetMenuCheckMarkDimensions() { return make32(14, 14); }
u16 aIsMenu(u16 h) { return menu(h) != nullptr; }
u16 aLookupMenuHandle(u16 h, u16 id) { Found f = findId(menu(h), id); return f ? f.m->h : 0; }
void aEndMenu() {
    if (Popup* p = openPopup()) p->end();
    else if (g_session.active) platform().closeMenu(nullptr);
}

// The host cannot ask back while it tracks a popup on behalf of the blocked task, so the program gets to
// see every submenu beforehand.
void initSubmenus(HWND16 h, HMENU16 hm, int depth = 0) {
    std::vector<std::pair<u16, HMENU16>> subs;
    if (Menu* m = menu(hm))
        for (size_t i = 0; i < m->items.size(); i++)
            if ((m->items[i].flags & MF_POPUP) && !(m->items[i].flags & (MF_GRAYED | MF_DISABLED))) subs.push_back({u16(i), m->items[i].id});
    for (auto [i, sub] : subs) {
        if (!wnd(h) || depth > 6) return;
        sendMsg(h, WM_INITMENUPOPUP, sub, make32(i, 0));
        initSubmenus(h, sub, depth + 1);
    }
}

int estimatedWidth(HWND16 h, const MenuModel& m) {
    HDC16 dc = getDC(h);
    int best = 40;
    for (const MenuItemModel& i : m.items) {
        int w = 0, hgt = 0, a = 0;
        gdi::textExtent(dc, text::fromUtf8(i.text), w, hgt);
        if (!i.accel.empty()) gdi::textExtent(dc, text::fromUtf8(i.accel), a, hgt);
        best = std::max(best, std::max(w + (a ? a + 24 : 0), i.image.w));
    }
    releaseDC(h, dc);
    return best + 34;
}

u16 aTrackPopupMenu(u16 hm, u16 flags, s16 x, s16 y, s16, u16 h, FarPtr) { return trackMenu(h, hm, hm, 0, {x, y}, flags); }
u32 aMenuWindowProc(u16 h, u16 msg, u16 wp, u32 lp) { return defWindowProc(h, msg, wp, lp); }
}  // namespace

bool popupOpen() { return g_popupSerial != 0; }
HWND16 popupWindow() {
    const Popup* p = openPopup();
    return p && p->model && !p->ended ? p->h : 0;
}
void endPopup(HWND16 h) { if (h && h == popupWindow()) g_popup->end(); }

bool trackMenu(HWND16 h, HMENU16 root, HMENU16 hm, int index, Point at, u16 flags) {
    Wnd* w = wnd(h);
    if (!menu(hm) || !w || popupOpen() || (sched::cur() && sched::cur()->ending)) return false;
    if (capture()) releaseCapture();
    if (!wnd(h)) return true;
    Popup popup(h);
    const bool sys = belongsToSystem(w, hm);
    sendMsg(h, WM_INITMENU, root, 0);
    if (root != hm && wnd(h)) sendMsg(h, WM_MENUSELECT, hm, make32(MF_POPUP | MF_HILITE, root));
    if (!(w = wnd(h))) return true;
    if (sys) updateSystemMenu(w);
    sendMsg(h, WM_INITMENUPOPUP, hm, make32(u16(index), sys));
    initSubmenus(h, hm);
    auto model = menuModel(hm, h);
    w = wnd(h);
    if (!model || model->items.empty() || !w) return false;
    int px = at.x;
    if (flags & (TPM_CENTERALIGN | TPM_RIGHTALIGN)) {
        int width = estimatedWidth(h, *model);
        px -= flags & TPM_RIGHTALIGN ? width : width / 2;
    }
    flushPresents();
    HostWin host = topLevel(w)->host;
    u16 id = 0;
    if (!popup.ended) {                                      // by WM_INITMENUPOPUP, for example
        popup.model = model;
        id = platform().trackPopup(host, model, px, at.y, flags & TPM_RIGHTBUTTON,
                                   [&](std::optional<Clock::time_point>& until) { return servePopup(popup, until); });
        processInput(sched::cur());                          // the last selections
        popupEnded();
    }
    if (!wnd(h)) return true;
    if (id && !popup.ended) {
        Found f = findId(menu(hm), id);
        if (f && !isOff(f.item())) {
            popupSelect(popup, f.m->h, id, 0);
            if (wnd(h)) sendMsg(h, WM_MENUSELECT, 0, make32(0xFFFF, 0));
            if (sys) postMsg(h, WM_SYSCOMMAND, id, packPoint(at));
            else postMsg(h, WM_COMMAND, id, 0);
            return true;
        }
    }
    sendMsg(h, WM_MENUSELECT, 0, make32(0xFFFF, 0));
    return true;
}

void registerMenuApi(api::ModuleDef& m) {
    m.fn(150, "LOADMENU", &aLoadMenu);
    m.fn(151, "CREATEMENU", &aCreateMenu);
    m.fn(152, "DESTROYMENU", &aDestroyMenu);
    m.fn(153, "CHANGEMENU", &aChangeMenu);
    m.fn(154, "CHECKMENUITEM", &aCheckMenuItem);
    m.fn(155, "ENABLEMENUITEM", &aEnableMenuItem);
    m.fn(156, "GETSYSTEMMENU", &aGetSystemMenu);
    m.fn(157, "GETMENU", &aGetMenu);
    m.fn(158, "SETMENU", &aSetMenu);
    m.fn(159, "GETSUBMENU", &aGetSubMenu);
    m.fn(160, "DRAWMENUBAR", &aDrawMenuBar);
    m.fn(161, "GETMENUSTRING", &aGetMenuString);
    m.fn(162, "HILITEMENUITEM", &aHiliteMenuItem);
    m.fn(187, "ENDMENU", &aEndMenu);
    m.fn(217, "LOOKUPMENUHANDLE", &aLookupMenuHandle);
    m.fn(220, "LOADMENUINDIRECT", &aLoadMenuIndirect);
    m.fn(250, "GETMENUSTATE", &aGetMenuState);
    m.fn(263, "GETMENUITEMCOUNT", &aGetMenuItemCount);
    m.fn(264, "GETMENUITEMID", &aGetMenuItemID);
    m.fn(280, "SETSYSTEMMENU", &aSetSystemMenu);
    m.fn(306, "BEAR306", &aMenuWindowProc);
    m.fn(358, "ISMENU", &aIsMenu);
    m.fn(410, "INSERTMENU", &aInsertMenu);
    m.fn(411, "APPENDMENU", &aAppendMenu);
    m.fn(412, "REMOVEMENU", &aRemoveMenu);
    m.fn(413, "DELETEMENU", &aDeleteMenu);
    m.fn(414, "MODIFYMENU", &aModifyMenu);
    m.fn(415, "CREATEPOPUPMENU", &aCreateMenu);
    m.fn(416, "TRACKPOPUPMENU", &aTrackPopupMenu);
    m.fn(417, "GETMENUCHECKMARKDIMENSIONS", &aGetMenuCheckMarkDimensions);
    m.fn(418, "SETMENUITEMBITMAPS", &aSetMenuItemBitmaps);
}
}  // namespace user

// ==== host side (main thread) =====================================================================
namespace {
std::shared_ptr<MenuModel> lastModel(HMENU16 menu) {
    std::lock_guard<std::mutex> lk(user::g_modelMu);
    auto it = user::g_lastModel.find(menu);
    return it == user::g_lastModel.end() ? nullptr : it->second;
}
void postCall(HostWin w, std::function<void()> fn) {
    InputEvent e;
    e.type = InputEvent::Call;
    e.win = w;
    e.call = std::move(fn);
    hostevents::post(std::move(e));
}
}  // namespace

std::shared_ptr<MenuModel> hostevents::menuWillOpen(HostWin w, HMENU16 menu, int positionInBar, bool isBar) {
    if (user::g_popupSerial) return lastModel(menu);
    struct Answer {
        std::mutex mu;
        bool done = false, abandoned = false;
        std::shared_ptr<MenuModel> model;
    };
    auto a = std::make_shared<Answer>();
    postCall(w, [=] {
        { std::lock_guard<std::mutex> lk(a->mu); if (a->abandoned) return; }
        user::Wnd* x = user::wndFromHost(w);
        auto model = x ? user::openMenu(x->h, menu, positionInBar, isBar) : nullptr;
        { std::lock_guard<std::mutex> lk(a->mu); a->model = model; a->done = true; }
        mainexecWake();
    });
    bool ok = mainexecDrainUntil(std::chrono::steady_clock::now() + std::chrono::milliseconds(400),
                                 [&] { std::lock_guard<std::mutex> lk(a->mu); return a->done; });
    std::lock_guard<std::mutex> lk(a->mu);
    if (ok && a->model) return a->model;
    a->abandoned = true;
    return lastModel(menu);
}

void hostevents::menuHighlight(HostWin w, HMENU16 menu, u16 id, u16 flags) {
    if (!menu) return;                       // the menu of an edit field, which the program knows nothing about
    const u32 popup = user::g_popupSerial;
    postCall(w, [=] {
        if (popup) {
            if (user::Popup* p = user::g_popup; p && p->serial == popup) user::popupSelect(*p, menu, id, flags);
            return;
        }
        user::Wnd* x = user::wndFromHost(w);
        if (!x || !x->enabled()) return;
        user::g_session.last = std::chrono::steady_clock::now();
        user::sendMenuSelect(x->h, menu, id, flags);
    });
}

void hostevents::popupClosed() { user::g_popupSerial = 0; }
void hostevents::menuClosed(HostWin w) {
    postCall(w, [=] {
        bool was = user::g_session.active;
        user::g_session.active = false;
        user::g_session.last = std::chrono::steady_clock::now();
        user::Wnd* x = user::wndFromHost(w);
        if (was && x) user::sendMsg(x->h, win16::WM_MENUSELECT, 0, make32(0xFFFF, 0));
    });
}
