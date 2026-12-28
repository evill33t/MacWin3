// The Mac menu bar: application menu, the active guest window's menus, Window and Help; plus pop-up menus.
#include "platform/mac/mac_internal.h"

#include <algorithm>

#include "core/memory.h"

// MF_* bits of WM_MENUSELECT
static constexpr u16 kGrayed = 0x0001, kChecked = 0x0008, kPopup = 0x0010, kHilite = 0x0080, kSeparator = 0x0800, kMouseSelect = 0x8000;

@interface MWMenu : NSMenu
@property(nonatomic) HostWin win;
@property(nonatomic) HMENU16 hmenu;
@property(nonatomic) int position;      // index in the menu bar or parent menu
@property(nonatomic) BOOL inBar;        // drops down from the menu bar itself
@property(nonatomic) BOOL live;         // the guest is asked for its state before it opens
@property(nonatomic) BOOL dimmed;       // belongs to a window that waits for a dialog
@property(nonatomic) BOOL windowMenu;   // the guest's own Window menu; gets the Mac's standard items too
@end
@implementation MWMenu
@end

@interface MWMenuController : NSObject <NSMenuDelegate>
@property(nonatomic) u16 popupResult;
@property(nonatomic) BOOL inPopup;
@property(nonatomic) BOOL barOpen;
@end

namespace {

struct Shortcut { NSString* key = @""; NSEventModifierFlags mods = 0; explicit operator bool() const { return key.length > 0; } };

std::string lowered(std::string s) {
    s = utf8(ns(s).lowercaseString);
    while (!s.empty() && (s.back() == '.' || s.back() == ' ' || s.back() == '!')) s.pop_back();
    if (s.size() >= 3 && s.compare(s.size() - 3, 3, "\xE2\x80\xA6") == 0) s.resize(s.size() - 3);
    return s;
}
bool isOneOf(const std::string& s, std::initializer_list<const char*> l) {
    return std::any_of(l.begin(), l.end(), [&](const char* c) { return s == c; });
}
bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

NSString* fnKey(int n) { unichar c = unichar(NSF1FunctionKey + n - 1); return [NSString stringWithCharacters:&c length:1]; }
NSString* one(unichar c) { return [NSString stringWithCharacters:&c length:1]; }

// "Ctrl+Shift+F3", "^S", "Strg-X", "Alt+Bksp" ... Ctrl becomes Command.
Shortcut parseAccel(const std::string& label) {
    std::string s = utf8(ns(label).uppercaseString);
    Shortcut r;
    bool ctrl = false, alt = false, shift = false;
    size_t a = s.find_first_not_of(" \t(");
    if (a == std::string::npos) return r;
    s = s.substr(a);
    while (!s.empty() && (s.back() == ' ' || s.back() == ')')) s.pop_back();
    if (s.size() == 2 && s[0] == '^') { ctrl = true; s = s.substr(1); }
    for (bool more = true; more;) {
        more = false;
        struct M { const char* n; bool* f; };
        for (M m : {M{"CTRL", &ctrl}, M{"CONTROL", &ctrl}, M{"STRG", &ctrl}, M{"SHIFT", &shift}, M{"UMSCHALT", &shift}, M{"UMSCH", &shift},
                    M{"MAJ", &shift}, M{"ALT", &alt}}) {
            size_t n = strlen(m.n);
            if (s.size() > n + 1 && s.compare(0, n, m.n) == 0 && (s[n] == '+' || s[n] == '-' || s[n] == ' ')) {
                *m.f = true;
                s = s.substr(n + 1);
                while (s.size() > 1 && (s[0] == ' ' || (s[0] == '+' && s.size() > 1))) s = s.substr(1);
                more = true;
                break;
            }
        }
    }
    bool del = isOneOf(s, {"DEL", "DELETE", "ENTF", "SUPPR"}), ins = isOneOf(s, {"INS", "INSERT", "EINFG", "INSER"});
    bool back = isOneOf(s, {"BKSP", "BACKSPACE", "BACK", "BKSPC", "RÜCK", "RÜCKTASTE"});
    // The CUA clipboard keys have exactly one meaning; show what a Mac user expects.
    if (shift && del && !ctrl && !alt) return {@"x", NSEventModifierFlagCommand};
    if (ctrl && ins && !shift && !alt) return {@"c", NSEventModifierFlagCommand};
    if (shift && ins && !ctrl && !alt) return {@"v", NSEventModifierFlagCommand};
    if (alt && back && !ctrl && !shift) return {@"z", NSEventModifierFlagCommand};

    NSString* key = nil;
    if (s.size() >= 2 && s[0] == 'F' && isdigit(u8(s[1]))) {
        int n = atoi(s.c_str() + 1);
        if (n >= 1 && n <= 24) key = fnKey(n);
    } else if (del) key = one(NSDeleteFunctionKey);
    else if (ins) key = one(NSInsertFunctionKey);
    else if (back) key = one(NSBackspaceCharacter);
    else if (isOneOf(s, {"ENTER", "RETURN", "EINGABE", "ENTRÉE"})) key = @"\r";
    else if (isOneOf(s, {"ESC", "ESCAPE"})) key = @"\x1B";
    else if (isOneOf(s, {"TAB"})) key = @"\t";
    else if (isOneOf(s, {"SPACE", "LEER"})) key = @" ";
    else if (isOneOf(s, {"HOME", "POS1"})) key = one(NSHomeFunctionKey);
    else if (isOneOf(s, {"END", "ENDE"})) key = one(NSEndFunctionKey);
    else if (isOneOf(s, {"PGUP", "PAGE UP", "PAGEUP", "BILD AUF"})) key = one(NSPageUpFunctionKey);
    else if (isOneOf(s, {"PGDN", "PGDOWN", "PAGE DOWN", "PAGEDOWN", "BILD AB"})) key = one(NSPageDownFunctionKey);
    else if (isOneOf(s, {"LEFT", "LEFT ARROW"})) key = one(NSLeftArrowFunctionKey);
    else if (isOneOf(s, {"RIGHT", "RIGHT ARROW"})) key = one(NSRightArrowFunctionKey);
    else if (isOneOf(s, {"UP", "UP ARROW"})) key = one(NSUpArrowFunctionKey);
    else if (isOneOf(s, {"DOWN", "DOWN ARROW"})) key = one(NSDownArrowFunctionKey);
    else {
        NSString* u = ns(s);
        if (u.length != 1) return r;
        key = u.lowercaseString;
    }
    if (!key) return r;
    r.key = key;
    if (ctrl) r.mods |= NSEventModifierFlagCommand;
    if (alt) r.mods |= NSEventModifierFlagOption;
    if (shift) r.mods |= NSEventModifierFlagShift;
    unichar c = [key characterAtIndex:0];
    bool letter = [NSCharacterSet.letterCharacterSet characterIsMember:c];
    if (!ctrl && !alt && c < 0xF700 && c != '\r' && c != 0x1B && c != '\t' && c != NSBackspaceCharacter) {
        // A bare letter is no shortcut a menu bar could show ("Ctrl+K,B" style labels end up here too).
        return {};
    }
    if (ctrl && !alt && !shift && letter && isOneOf(utf8(key), {"q", "h", "m"})) {
        // Command-Q/H/M belong to the system: show the key the program really listens to.
        r.mods = NSEventModifierFlagControl;
    }
    return r;
}

std::string shortcutId(const Shortcut& s) { return utf8(s.key) + "/" + std::to_string(s.mods); }

// Items without an accelerator label that have a fixed place in every Mac app.
Shortcut standardShortcut(const std::string& title) {
    const NSEventModifierFlags C = NSEventModifierFlagCommand, S = NSEventModifierFlagShift;
    std::string t = lowered(title);
    if (t == "undo" || startsWith(t, "undo ") || t == "rückgängig" || startsWith(t, "rückgängig") || t == "annuler" || t == "deshacer") return {@"z", C};
    if (t == "redo" || startsWith(t, "redo ") || t == "wiederherstellen" || t == "rétablir" || t == "rehacer") return {@"z", C | S};
    if (isOneOf(t, {"cut", "ausschneiden", "couper", "cortar", "taglia"})) return {@"x", C};
    if (isOneOf(t, {"copy", "kopieren", "copier", "copiar", "copia"})) return {@"c", C};
    if (isOneOf(t, {"paste", "einfügen", "coller", "pegar", "incolla"})) return {@"v", C};
    if (isOneOf(t, {"select all", "alles markieren", "alles auswählen", "sélectionner tout", "tout sélectionner", "seleccionar todo"})) return {@"a", C};
    if (isOneOf(t, {"new", "neu", "nouveau", "nuevo", "nuovo"})) return {@"n", C};
    if (isOneOf(t, {"open", "öffnen", "ouvrir", "abrir", "apri"})) return {@"o", C};
    if (isOneOf(t, {"save", "speichern", "enregistrer", "guardar", "salva"})) return {@"s", C};
    if (isOneOf(t, {"save as", "speichern unter", "enregistrer sous", "guardar como"})) return {@"s", C | S};
    if (isOneOf(t, {"print", "drucken", "imprimer", "imprimir", "stampa"})) return {@"p", C};
    if (isOneOf(t, {"page setup", "print setup", "printer setup", "druckereinrichtung", "seite einrichten"})) return {@"p", C | S};
    if (isOneOf(t, {"find", "suchen", "rechercher", "buscar"})) return {@"f", C};
    if (isOneOf(t, {"close", "schließen", "fermer", "cerrar"})) return {@"w", C};
    return {};
}

NSString* displayTitle(const std::string& text) {
    NSString* t = ns(text);
    if ([t hasSuffix:@"..."]) t = [[t substringToIndex:t.length - 3] stringByAppendingString:@"…"];
    return [t stringByReplacingOccurrencesOfString:@"\t" withString:@"  "];
}

const MenuModel* findSub(const MenuModel* m, HMENU16 h, int depth = 0) {
    if (!m || depth > 12) return nullptr;
    if (m->hmenu == h) return m;
    for (const auto& i : m->items) if (const MenuModel* r = findSub(i.sub.get(), h, depth + 1)) return r;
    return nullptr;
}

void collectLabels(const MenuModel* m, std::set<std::string>& used, int depth = 0) {
    if (!m || depth > 12) return;
    for (const auto& i : m->items) {
        if (i.sub) collectLabels(i.sub.get(), used, depth + 1);
        else if (Shortcut s = parseAccel(i.accel)) used.insert(shortcutId(s));
    }
}
const MenuItemModel* findAbout(const MenuModel* m, HMENU16& owner, int depth = 0) {
    if (!m || depth > 3) return nullptr;
    for (auto it = m->items.rbegin(); it != m->items.rend(); ++it) {
        if (it->sub) { if (const MenuItemModel* r = findAbout(it->sub.get(), owner, depth + 1)) return r; continue; }
        std::string t = lowered(it->text);
        if (it->enabled && it->id && (startsWith(t, "about") || startsWith(t, "info über") || startsWith(t, "über ") || startsWith(t, "à propos") || startsWith(t, "acerca de"))) {
            owner = m->hmenu;
            return &*it;
        }
    }
    return nullptr;
}

bool isHelpTitle(const std::string& t) { std::string l = lowered(t); return isOneOf(l, {"help", "hilfe", "?", "aide", "ayuda", "aiuto"}); }
bool isWindowTitle(const std::string& t) { std::string l = lowered(t); return isOneOf(l, {"window", "windows", "fenster", "fenêtre", "ventana", "finestra"}); }

MWMenuController* controller() { static MWMenuController* c = [MWMenuController new]; return c; }

// The menu bar must not be rebuilt under an open menu or while the guest updates one; it catches up later.
int g_hold = 0;
bool g_tracking = false, g_rebuildLater = false;
void addWindowItems(NSMenu* m);

std::set<std::string> g_labels;      // shortcuts spelled out by the shown menu bar
std::map<std::string, u16> g_given;  // title based shortcuts already given away -> item id

void fill(MWMenu* m, const MenuModel& model);

NSMenuItem* makeItem(const MenuItemModel& i, MWMenu* parent, int index) {
    if (i.separator) return NSMenuItem.separatorItem;
    NSMenuItem* n = [[NSMenuItem alloc] initWithTitle:displayTitle(i.text) action:@selector(guestItem:) keyEquivalent:@""];
    n.target = controller();
    n.tag = i.id;
    n.enabled = i.enabled && !parent.dimmed;
    n.state = i.checked ? NSControlStateValueOn : NSControlStateValueOff;
    if (i.image) {
        n.image = imageFrom(i.image);
        if (i.text.empty() && i.image.h > 60) n.title = @"";
    }
    if (i.isDefault) n.attributedTitle = [[NSAttributedString alloc] initWithString:n.title attributes:@{NSFontAttributeName : [NSFont boldSystemFontOfSize:NSFont.systemFontSize]}];
    if (i.sub) {
        MWMenu* sub = [[MWMenu alloc] initWithTitle:n.title];
        sub.win = parent.win;
        sub.hmenu = i.sub->hmenu;
        sub.position = index;
        sub.live = parent.live;
        sub.dimmed = parent.dimmed;
        fill(sub, *i.sub);
        n.submenu = sub;
        n.action = nil;
        return n;
    }
    if (parent.live || parent.dimmed) {
        Shortcut s = parseAccel(i.accel);
        if (!(s.mods & NSEventModifierFlagCommand)) {
            // Editing commands always get their Mac keys; other well-known ones only when free.
            Shortcut std = standardShortcut(i.text);
            bool editing = std && [@"zxcva" containsString:std.key];
            if (std && (editing || i.accel.empty())) {
                std::string id = shortcutId(std);
                auto it = g_given.find(id);
                if (!g_labels.count(id) && (it == g_given.end() || it->second == i.id)) {
                    g_given[id] = i.id;
                    s = std;
                }
            }
        }
        if (s) {
            n.keyEquivalent = s.key;
            n.keyEquivalentModifierMask = s.mods;
        } else if (!i.accel.empty()) {
            // A label that is no key ("Dbl-Click"): keep it readable as part of the title.
            n.title = [NSString stringWithFormat:@"%@  (%@)", n.title, ns(i.accel)];
        }
    }
    return n;
}

void fill(MWMenu* m, const MenuModel& model) {
    m.autoenablesItems = NO;
    m.hmenu = model.hmenu;
    [m removeAllItems];
    int index = 0;
    for (const MenuItemModel& i : model.items) {
        if (i.columnBreak && index) [m addItem:NSMenuItem.separatorItem];
        [m addItem:makeItem(i, m, index)];
        ++index;
    }
    if (m.windowMenu) {
        [m addItem:NSMenuItem.separatorItem];
        addWindowItems(m);
    }
    m.delegate = controller();   // last: filling a menu must not call back
}

NSMenuItem* findShortcut(NSMenu* m, NSString* key, NSEventModifierFlags mods, int depth = 0) {
    if (depth > 12) return nil;
    for (NSMenuItem* i in m.itemArray) {
        if (i.submenu) { if (NSMenuItem* r = findShortcut(i.submenu, key, mods, depth + 1)) return r; continue; }
        if (i.keyEquivalent.length && (i.keyEquivalentModifierMask & NSEventModifierFlagCommand) && i.keyEquivalentModifierMask == mods &&
            [i.keyEquivalent isEqualToString:key]) return i;
    }
    return nil;
}

}  // namespace

@implementation MWMenuController {
    NSMenuItem* _keyItem;
    HostWin _session;          // window whose menu the guest was asked about since tracking began
}
- (void)catchUp {
    if (!g_rebuildLater || g_hold || g_tracking) return;
    g_rebuildLater = false;
    MenuBar::get().update();
}
- (void)trackingBegan:(NSNotification*)n { if (n.object == NSApp.mainMenu) g_tracking = true; }
- (void)trackingEnded:(NSNotification*)n {
    if (n.object != NSApp.mainMenu) return;
    g_tracking = false;
    [self endSession];
    mainexec::post([] { [controller() catchUp]; });   // after the chosen item's action was sent
}

// For the guest the menu loop lasts from the first opened menu to the end of tracking, not per submenu.
- (void)endSession {
    if (!_session) return;
    if (!g_tap) hostevents::menuClosed(_session);
    _session = 0;
}

// Asks the guest for the current state of a menu (WM_INITMENU, WM_INITMENUPOPUP) and shows the answer.
- (void)refresh:(MWMenu*)m {
    if (!m.live) return;
    if (m.inBar) _session = m.win;
    ++g_hold;
    std::shared_ptr<MenuModel> fresh = askMenu(m.win, m.hmenu, m.position, m.inBar);
    --g_hold;
    if (g_rebuildLater && !g_tracking) mainexec::post([] { [controller() catchUp]; });
    if (!fresh) return;
    const MenuModel* sub = findSub(fresh.get(), m.hmenu);
    if (!sub && m.inBar && m.position >= 0 && size_t(m.position) < fresh->items.size()) sub = fresh->items[size_t(m.position)].sub.get();
    if (sub) fill(m, *sub);
}
- (void)menuNeedsUpdate:(NSMenu*)menu { if ([menu isKindOfClass:MWMenu.class]) [self refresh:(MWMenu*)menu]; }

// Finds Cmd shortcuts without asking the guest about every single menu, then refreshes only the one that matters.
- (BOOL)menuHasKeyEquivalent:(NSMenu*)menu forEvent:(NSEvent*)e target:(id*)target action:(SEL*)action {
    MWMenu* m = (MWMenu*)menu;
    if (![m isKindOfClass:MWMenu.class] || !m.inBar || m.dimmed || NSApp.modalWindow || !g_mac->mKeyWin()) return NO;
    NSEventModifierFlags mods = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption | NSEventModifierFlagShift | NSEventModifierFlagControl);
    NSString* key = [e charactersByApplyingModifiers:0].lowercaseString;
    NSMenuItem* i = findShortcut(m, key, mods);
    if (!i) return NO;
    NSInteger ident = i.tag;
    MWMenu* holder = (MWMenu*)i.menu;
    [self refresh:holder];
    i = [holder itemWithTag:ident];
    if (!g_tracking) [self endSession];
    _keyItem = i;
    *target = self;
    *action = i && i.enabled ? @selector(guestKeyItem:) : @selector(ignoreKey:);
    return YES;
}
- (void)ignoreKey:(id)s { NSBeep(); }
- (void)guestKeyItem:(id)s { if (NSMenuItem* i = _keyItem) [self guestItem:i]; }

- (void)guestItem:(NSMenuItem*)i {
    MWMenu* m = (MWMenu*)i.menu;
    if (self.inPopup) { self.popupResult = u16(i.tag); return; }
    if (![m isKindOfClass:MWMenu.class]) return;
    InputEvent e{};
    e.type = InputEvent::MenuCommand;
    e.win = m.win;
    e.id = u16(i.tag);
    e.hmenu = m.hmenu;
    postEvent(std::move(e));
}

- (void)menu:(NSMenu*)menu willHighlightItem:(NSMenuItem*)i {
    MWMenu* m = (MWMenu*)menu;
    if (![m isKindOfClass:MWMenu.class] || !i) return;
    u16 flags = kHilite | kMouseSelect;
    if (i.separatorItem) flags |= kSeparator;
    if (!i.enabled) flags |= kGrayed;
    if (i.state == NSControlStateValueOn) flags |= kChecked;
    u16 ident = u16(i.tag);
    if ([i.submenu isKindOfClass:MWMenu.class]) { flags |= kPopup; ident = ((MWMenu*)i.submenu).hmenu; }
    if (!g_tap) hostevents::menuHighlight(m.win, m.hmenu, ident, flags);
}

- (void)about:(id)s {
    MacWin* w = g_mac->mMainWin();
    HMENU16 owner = 0;
    if (w && w->enabled && w->menu) {
        if (const MenuItemModel* a = findAbout(w->menu.get(), owner)) {
            InputEvent e{};
            e.type = InputEvent::MenuCommand;
            e.win = w->id;
            e.id = a->id;
            e.hmenu = owner;
            postEvent(std::move(e));
            return;
        }
    }
    showAboutPanel();
}
- (void)settings:(id)s { showSettingsWindow(); }
- (void)quit:(id)s { g_mac->mQuitRequested(); }
- (void)closeWindow:(id)s {
    NSWindow* w = NSApp.keyWindow;
    if (w.styleMask & NSWindowStyleMaskClosable) [w performClose:nil];
}
- (BOOL)validateMenuItem:(NSMenuItem*)i {
    if (i.action == @selector(closeWindow:)) return (NSApp.keyWindow.styleMask & NSWindowStyleMaskClosable) != 0;
    return YES;
}
@end

// ---- menu bar ------------------------------------------------------------------------------------
MenuBar& MenuBar::get() { static MenuBar m; return m; }

static NSMenuItem* native(NSString* title, SEL action, NSString* key, id target = nil, NSEventModifierFlags mods = NSEventModifierFlagCommand) {
    NSMenuItem* i = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    i.target = target;
    i.keyEquivalentModifierMask = mods;
    return i;
}

static NSMenu* g_appMenu;
static NSMenu* g_windowMenu;

static void buildAppMenu() {
    NSString* app = ns(g_mac->appName());
    [g_appMenu removeAllItems];
    [g_appMenu addItem:native([@"About " stringByAppendingString:app], @selector(about:), @"", controller())];
    [g_appMenu addItem:NSMenuItem.separatorItem];
    [g_appMenu addItem:native(@"Settings…", @selector(settings:), @",", controller())];
    [g_appMenu addItem:NSMenuItem.separatorItem];
    NSMenuItem* services = native(@"Services", nil, @"");
    services.submenu = [NSMenu new];
    NSApp.servicesMenu = services.submenu;
    [g_appMenu addItem:services];
    [g_appMenu addItem:NSMenuItem.separatorItem];
    [g_appMenu addItem:native([@"Hide " stringByAppendingString:app], @selector(hide:), @"h")];
    [g_appMenu addItem:native(@"Hide Others", @selector(hideOtherApplications:), @"h", nil, NSEventModifierFlagCommand | NSEventModifierFlagOption)];
    [g_appMenu addItem:native(@"Show All", @selector(unhideAllApplications:), @"")];
    [g_appMenu addItem:NSMenuItem.separatorItem];
    [g_appMenu addItem:native([@"Quit " stringByAppendingString:app], @selector(quit:), @"q", controller())];
}

namespace {
void addWindowItems(NSMenu* m) {
    [m addItem:native(@"Minimize", @selector(performMiniaturize:), @"m")];
    [m addItem:native(@"Zoom", @selector(performZoom:), @"")];
    [m addItem:NSMenuItem.separatorItem];
    [m addItem:native(@"Bring All to Front", @selector(arrangeInFront:), @"")];
}
}

void MenuBar::install() {
    NSMenu* main = [NSMenu new];
    main.autoenablesItems = NO;
    g_appMenu = [NSMenu new];
    buildAppMenu();
    g_windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
    addWindowItems(g_windowMenu);
    NSMenuItem* closeItem = native(@"Close Window", @selector(closeWindow:), @"w", controller());
    [g_windowMenu insertItem:closeItem atIndex:0];
    NSApp.mainMenu = main;
    NSApp.windowsMenu = g_windowMenu;
    NSNotificationCenter* nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:controller() selector:@selector(trackingBegan:) name:NSMenuDidBeginTrackingNotification object:nil];
    [nc addObserver:controller() selector:@selector(trackingEnded:) name:NSMenuDidEndTrackingNotification object:nil];
    rebuild();
}

void MenuBar::appNameChanged() { if (g_appMenu) { buildAppMenu(); rebuild(); } }

void MenuBar::modelChanged(HostWin w) {
    if (w == shown_) shown_ = 0;
    update();
}
void MenuBar::windowGone(HostWin w) {
    if (w != shown_) return;
    shown_ = 0;
    update();
}

// Chooses whose menu to show: the focused window's own, or its owner's greyed out while a dialog is up.
void MenuBar::update() {
    if (!NSApp.mainMenu) return;
    MacWin* w = g_mac->mMainWin();
    MacWinRef from;
    bool enabled = true;
    if (w) {
        from = g_mac->find(w->id);
        for (int hop = 0; from && !from->menu && hop < 16; ++hop) {
            from = g_mac->find(from->desc.owner);
            enabled = from && from->enabled;
        }
        if (from && !from->enabled) enabled = false;
        if (!from) {
            // A window on its own without a menu, e.g. a tool palette: keep the main window's menu at hand.
            for (NSWindow* n in windowsInFront()) {
                if (![n conformsToProtocol:@protocol(MWHostWindow)]) continue;
                MacWin* o = ((NSWindow<MWHostWindow>*)n).mw;
                if (!o || !o->menu) continue;
                from = g_mac->find(o->id);
                enabled = o->enabled;
                break;
            }
        }
    }
    HostWin id = from ? from->id : 0;
    std::shared_ptr<MenuModel> model = from ? from->menu : nullptr;
    if (id == shown_ && enabled == shownEnabled_ && model == shownModel_ && NSApp.mainMenu.numberOfItems) return;
    if (g_hold || g_tracking) { g_rebuildLater = true; return; }
    shown_ = id;
    shownEnabled_ = enabled;
    shownModel_ = model;
    rebuild();
}

static NSMenuItem* barItem(NSString* title, NSMenu* sub) {
    NSMenuItem* i = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    i.submenu = sub;
    return i;
}

void MenuBar::rebuild() {
    NSMenu* main = NSApp.mainMenu;
    if (!main) return;
    [main removeAllItems];   // submenus belong to one parent at a time
    [main addItem:barItem(@"", g_appMenu)];
    g_labels.clear();
    g_given.clear();
    NSMenuItem *help = nil, *window = nil;
    if (shownModel_) {
        collectLabels(shownModel_.get(), g_labels);
        // The system's own shortcuts are taken.
        for (const char* k : {"q", "h", "m", ","}) g_given[shortcutId({ns(k), NSEventModifierFlagCommand})] = 0;
        int pos = 0;
        for (const MenuItemModel& i : shownModel_->items) {
            int index = pos++;
            if (i.separator || (i.text.empty() && !i.sub)) continue;   // MDI restore bitmap and the like
            MWMenu* m = [[MWMenu alloc] initWithTitle:displayTitle(i.text)];
            m.win = shown_;
            m.position = index;
            m.inBar = YES;
            m.live = shownEnabled_;
            m.dimmed = !shownEnabled_ || !i.enabled;
            m.windowMenu = isWindowTitle(i.text) && i.sub && !window;
            if (i.sub) {
                fill(m, *i.sub);
            } else {
                // A command sitting directly in the bar: the Mac bar only has menus, so it gets one with itself inside.
                MenuModel solo;
                solo.items.push_back(i);
                m.live = NO;
                fill(m, solo);
                m.hmenu = shownModel_->hmenu;
            }
            NSMenuItem* n = barItem(m.title, m);
            n.enabled = i.enabled;
            if (i.text.empty()) {
                n.title = @"▤";
                m.title = n.title;
            }
            if (isHelpTitle(i.text) && !help) { help = n; continue; }
            if (m.windowMenu) window = n;
            [main addItem:n];
        }
    }
    if (!window) {
        [main addItem:barItem(@"Window", g_windowMenu)];
    }
    if (help) {
        // "?" is how early Windows programs spelled it; the Mac adds its search field to this menu.
        if (utf8(help.title) == "?") { help.title = @"Help"; help.submenu.title = @"Help"; }
        [main addItem:help];
        NSApp.helpMenu = help.submenu;
    } else {
        NSApp.helpMenu = nil;
    }
}

u16 MenuBar::trackPopup(HostWin owner, const std::shared_ptr<MenuModel>& model, NSPoint at) {
    MWMenuController* c = controller();
    MWMenu* m = [[MWMenu alloc] initWithTitle:@""];
    m.win = owner;
    fill(m, *model);
    c.popupResult = 0;
    BOOL before = c.inPopup;
    c.inPopup = YES;
    popups_.push_back({model, m});
    g_desk.popupClosed = false;
    if (g_unseen) c.popupResult = g_desk.popup ? g_desk.popup(m) : 0;
    else [m popUpMenuPositioningItem:nil atLocation:at inView:nil];
    popups_.pop_back();
    c.inPopup = before;
    u16 id = c.popupResult;
    if (model->hmenu) hostevents::popupClosed();
    if (popups_.empty()) for (auto& panel : std::exchange(waiting_, {})) mainexec::post([this, panel] { withoutPopup(panel); });
    return id;
}

void MenuBar::withoutPopup(const std::function<void()>& panel) {
    if (popups_.empty()) { panel(); return; }
    waiting_.push_back(panel);
    for (auto& p : popups_) cancel(p.second);
}
void MenuBar::cancel(NSMenu* popup) {
    [popup cancelTracking];
    g_desk.popupClosed = true;
    // AppKit may not have begun to track the menu yet; then nothing has heard the call.
    NSTimer* again = [NSTimer timerWithTimeInterval:0.1 repeats:YES block:^(NSTimer* t) {
        const auto& open = MenuBar::get().popups_;
        if (std::none_of(open.begin(), open.end(), [&](const auto& p) { return p.second == popup; })) [t invalidate];
        else [popup cancelTracking];
    }];
    [NSRunLoop.mainRunLoop addTimer:again forMode:NSRunLoopCommonModes];
    [NSRunLoop.mainRunLoop addTimer:again forMode:NSEventTrackingRunLoopMode];
}

void MenuBar::close(const std::shared_ptr<MenuModel>& m) {
    if (!m && g_tracking) [NSApp.mainMenu cancelTracking];
    for (auto& [model, menu] : popups_) if (m && model == m) cancel(menu);
}

static void dump(NSMenu* m, int depth, std::string& out) {
    for (NSMenuItem* i in m.itemArray) {
        out.append(size_t(depth) * 2, ' ');
        if (i.separatorItem) { out += "---\n"; continue; }
        out += utf8(i.title.length ? i.title : i.submenu.title);
        if (i.keyEquivalent.length) {
            out += "  [";
            NSEventModifierFlags f = i.keyEquivalentModifierMask;
            if (f & NSEventModifierFlagControl) out += "ctrl-";
            if (f & NSEventModifierFlagOption) out += "opt-";
            if (f & NSEventModifierFlagShift) out += "shift-";
            if (f & NSEventModifierFlagCommand) out += "cmd-";
            unichar k = [i.keyEquivalent characterAtIndex:0];
            if (k >= NSF1FunctionKey && k <= NSF24FunctionKey) out += "F" + std::to_string(k - NSF1FunctionKey + 1);
            else if (k == NSDeleteFunctionKey) out += "del";
            else if (k == NSBackspaceCharacter) out += "bksp";
            else out += utf8(i.keyEquivalent.uppercaseString);
            out += "]";
        }
        if (i.state == NSControlStateValueOn) out += " *";
        if (!i.enabled) out += " (disabled)";
        out += "\n";
        if (i.submenu) dump(i.submenu, depth + 1, out);
    }
}
std::string MenuBar::describe() {
    std::string s;
    dump(NSApp.mainMenu, 0, s);
    return s;
}
