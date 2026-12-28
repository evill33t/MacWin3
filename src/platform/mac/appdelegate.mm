// Application life cycle, Settings and About windows.
#include "platform/mac/mac_internal.h"

#include <dlfcn.h>

#include "platform/mac/imaging.h"
#include "platform/mac/theme.h"

static std::string g_containerDir;

static NSString* const kAppearanceKey = @"MacWin3Appearance";   // 0 light, 1 dark, 2 like the system
static NSString* const kGraphicsKey = @"MacWin3Graphics";       // 0 automatic, 1 standard resolution

// ---- delegate ------------------------------------------------------------------------------------
@implementation MWAppDelegate
- (void)applicationWillFinishLaunching:(NSNotification*)n { MenuBar::get().install(); }
- (void)applicationDidFinishLaunching:(NSNotification*)n {
    g_mac->launched = true;
    if (!g_unseen) [NSApp activateIgnoringOtherApps:YES];
    if (g_mac->hooks.launched) g_mac->hooks.launched(std::move(g_mac->pendingFiles));
    g_mac->pendingFiles.clear();
}
- (void)application:(NSApplication*)app openURLs:(NSArray<NSURL*>*)urls {
    std::vector<std::string> files;
    for (NSURL* u in urls) if (u.fileURL && u.path) files.push_back(utf8(u.path));
    if (files.empty()) return;
    if (!g_mac->launched) g_mac->pendingFiles.insert(g_mac->pendingFiles.end(), files.begin(), files.end());
    else if (g_mac->hooks.openFiles) g_mac->hooks.openFiles(std::move(files));
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
    // The program decides: it may ask to save. When it has ended, the event loop stops by itself.
    if (!sched::anyAlive()) return NSTerminateNow;
    g_mac->mQuitRequested();
    return NSTerminateCancel;
}
- (void)applicationDidBecomeActive:(NSNotification*)n { g_mac->mAppActive(true); if (MacWin* k = g_mac->mKeyWin()) g_mac->mKeyWindowChanged(k); }
- (void)applicationDidResignActive:(NSNotification*)n { g_mac->mAppActive(false); }
- (void)applicationDidChangeScreenParameters:(NSNotification*)n {
    g_mac->mScreensChanged();
    // The origin of guest coordinates may have moved with the main screen's size.
    for (const MacWinRef& w : g_mac->allWindows()) if (w->win && !w->destroyed) g_mac->mReportFrame(*w, false);
}
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)app { return YES; }
- (BOOL)applicationShouldHandleReopen:(NSApplication*)app hasVisibleWindows:(BOOL)any { return YES; }
@end

// ---- settings ------------------------------------------------------------------------------------
@interface MWSettings : NSObject
@property(nonatomic) NSWindow* window;
@end
@implementation MWSettings
- (void)changed:(NSPopUpButton*)b { [NSUserDefaults.standardUserDefaults setInteger:b.indexOfSelectedItem forKey:b.identifier]; }
- (void)showDrive:(id)s { [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:ns(g_containerDir) isDirectory:YES]]; }
- (NSPopUpButton*)popup:(NSArray<NSString*>*)titles key:(NSString*)key {
    NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [p addItemsWithTitles:titles];
    p.identifier = key;
    p.target = self;
    p.action = @selector(changed:);
    [p selectItemAtIndex:std::min<NSInteger>([NSUserDefaults.standardUserDefaults integerForKey:key], p.numberOfItems - 1)];
    return p;
}
- (instancetype)init {
    if (!(self = [super init])) return nil;
    NSPopUpButton* appearance = [self popup:@[ @"Light", @"Dark", @"Match System" ] key:kAppearanceKey];
    NSPopUpButton* graphics = [self popup:@[ @"Automatic (Retina text)", @"Standard resolution" ] key:kGraphicsKey];
    NSButton* drive = [NSButton buttonWithTitle:@"Show in Finder" target:self action:@selector(showDrive:)];
    drive.enabled = !g_containerDir.empty();
    NSTextField* note = [NSTextField wrappingLabelWithString:[NSString stringWithFormat:@"Appearance and graphics change the next time %@ starts.", ns(g_mac->appName())]];
    note.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    note.textColor = NSColor.secondaryLabelColor;
    NSGridView* g = [NSGridView gridViewWithViews:@[
        @[ [NSTextField labelWithString:@"Appearance:"], appearance ], @[ [NSTextField labelWithString:@"Graphics:"], graphics ],
        @[ [NSTextField labelWithString:@"Windows drive C:"], drive ], @[ NSGridCell.emptyContentView, note ],
    ]];
    [g columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    g.rowAlignment = NSGridRowAlignmentFirstBaseline;
    g.rowSpacing = 12;
    g.translatesAutoresizingMaskIntoConstraints = NO;
    [note.widthAnchor constraintLessThanOrEqualToConstant:260].active = YES;
    NSView* v = [[NSView alloc] initWithFrame:NSZeroRect];
    [v addSubview:g];
    [NSLayoutConstraint activateConstraints:@[
        [g.topAnchor constraintEqualToAnchor:v.topAnchor constant:20], [g.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:24],
        [g.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-24], [g.bottomAnchor constraintEqualToAnchor:v.bottomAnchor constant:-20],
    ]];
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 180) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                            backing:NSBackingStoreBuffered defer:YES];
    _window.releasedWhenClosed = NO;
    _window.title = @"Settings";
    _window.contentView = v;
    [_window setContentSize:v.fittingSize];
    [_window center];
    return self;
}
@end

NSWindow* settingsWindow() {
    static MWSettings* s = nil;
    if (!s) s = [MWSettings new];
    return s.window;
}
void showSettingsWindow() { [settingsWindow() makeKeyAndOrderFront:nil]; }

void showAboutPanel() {
    NSMutableDictionary* o = [NSMutableDictionary dictionary];
    o[NSAboutPanelOptionApplicationName] = ns(g_mac->appName());
    o[NSAboutPanelOptionApplicationIcon] = NSApp.applicationIconImage;
    o[NSAboutPanelOptionApplicationVersion] = @"";
    o[NSAboutPanelOptionVersion] = @"";
    NSMutableParagraphStyle* ps = [NSMutableParagraphStyle new];
    ps.alignment = NSTextAlignmentCenter;
    o[NSAboutPanelOptionCredits] = [[NSAttributedString alloc] initWithString:@"A Windows 3.1 program running on macOS with MacWin3."
        attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:NSFont.smallSystemFontSize], NSForegroundColorAttributeName : NSColor.labelColor,
                     NSParagraphStyleAttributeName : ps}];
    [NSApp orderFrontStandardAboutPanelWithOptions:o];
}

// ---- entry points --------------------------------------------------------------------------------
namespace macapp {

// A bare executable shows up as "macwin3" in the menu bar and the Dock. LaunchServices keeps the name per
// process and has no public setter; the call is optional and looked up at run time.
static void renameProcess(const std::string& name) {
    using Asn = CFTypeRef;
    using GetAsn = Asn (*)();
    using SetItem = OSStatus (*)(int, Asn, CFStringRef, CFStringRef, CFDictionaryRef*);
    void* h = dlopen("/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/LaunchServices", RTLD_LAZY | RTLD_NOLOAD);
    if (!h) return;
    auto getAsn = reinterpret_cast<GetAsn>(dlsym(h, "_LSGetCurrentApplicationASN"));
    auto setItem = reinterpret_cast<SetItem>(dlsym(h, "_LSSetApplicationInformationItem"));
    auto* key = static_cast<CFStringRef*>(dlsym(h, "_kLSDisplayNameKey"));
    if (getAsn && setItem && key) if (Asn asn = getAsn()) setItem(-2, asn, *key, (__bridge CFStringRef)ns(name), nullptr);
}

std::unique_ptr<Platform> create(const Options& o) {
    g_containerDir = o.containerDir;
    g_unseen = o.background;
    NSString* bundled = [NSBundle.mainBundle objectForInfoDictionaryKey:@"MacWin3Program"] ? [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"] : nil;
    std::string name = bundled.length ? utf8(bundled) : o.appName;
    if (!bundled.length && !name.empty()) {
        // AppKit takes the application menu's title from here; it has to be set before NSApplication exists.
        NSMutableDictionary* info = (NSMutableDictionary*)NSBundle.mainBundle.infoDictionary;
        if ([info isKindOfClass:NSMutableDictionary.class]) info[@"CFBundleName"] = ns(name);
        NSProcessInfo.processInfo.processName = ns(name);
    }
    NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
    [ud registerDefaults:@{
        @"ApplePressAndHoldEnabled" : @NO,                       // holding a key repeats it instead of offering accents
        @"NSAutomaticWindowAnimationsEnabled" : @YES,
        @"NSDisabledDictationMenuItem" : @YES,
        @"NSDisabledCharacterPaletteMenuItem" : @YES,
        @"NSQuitAlwaysKeepsWindows" : @NO,
    }];
    int scale = o.scale;
    if (!scale && [ud integerForKey:kGraphicsKey] == 1) scale = 1;
    auto p = std::make_unique<MacPlatform>(scale);
    if (!name.empty()) p->setAppIdentity(name, {});
    NSWindow.allowsAutomaticWindowTabbing = NO;
    NSApp.activationPolicy = o.background ? NSApplicationActivationPolicyProhibited : NSApplicationActivationPolicyRegular;
    if (!bundled.length && !name.empty() && !o.background) renameProcess(name);
    // The guest's colours are fixed when it starts, so its windows and panels keep one appearance.
    const bool dark = o.dark || darkAppearance();
    NSApp.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    static MWAppDelegate* delegate = [MWAppDelegate new];
    NSApp.delegate = delegate;
    theme::setDarkMode(dark);
    theme::setMainExecutor([](std::function<void()> f) { mainexec::run(f); });
    return p;
}

bool darkAppearance() {
    NSUserDefaults* ud = NSUserDefaults.standardUserDefaults;
    switch ([ud integerForKey:kAppearanceKey]) {
    case 1: return true;
    case 2: return [[ud stringForKey:@"AppleInterfaceStyle"] isEqualToString:@"Dark"];
    default: return false;
    }
}

void run(Hooks hooks) {
    g_mac->hooks = std::move(hooks);
    [NSApp run];
}

void stop() {
    mainexec::post([] {
        // Ends a modal session first, if there is one, then the event loop itself.
        bool modal = NSApp.modalWindow != nil;
        if (modal) [NSApp stopModalWithCode:NSModalResponseAbort];
        else [NSApp stop:nil];
        // Both take effect after the next event.
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                        windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:YES];
        if (modal) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ stop(); });
    });
}

HostWin focusedWindow() {
    MacWin* w = g_mac->mMainWin();
    return w ? w->id : 0;
}

}  // namespace macapp
