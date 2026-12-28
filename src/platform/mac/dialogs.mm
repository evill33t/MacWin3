// Native message boxes, common dialogs, printing, clipboard, sounds and the crash panel.
#include "platform/mac/mac_internal.h"
#include "platform/mac/theme.h"

#include <fnmatch.h>

#include <algorithm>
#include <cmath>

#include "core/memory.h"
#include "platform/mac/imaging.h"
#include "platform/mac/mac_app.h"

// ---- shared helpers ------------------------------------------------------------------------------
// Target object whose block runs for control actions.
@interface MWAction : NSObject
@property(nonatomic, copy) void (^block)(id sender);
+ (instancetype)on:(NSControl*)c block:(void (^)(id))b;
- (void)fire:(id)sender;
@end
@implementation MWAction
+ (instancetype)on:(NSControl*)c block:(void (^)(id))b {
    MWAction* a = [MWAction new];
    a.block = b;
    c.target = a;
    c.action = @selector(fire:);
    return a;
}
- (void)fire:(id)sender { self.block(sender); }
@end

// Shows a panel as a sheet when the owner can take one, else as a modal window; returns its code.
static NSModalResponse runAlert(NSAlert* a, NSWindow* parent) {
    if (g_unseen) return g_desk.alert ? g_desk.alert(a) : NSAlertFirstButtonReturn;
    if (!parent) {
        [NSApp activateIgnoringOtherApps:YES];
        return [a runModal];
    }
    __block NSModalResponse r = NSModalResponseAbort;
    [a beginSheetModalForWindow:parent completionHandler:^(NSModalResponse code) {
        r = code;
        [NSApp stopModalWithCode:code];
    }];
    // The guest task waits, so nested modality is what the program expects.
    [NSApp runModalForWindow:a.window];
    return r;
}

static NSModalResponse runSavePanel(NSSavePanel* p, NSWindow* parent) {
    if (g_unseen) return g_desk.filePanel ? g_desk.filePanel(p) : NSModalResponseCancel;
    if (!parent) {
        [NSApp activateIgnoringOtherApps:YES];
        return [p runModal];
    }
    __block NSModalResponse r = NSModalResponseCancel;
    [p beginSheetModalForWindow:parent completionHandler:^(NSModalResponse code) {
        r = code;
        [NSApp stopModalWithCode:code];
    }];
    [NSApp runModalForWindow:p];
    return r;
}

// ---- message box ---------------------------------------------------------------------------------
namespace {
constexpr int kIdOk = 1, kIdCancel = 2, kIdAbort = 3, kIdRetry = 4, kIdIgnore = 5, kIdYes = 6, kIdNo = 7;
struct Btn { int id; NSString* title; NSString* letter; };

std::vector<Btn> buttonsFor(u16 type) {
    const Btn ok{kIdOk, @"OK", nil}, cancel{kIdCancel, @"Cancel", nil}, abort{kIdAbort, @"Abort", @"a"}, retry{kIdRetry, @"Retry", @"r"},
        ignore{kIdIgnore, @"Ignore", @"i"}, yes{kIdYes, @"Yes", @"y"}, no{kIdNo, @"No", @"n"};
    switch (type & 0xF) {
    case 1: return {ok, cancel};
    case 2: return {abort, retry, ignore};
    case 3: return {yes, no, cancel};
    case 4: return {yes, no};
    case 5: return {retry, cancel};
    default: return {ok};
    }
}

NSImage* alertIcon(u16 type) {
    NSString* symbol = nil;
    NSColor* color = nil;
    switch (type & 0xF0) {
    case 0x10: symbol = @"xmark.octagon.fill"; color = NSColor.systemRedColor; break;
    case 0x20: symbol = @"questionmark.circle.fill"; color = NSColor.systemBlueColor; break;
    case 0x30: symbol = @"exclamationmark.triangle.fill"; color = NSColor.systemYellowColor; break;
    case 0x40: symbol = @"info.circle.fill"; color = NSColor.systemBlueColor; break;
    default: return nil;   // the app's own icon
    }
    NSImage* app = NSApp.applicationIconImage;
    NSImageSymbolConfiguration* cfg = [[NSImageSymbolConfiguration configurationWithPointSize:26 weight:NSFontWeightBold]
        configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:
            (type & 0xF0) == 0x30 ? @[ NSColor.blackColor, color ] : @[ NSColor.whiteColor, color ]]];
    NSImage* badge = [[NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil] imageWithSymbolConfiguration:cfg];
    return [NSImage imageWithSize:NSMakeSize(64, 64) flipped:NO drawingHandler:^BOOL(NSRect r) {
        [app drawInRect:r];
        NSSize s = badge.size;
        [badge drawInRect:NSMakeRect(64 - s.width, 0, s.width, s.height)];
        return YES;
    }];
}

NSString* trimmed(NSString* s) { return [s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]; }

// "The text in the file has changed.\n\nSave?" -> headline + details. The Windows caption is usually
// the program name, which a Mac alert shows through its icon; any other caption becomes the headline.
void setAlertText(NSAlert* a, const std::string& title, const std::string& text, const std::string& app, const std::string& ownerTitle) {
    NSString* t = trimmed(ns(title));
    NSString* body = trimmed([ns(text) stringByReplacingOccurrencesOfString:@"\r" withString:@""]);
    auto contains = [](NSString* x, NSString* y) { return x.length && y.length && [x rangeOfString:y options:NSCaseInsensitiveSearch].location != NSNotFound; };
    bool obvious = !t.length || contains(ns(app), t) || contains(t, ns(app)) || contains(ns(ownerTitle), t);
    if (!obvious) {
        a.messageText = t;
        a.informativeText = body;
        return;
    }
    NSRange cut = [body rangeOfString:@"\n"];
    if (cut.location == NSNotFound && body.length > 120) cut = [body rangeOfString:@". " options:0 range:NSMakeRange(0, body.length)];
    if (cut.location == NSNotFound || cut.location > 200) { a.messageText = body; return; }
    NSString* head = [body substringToIndex:cut.location];
    if ([[body substringWithRange:cut] hasPrefix:@"."]) head = [head stringByAppendingString:@"."];
    a.messageText = trimmed(head);
    a.informativeText = trimmed([body substringFromIndex:NSMaxRange(cut)]);
}
}  // namespace

// Exposed to the self test.
NSAlert* makeMessageAlert(const MessageBoxReq& r, const std::string& ownerTitle, std::vector<int>& ids) {
    NSAlert* a = [NSAlert new];
    setAlertText(a, r.title, r.text, g_mac->appName(), ownerTitle);
    if (NSImage* icon = alertIcon(r.type)) a.icon = icon;
    // The icon set above already carries the severity; the critical style would put a second sign on it.
    a.alertStyle = (r.type & 0xF0) == 0x10 || (r.type & 0xF0) == 0x30 ? NSAlertStyleWarning : NSAlertStyleInformational;
    std::vector<Btn> b = buttonsFor(r.type);
    size_t def = std::min<size_t>((r.type >> 8) & 3, b.size() - 1);
    // Mac order: the default action first, Cancel last.
    std::rotate(b.begin(), b.begin() + long(def), b.begin() + long(def) + 1);
    auto c = std::find_if(b.begin() + 1, b.end(), [](const Btn& x) { return x.id == kIdCancel; });
    if (c != b.end()) std::rotate(c, c + 1, b.end());
    for (size_t i = 0; i < b.size(); ++i) {
        NSButton* nb = [a addButtonWithTitle:b[i].title];
        nb.keyEquivalent = i == 0 ? @"\r" : b[i].id == kIdCancel ? @"\x1B" : b[i].letter ? b[i].letter : @"";
        nb.keyEquivalentModifierMask = 0;
        ids.push_back(b[i].id);
    }
    return a;
}

bool MacPlatform::messageBox(MessageBoxReq& r) {
    runModalService([&] {
        MacWinRef o = find(r.owner);
        std::vector<int> ids;
        // Dialogs talk about the document of the window they belong to.
        MacWinRef doc = o;
        for (int i = 0; i < 16 && doc && !doc->docDos && doc->desc.owner; ++i) doc = find(doc->desc.owner);
        MessageBoxReq shown = r;
        NSString* text = doc ? withFileName(*doc, ns(r.text)) : ns(r.text);
        shown.text = utf8(withRecentNames(text));
        NSAlert* a = makeMessageAlert(shown, o ? o->desc.title : "", ids);
        // Windows accepts the first letter of a button and, with a lone OK button, Esc as well.
        bool hasCancel = std::count(ids.begin(), ids.end(), kIdCancel) > 0, onlyOk = ids.size() == 1;
        id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent*(NSEvent* e) {
            if (e.window != a.window || (e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl))) return e;
            NSString* k = e.charactersIgnoringModifiers.lowercaseString;
            if ([k isEqualToString:@"\x1B"]) {
                if (onlyOk) [a.buttons[0] performClick:nil];
                return onlyOk || !hasCancel ? nil : e;
            }
            for (NSButton* b in a.buttons)
                if (k.length && [b.title.lowercaseString hasPrefix:k] && ![b.title isEqualToString:@"OK"]) { [b performClick:nil]; return nil; }
            return e;
        }];
        if ((r.type & 0xF0) && !g_unseen) beep(r.type & 0xF0);
        NSModalResponse code = runAlert(a, mSheetParent(r.owner));
        [NSEvent removeMonitor:monitor];
        size_t i = size_t(code - NSAlertFirstButtonReturn);
        r.result = code >= NSAlertFirstButtonReturn && i < ids.size() ? ids[i] : (hasCancel ? kIdCancel : ids.back());
    });
    return true;
}

// ---- file dialog ---------------------------------------------------------------------------------
@interface MWFilePanelHelper : NSObject <NSOpenSavePanelDelegate>
@property(nonatomic, weak) NSSavePanel* panel;
@property(nonatomic) BOOL save;
- (instancetype)initWithRequest:(const FileDialogReq*)r;
- (void)choose:(int)index;
@property(nonatomic, readonly) int index;
@end
@implementation MWFilePanelHelper {
    std::vector<FileDialogReq::Filter> _filters;
    std::string _defExt;
}
- (instancetype)initWithRequest:(const FileDialogReq*)r {
    if (!(self = [super init])) return nil;
    _filters = r->filters;
    _defExt = r->defaultExt;
    _index = std::clamp(r->filterIndex, 0, std::max(0, int(_filters.size()) - 1));
    return self;
}
- (BOOL)matches:(NSString*)name {
    if (_filters.empty()) return YES;
    std::string n = utf8(name.lowercaseString);
    for (const std::string& p : _filters[size_t(_index)].patterns) {
        std::string q = utf8(ns(p).lowercaseString);
        if (q == "*.*" || q == "*" || q.empty()) return YES;
        if (fnmatch(q.c_str(), n.c_str(), 0) == 0) return YES;
        // "name." and "*." stand for files without an extension.
        if (q.size() > 1 && q.back() == '.' && n.find('.') == std::string::npos && fnmatch(q.substr(0, q.size() - 1).c_str(), n.c_str(), 0) == 0) return YES;
    }
    return NO;
}
- (NSString*)extension {
    if (_index < int(_filters.size()))
        for (const std::string& p : _filters[size_t(_index)].patterns)
            if (p.size() > 2 && p.compare(0, 2, "*.") == 0 && p.find_first_of("*?", 2) == std::string::npos) return ns(p.substr(2)).lowercaseString;
    return nil;
}
- (BOOL)panel:(id)sender shouldEnableURL:(NSURL*)url {
    if (self.save) return YES;
    NSNumber* dir = nil;
    [url getResourceValue:&dir forKey:NSURLIsDirectoryKey error:nil];
    return dir.boolValue || [self matches:url.lastPathComponent];
}
- (void)choose:(int)index {
    _index = index;
    NSSavePanel* p = self.panel;
    if (!self.save) { [p validateVisibleColumns]; return; }
    NSString* ext = [self extension];
    // With a single content type the panel appends the extension itself and asks before replacing the
    // final name; "All files" leaves the name alone.
    UTType* t = ext ? [UTType typeWithFilenameExtension:ext] : nil;
    p.allowsOtherFileTypes = YES;
    p.allowedContentTypes = t ? @[ t ] : @[];
    if (ext) {
        NSString* name = p.nameFieldStringValue;
        if (name.length && ![name.pathExtension.lowercaseString isEqualToString:ext])
            p.nameFieldStringValue = [name.stringByDeletingPathExtension stringByAppendingPathExtension:ext];
    }
}
- (void)filterChanged:(NSPopUpButton*)b { [self choose:int(b.indexOfSelectedItem)]; }
@end

static NSView* filterAccessory(const FileDialogReq& r, MWFilePanelHelper* h) {
    NSTextField* label = [NSTextField labelWithString:r.save ? @"File Format:" : @"Show:"];
    NSPopUpButton* pop = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    pop.target = h;
    pop.action = @selector(filterChanged:);
    for (const auto& f : r.filters) {
        // addItemWithTitle: would merge equal titles
        [pop.menu addItem:[[NSMenuItem alloc] initWithTitle:ns(f.label) action:nil keyEquivalent:@""]];
    }
    [pop selectItemAtIndex:h.index];
    NSStackView* st = [NSStackView stackViewWithViews:@[ label, pop ]];
    st.edgeInsets = NSEdgeInsetsMake(10, 20, 10, 20);
    st.frame = NSMakeRect(0, 0, std::max(300.0, st.fittingSize.width), st.fittingSize.height);
    return st;
}

bool MacPlatform::fileDialog(FileDialogReq& r) {
    runModalService([&] {
        r.results.clear();
        MWFilePanelHelper* h = [[MWFilePanelHelper alloc] initWithRequest:&r];
        h.save = r.save;
        NSSavePanel* p = r.save ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
        h.panel = p;
        p.delegate = h;
        if (!r.title.empty()) { p.message = ns(r.title); p.title = ns(r.title); }
        if (!r.initialHostDir.empty()) p.directoryURL = [NSURL fileURLWithPath:ns(r.initialHostDir) isDirectory:YES];
        p.canCreateDirectories = YES;
        p.treatsFilePackagesAsDirectories = NO;
        if (r.save) {
            p.extensionHidden = NO;
            p.canSelectHiddenExtension = NO;
            NSString* name = ns(r.initialName);
            if ([name rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"*?"]].location != NSNotFound) name = @"";
            p.nameFieldStringValue = name.length ? name : @"Untitled";
        } else {
            NSOpenPanel* op = (NSOpenPanel*)p;
            op.allowsMultipleSelection = r.multi;
            op.canChooseDirectories = NO;
            op.canChooseFiles = YES;
        }
        if (r.filters.size() > 1 || (r.save && !r.filters.empty())) {
            p.accessoryView = filterAccessory(r, h);
            if (!r.save) ((NSOpenPanel*)p).accessoryViewDisclosed = YES;
        }
        [h choose:h.index];
        if (runSavePanel(p, mSheetParent(r.owner)) == NSModalResponseOK) {
            if (g_unseen) {
                r.results = std::move(g_desk.testFiles);
                g_desk.testFiles.clear();
            } else if (r.save) {
                if (p.URL.path) r.results.push_back(utf8(p.URL.path));
            } else {
                for (NSURL* u in ((NSOpenPanel*)p).URLs) if (u.path) r.results.push_back(utf8(u.path));
            }
        }
        r.filterIndex = h.index;
        p.delegate = nil;
    });
    for (const std::string& f : r.results) macapp::noteDocument(f);
    return true;
}

// ---- colour --------------------------------------------------------------------------------------
bool MacPlatform::colorDialog(ColorDialogReq& r) {
    if (g_unseen) { r.ok = false; return true; }
    runModalService([&] {
        NSColorPanel* p = NSColorPanel.sharedColorPanel;
        p.showsAlpha = NO;
        p.continuous = YES;
        p.color = [NSColor colorWithSRGBRed:(r.rgb >> 16 & 255) / 255.0 green:(r.rgb >> 8 & 255) / 255.0 blue:(r.rgb & 255) / 255.0 alpha:1];
        NSButton* ok = [NSButton buttonWithTitle:@"OK" target:nil action:nil];
        NSButton* cancel = [NSButton buttonWithTitle:@"Cancel" target:nil action:nil];
        ok.keyEquivalent = @"\r";
        cancel.keyEquivalent = @"\x1B";
        MWAction* a1 = [MWAction on:ok block:^(id) { [NSApp stopModalWithCode:NSModalResponseOK]; }];
        MWAction* a2 = [MWAction on:cancel block:^(id) { [NSApp stopModalWithCode:NSModalResponseCancel]; }];
        NSStackView* st = [NSStackView stackViewWithViews:@[ cancel, ok ]];
        st.distribution = NSStackViewDistributionFillEqually;
        st.edgeInsets = NSEdgeInsetsMake(8, 12, 8, 12);
        st.frame = NSMakeRect(0, 0, 220, 44);
        p.accessoryView = st;
        id obs = [NSNotificationCenter.defaultCenter addObserverForName:NSWindowWillCloseNotification object:p queue:nil
                                                             usingBlock:^(NSNotification*) { if (NSApp.modalWindow == p) [NSApp stopModalWithCode:NSModalResponseCancel]; }];
        if (MacWinRef o = find(r.owner); o && o->win) {
            NSRect f = o->win.frame;
            [p setFrameOrigin:NSMakePoint(std::round(NSMidX(f) - p.frame.size.width / 2), std::round(NSMidY(f) - p.frame.size.height / 2))];
        } else {
            [p center];
        }
        NSModalResponse code = [NSApp runModalForWindow:p];
        [NSNotificationCenter.defaultCenter removeObserver:obs];
        NSColor* c = [p.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        [p orderOut:nil];
        p.accessoryView = nil;
        a1.block = nil;
        a2.block = nil;
        r.ok = code == NSModalResponseOK && c;
        if (r.ok) {
            auto b = [](CGFloat v) { return u32(std::lround(std::clamp(v, 0.0, 1.0) * 255)); };
            r.rgb = b(c.redComponent) << 16 | b(c.greenComponent) << 8 | b(c.blueComponent);
        }
    });
    return true;
}

// ---- font ----------------------------------------------------------------------------------------
@interface MWFontSheet : NSObject <NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate>
- (instancetype)initWithRequest:(FontDialogReq*)r;
- (void)store:(FontDialogReq*)r;
@property(nonatomic, readonly) NSWindow* window;
@end
@implementation MWFontSheet {
    NSArray<NSString*>* _families;
    NSTableView* _table;
    NSButton *_bold, *_italic, *_under, *_strike;
    NSComboBox* _size;
    NSColorWell* _color;
    NSTextField* _preview;
    NSMutableArray* _actions;
}
- (instancetype)initWithRequest:(FontDialogReq*)r {
    if (!(self = [super init])) return nil;
    _actions = [NSMutableArray array];
    NSFontManager* fm = NSFontManager.sharedFontManager;
    NSMutableArray* names = [NSMutableArray array];
    for (NSString* f in [fm.availableFontFamilies sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)]) {
        if ([f hasPrefix:@"."]) continue;
        // LOGFONT names hold 31 characters.
        if (text::fromUtf8(utf8(f)).size() > 31) continue;
        if (r->fixedOnly) {
            NSFont* font = [NSFont fontWithDescriptor:[NSFontDescriptor fontDescriptorWithFontAttributes:@{NSFontFamilyAttribute : f}] size:12];
            if (!font.fixedPitch) continue;
        }
        [names addObject:f];
    }
    NSString* want = ns(r->face);
    if (want.length && [names indexOfObjectPassingTest:^BOOL(NSString* s, NSUInteger, BOOL*) { return [s caseInsensitiveCompare:want] == NSOrderedSame; }] == NSNotFound)
        [names insertObject:want atIndex:0];   // a Windows face without a Mac twin, e.g. "MS Sans Serif"
    _families = names;

    _table = [[NSTableView alloc] initWithFrame:NSZeroRect];
    NSTableColumn* col = [[NSTableColumn alloc] initWithIdentifier:@"f"];
    col.width = 220;
    [_table addTableColumn:col];
    _table.headerView = nil;
    _table.dataSource = self;
    _table.delegate = self;
    _table.rowHeight = 22;
    NSScrollView* sv = [NSScrollView new];
    sv.documentView = _table;
    sv.hasVerticalScroller = YES;
    sv.borderType = NSBezelBorder;

    __weak MWFontSheet* weak = self;
    void (^changed)(id) = ^(id) { [weak updatePreview]; };
    auto check = [&](NSString* t, bool on) {
        NSButton* b = [NSButton checkboxWithTitle:t target:nil action:nil];
        b.state = on ? NSControlStateValueOn : NSControlStateValueOff;
        [_actions addObject:[MWAction on:b block:changed]];
        return b;
    };
    _bold = check(@"Bold", r->bold);
    _italic = check(@"Italic", r->italic);
    _under = check(@"Underline", r->underline);
    _strike = check(@"Strikethrough", r->strike);
    _size = [NSComboBox new];
    for (int s : {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72}) [_size addItemWithObjectValue:@(s)];
    _size.stringValue = [NSString stringWithFormat:@"%g", r->pointSize > 0 ? r->pointSize : 10];
    _size.delegate = (id)self;
    [_actions addObject:[MWAction on:_size block:changed]];
    _color = [[NSColorWell alloc] initWithFrame:NSMakeRect(0, 0, 44, 24)];
    _color.color = [NSColor colorWithSRGBRed:(r->rgb >> 16 & 255) / 255.0 green:(r->rgb >> 8 & 255) / 255.0 blue:(r->rgb & 255) / 255.0 alpha:1];
    [_actions addObject:[MWAction on:_color block:changed]];
    _preview = [NSTextField labelWithString:@"AaBbYyZz 123"];
    _preview.alignment = NSTextAlignmentCenter;
    _preview.lineBreakMode = NSLineBreakByClipping;

    NSStackView* sizeRow = [NSStackView stackViewWithViews:@[ [NSTextField labelWithString:@"Size:"], _size ]];
    NSStackView* colorRow = [NSStackView stackViewWithViews:@[ [NSTextField labelWithString:@"Color:"], _color ]];
    NSStackView* right = [NSStackView stackViewWithViews:@[ _bold, _italic, _under, _strike, sizeRow, colorRow ]];
    right.orientation = NSUserInterfaceLayoutOrientationVertical;
    right.alignment = NSLayoutAttributeLeading;
    NSStackView* top = [NSStackView stackViewWithViews:@[ sv, right ]];
    top.alignment = NSLayoutAttributeTop;
    top.spacing = 20;
    NSButton* ok = [NSButton buttonWithTitle:@"OK" target:nil action:nil];
    NSButton* cancel = [NSButton buttonWithTitle:@"Cancel" target:nil action:nil];
    ok.keyEquivalent = @"\r";
    cancel.keyEquivalent = @"\x1B";
    [_actions addObject:[MWAction on:ok block:^(id) { [NSApp stopModalWithCode:NSModalResponseOK]; }]];
    [_actions addObject:[MWAction on:cancel block:^(id) { [NSApp stopModalWithCode:NSModalResponseCancel]; }]];
    NSStackView* buttons = [NSStackView stackViewWithViews:@[ cancel, ok ]];
    NSStackView* all = [NSStackView stackViewWithViews:@[ top, _preview, buttons ]];
    all.orientation = NSUserInterfaceLayoutOrientationVertical;
    all.alignment = NSLayoutAttributeTrailing;
    all.spacing = 16;
    all.translatesAutoresizingMaskIntoConstraints = NO;
    NSView* content = [NSView new];
    [content addSubview:all];
    [NSLayoutConstraint activateConstraints:@[
        [all.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:20], [all.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-20],
        [all.topAnchor constraintEqualToAnchor:content.topAnchor constant:20], [all.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-20],
        [sv.widthAnchor constraintEqualToConstant:240], [sv.heightAnchor constraintEqualToConstant:200],
        [_size.widthAnchor constraintEqualToConstant:76], [_preview.heightAnchor constraintEqualToConstant:64],
        [_preview.widthAnchor constraintEqualToAnchor:all.widthAnchor], [top.widthAnchor constraintEqualToAnchor:all.widthAnchor],
        [_color.widthAnchor constraintEqualToConstant:44], [_color.heightAnchor constraintEqualToConstant:24],
        [ok.widthAnchor constraintGreaterThanOrEqualToConstant:80], [cancel.widthAnchor constraintGreaterThanOrEqualToConstant:80],
    ]];
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 420, 370) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:YES];
    _window.releasedWhenClosed = NO;
    _window.title = @"Font";
    _window.contentView = content;
    [_window setContentSize:content.fittingSize];
    [_table reloadData];
    NSUInteger row = [_families indexOfObjectPassingTest:^BOOL(NSString* s, NSUInteger, BOOL*) { return [s caseInsensitiveCompare:want] == NSOrderedSame; }];
    if (row == NSNotFound) row = 0;
    if (_families.count) {
        [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
        [_table scrollRowToVisible:NSInteger(std::min(row + 4, _families.count - 1))];
    }
    [self updatePreview];
    return self;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)t { return NSInteger(_families.count); }
- (NSView*)tableView:(NSTableView*)t viewForTableColumn:(NSTableColumn*)c row:(NSInteger)row {
    NSTextField* f = [t makeViewWithIdentifier:@"cell" owner:nil];
    if (!f) { f = [NSTextField labelWithString:@""]; f.identifier = @"cell"; f.lineBreakMode = NSLineBreakByTruncatingTail; }
    f.stringValue = _families[NSUInteger(row)];
    return f;
}
- (void)tableViewSelectionDidChange:(NSNotification*)n { [self updatePreview]; }
- (void)controlTextDidChange:(NSNotification*)n { [self updatePreview]; }
- (void)comboBoxSelectionDidChange:(NSNotification*)n { dispatch_async(dispatch_get_main_queue(), ^{ [self updatePreview]; }); }
- (NSString*)face { NSInteger r = _table.selectedRow; return r >= 0 ? _families[NSUInteger(r)] : @""; }
- (double)points { double p = _size.doubleValue; return p >= 1 && p <= 1000 ? p : 10; }
- (void)updatePreview {
    NSFontManager* fm = NSFontManager.sharedFontManager;
    NSFontTraitMask traits = (_bold.state ? NSBoldFontMask : 0) | (_italic.state ? NSItalicFontMask : 0);
    double size = std::min(self.points * 4 / 3, 48.0);
    NSFont* f = [fm fontWithFamily:self.face traits:traits weight:_bold.state ? 9 : 5 size:size];
    if (!f) f = _bold.state ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size];
    // The program's colour is for its own paper; one that cannot be told from this window gets the opposite behind it.
    NSColor* c = [_color.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    const double light = c ? 0.21 * c.redComponent + 0.72 * c.greenComponent + 0.07 * c.blueComponent : 0.5;
    const bool clash = theme::darkMode() ? light < 0.35 : light > 0.85;
    _preview.drawsBackground = clash;
    _preview.backgroundColor = theme::darkMode() ? NSColor.whiteColor : NSColor.darkGrayColor;
    NSMutableParagraphStyle* centred = [NSMutableParagraphStyle new];
    centred.alignment = NSTextAlignmentCenter;
    _preview.attributedStringValue = [[NSAttributedString alloc] initWithString:@"AaBbYyZz 123" attributes:@{
        NSFontAttributeName : f, NSForegroundColorAttributeName : _color.color, NSParagraphStyleAttributeName : centred,
        NSUnderlineStyleAttributeName : @(_under.state ? NSUnderlineStyleSingle : 0), NSStrikethroughStyleAttributeName : @(_strike.state ? NSUnderlineStyleSingle : 0)}];
}
- (void)store:(FontDialogReq*)r {
    r->face = utf8(self.face);
    r->pointSize = self.points;
    r->bold = _bold.state;
    r->italic = _italic.state;
    r->underline = _under.state;
    r->strike = _strike.state;
    NSColor* c = [_color.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (c) r->rgb = u32(std::lround(c.redComponent * 255)) << 16 | u32(std::lround(c.greenComponent * 255)) << 8 | u32(std::lround(c.blueComponent * 255));
}
@end

NSWindow* makeFontWindow(FontDialogReq& r, id __strong* keep) {
    MWFontSheet* s = [[MWFontSheet alloc] initWithRequest:&r];
    *keep = s;
    return s.window;
}

bool MacPlatform::fontDialog(FontDialogReq& r) {
    if (g_unseen) { r.ok = false; return true; }
    runModalService([&] {
        MWFontSheet* s = [[MWFontSheet alloc] initWithRequest:&r];
        NSWindow* parent = mSheetParent(r.owner);
        if (parent) [parent beginSheet:s.window completionHandler:nil];
        else [s.window center];
        NSModalResponse code = [NSApp runModalForWindow:s.window];
        if (parent) [parent endSheet:s.window];
        [s.window orderOut:nil];
        if (NSColorPanel.sharedColorPanelExists) [NSColorPanel.sharedColorPanel orderOut:nil];
        r.ok = code == NSModalResponseOK;
        if (r.ok) [s store:&r];
    });
    return true;
}

// ---- printing ------------------------------------------------------------------------------------
bool MacPlatform::printDialog(PrintDialogReq& r) {
    if (g_unseen) { r.ok = false; return true; }
    runModalService([&] {
        NSPrintInfo* info = mPrintInfo_ ? [mPrintInfo_ copy] : [NSPrintInfo.sharedPrintInfo copy];
        info.orientation = r.landscape ? NSPaperOrientationLandscape : NSPaperOrientationPortrait;
        NSMutableDictionary* d = info.dictionary;
        d[NSPrintCopies] = @(std::max(1, r.copies));
        d[NSPrintMustCollate] = @(r.collate);
        d[NSPrintAllPages] = @(r.allPages);
        d[NSPrintFirstPage] = @(r.fromPage);
        d[NSPrintLastPage] = @(r.toPage);
        [NSApp activateIgnoringOtherApps:YES];
        if (r.setupOnly) {
            r.ok = [[NSPageLayout pageLayout] runModalWithPrintInfo:info] == NSModalResponseOK;
        } else {
            NSPrintPanel* p = [NSPrintPanel printPanel];
            p.options = NSPrintPanelShowsCopies | NSPrintPanelShowsPageRange | NSPrintPanelShowsPaperSize | NSPrintPanelShowsOrientation;
            r.ok = [p runModalWithPrintInfo:info] == NSModalResponseOK;
        }
        if (!r.ok) return;
        mPrintInfo_ = info;
        d = info.dictionary;
        r.landscape = info.orientation == NSPaperOrientationLandscape;
        NSSize paper = info.paperSize;
        r.paperWpt = r.landscape ? std::min(paper.width, paper.height) : paper.width;
        r.paperHpt = r.landscape ? std::max(paper.width, paper.height) : paper.height;
        r.copies = std::max(1, [d[NSPrintCopies] intValue]);
        r.collate = [d[NSPrintMustCollate] boolValue];
        NSNumber* all = d[NSPrintAllPages];
        r.allPages = !all || all.boolValue;
        if (!r.allPages) {
            r.fromPage = std::clamp([d[NSPrintFirstPage] intValue], r.minPage, std::max(r.minPage, r.maxPage));
            r.toPage = std::clamp([d[NSPrintLastPage] intValue], r.fromPage, std::max(r.fromPage, r.maxPage));
        }
        r.printer = utf8(info.printer.name ? info.printer.name : @"");
    });
    return true;
}

void MacPlatform::submitPrintJob(const std::string& pdfPath, const std::string& title, int copies, bool interactive) {
    if (g_unseen) return;                             // tests never reach a real printer
    mainexec::post([=, this] {
        PDFDocument* doc = [[PDFDocument alloc] initWithURL:[NSURL fileURLWithPath:ns(pdfPath)]];
        if (!doc || !doc.pageCount) { WARN("platform", "print job %s is empty", pdfPath.c_str()); return; }
        NSPrintInfo* info = mPrintInfo_ ? [mPrintInfo_ copy] : [NSPrintInfo.sharedPrintInfo copy];
        // The program already selected the pages and drew the margins.
        info.dictionary[NSPrintAllPages] = @YES;
        info.dictionary[NSPrintCopies] = @(std::max(1, copies));
        info.topMargin = info.bottomMargin = info.leftMargin = info.rightMargin = 0;
        info.horizontallyCentered = info.verticallyCentered = NO;
        NSSize page = [[doc pageAtIndex:0] boundsForBox:kPDFDisplayBoxMediaBox].size;
        info.orientation = page.width > page.height ? NSPaperOrientationLandscape : NSPaperOrientationPortrait;
        NSPrintOperation* op = [doc printOperationForPrintInfo:info scalingMode:kPDFPrintPageScaleNone autoRotate:NO];
        op.jobTitle = ns(title);
        op.showsPrintPanel = interactive;
        op.showsProgressPanel = YES;
        ++modalServices;
        [op runOperation];
        --modalServices;
    });
}

// ---- clipboard -----------------------------------------------------------------------------------
NSPasteboard* clipboardBoard() {
    if (!g_unseen) return NSPasteboard.generalPasteboard;
    static NSPasteboard* own = [NSPasteboard pasteboardWithUniqueName];
    return own;
}

void MacPlatform::setClipboard(const ClipboardData& d) {
    mainexec::run([&] {
        NSPasteboard* pb = clipboardBoard();
        [pb clearContents];
        if (d.textUtf8) [pb setString:ns(*d.textUtf8) forType:NSPasteboardTypeString];
        if (d.rtf) [pb setData:[NSData dataWithBytes:d.rtf->data() length:d.rtf->size()] forType:NSPasteboardTypeRTF];
        if (d.image) {
            CGImageRef cg = imaging::createCGImage(d.image);
            NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
            CGImageRelease(cg);
            if (NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]) [pb setData:png forType:NSPasteboardTypePNG];
            if (NSData* tiff = rep.TIFFRepresentation) [pb setData:tiff forType:NSPasteboardTypeTIFF];
        }
        std::lock_guard<std::mutex> lk(mu_);
        clipSerial_ = clipCacheSerial_ = u32(pb.changeCount);
        clipCache_ = d;
    });
}

ClipboardData MacPlatform::getClipboard() {
    ClipboardData out;
    mainexec::run([&] {
        NSPasteboard* pb = clipboardBoard();
        u32 serial = u32(pb.changeCount);
        clipSerial_ = serial;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (serial == clipCacheSerial_) { out = clipCache_; return; }
        }
        if (NSString* s = [pb stringForType:NSPasteboardTypeString]) out.textUtf8 = utf8(s);
        if (NSData* rtf = [pb dataForType:NSPasteboardTypeRTF]) out.rtf = std::string(static_cast<const char*>(rtf.bytes), rtf.length);
        NSData* img = [pb dataForType:NSPasteboardTypePNG];
        if (!img) img = [pb dataForType:NSPasteboardTypeTIFF];
        if (img) {
            NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:img];
            if (CGImageRef cg = rep.CGImage) out.image = imaging::fromCGImage(cg, int(CGImageGetWidth(cg)), int(CGImageGetHeight(cg)));
        }
        std::lock_guard<std::mutex> lk(mu_);
        if (out.empty()) return;                              // see syncFromHost
        clipCache_ = out;
        clipCacheSerial_ = serial;
    });
    return out;
}

u32 MacPlatform::clipboardSerial() {
    // Programs ask for this in their idle loops, so the pasteboard is looked at a few times a second at most. The
    // answer to the first question after something the user did is fresh: that is a menu opening or a paste.
    s64 now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - clipChecked_ > 250) {
        mainexec::run([this] { clipSerial_ = u32(clipboardBoard().changeCount); });
        clipChecked_ = now;
    }
    return clipSerial_;
}

// ---- misc services -------------------------------------------------------------------------------
void MacPlatform::beep(u16 type) {
    if (g_unseen) { LOG("platform", "beep %04x", type); return; }
    mainexec::post([type] {
        NSString* name = nil;
        switch (type & 0xF0) {
        case 0x10: name = @"Basso"; break;       // MB_ICONHAND
        case 0x20: name = @"Tink"; break;        // MB_ICONQUESTION
        case 0x30: name = @"Sosumi"; break;      // MB_ICONEXCLAMATION
        case 0x40: name = @"Pop"; break;         // MB_ICONASTERISK
        default: break;
        }
        NSSound* s = name && type != 0xFFFF ? [NSSound soundNamed:name] : nil;
        if (!s) { NSBeep(); return; }
        if (s.playing) [s stop];
        [s play];
    });
}

bool MacPlatform::openExternal(const std::string& what) {
    if (g_unseen) { printf("OPEN %s\n", what.c_str()); return true; }
    bool ok = false;
    mainexec::run([&] {
        NSString* s = ns(what);
        NSURL* u = what.find("://") != std::string::npos || what.compare(0, 7, "mailto:") == 0 ? [NSURL URLWithString:s] : [NSURL fileURLWithPath:s];
        if (!u || (u.fileURL && ![u checkResourceIsReachableAndReturnError:nil])) return;
        ok = [NSWorkspace.sharedWorkspace openURL:u];
    });
    return ok;
}

void MacPlatform::setAppIdentity(const std::string& name, const HostImage& icon) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!name.empty()) appName_ = name;
        if (icon) appIcon_ = icon;
    }
    mainexec::post([name, icon] {
        // An app bundle has a real icon and name already; do not replace the sharper artwork.
        bool bundled = [NSBundle.mainBundle objectForInfoDictionaryKey:@"MacWin3Program"] != nil;
        if (icon && !bundled) {
            CGImageRef cg = imaging::createAppTile(icon, 512);
            NSApp.applicationIconImage = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(128, 128)];
            CGImageRelease(cg);
        }
        if (!name.empty()) MenuBar::get().appNameChanged();
    });
}

void MacPlatform::appCrashed(const std::string& app, const std::string& details) {
    WARN("crash", "%s: %s", app.c_str(), details.c_str());
    runModalService([&] {
        NSAlert* a = [NSAlert new];
        a.alertStyle = NSAlertStyleCritical;
        // KERNEL knows the program by its module description, which may be a whole copyright line.
        NSString* name = ns(app);
        if (!name.length || name.length > 40 || [name.lowercaseString containsString:@"(c)"] || [name.lowercaseString containsString:@"copyright"]) name = ns(appName());
        a.messageText = [NSString stringWithFormat:@"“%@” quit unexpectedly.", name];
        a.informativeText = @"The Windows program performed an operation that is not allowed. Other running programs are not affected.";
        NSScrollView* sv = [NSTextView scrollableTextView];
        sv.frame = NSMakeRect(0, 0, 420, 150);
        sv.borderType = NSBezelBorder;
        NSTextView* tv = sv.documentView;
        tv.string = ns(details);
        tv.editable = NO;
        tv.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
        a.accessoryView = sv;
        [a addButtonWithTitle:@"OK"];
        [a addButtonWithTitle:@"Copy Details"];
        if (runAlert(a, nil) == NSAlertSecondButtonReturn) {
            [clipboardBoard() clearContents];
            [clipboardBoard() setString:ns(details) forType:NSPasteboardTypeString];
        }
    });
}
