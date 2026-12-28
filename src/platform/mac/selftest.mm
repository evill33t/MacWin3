// macwin3 --mac-selftest: exercises the AppKit code without a guest and without showing anything. All windows
// are transparent and far outside of the screens.
#include "platform/mac/mac_internal.h"

#include <Metal/Metal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>
#include <tuple>

#include "platform/mac/imaging.h"
#include "platform/mac/selftest.h"
#include "platform/mac/theme.h"
#include "platform/mainqueue.h"
#include "platform/mainwait.h"

NSAlert* makeMessageAlert(const MessageBoxReq& r, const std::string& ownerTitle, std::vector<int>& ids);
NSWindow* makeFontWindow(FontDialogReq& r, id __strong* keep);
NSWindow* settingsWindow();

namespace selftest {
int failed = 0, checks = 0;
std::string dir;

void check(bool ok, const std::string& what) {
    ++checks;
    if (ok) return;
    ++failed;
    printf("FAIL %s\n", what.c_str());
}
}  // namespace selftest

using namespace selftest;
#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__)

namespace {
std::vector<InputEvent> g_events;

void spin(int ms) {
    @autoreleasepool {
        mainqueue::pump();
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, ms / 1000.0, false);
        mainqueue::pump();
    }
}

void saveImage(CGImageRef img, const std::string& name) { check(imaging::writePng(img, dir + "/" + name + ".png"), name); }
}  // namespace

void selftest::save(NSBitmapImageRep* rep, const std::string& name) {
    NSData* d = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    check([d writeToFile:ns(dir + "/" + name + ".png") atomically:YES], "write " + name);
}

NSBitmapImageRep* selftest::snapshot(NSWindow* w) {
    NSView* v = w.contentView.superview ? w.contentView.superview : w.contentView;
    [v layoutSubtreeIfNeeded];
    [v displayIfNeeded];
    NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
    if (![w conformsToProtocol:@protocol(MWHostWindow)]) {
        // Alerts get their material from the window server; without it black text would stand on nothing.
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [w.effectiveAppearance performAsCurrentDrawingAppearance:^{
            [NSColor.windowBackgroundColor setFill];
            NSRectFillUsingOperation(v.bounds, NSCompositingOperationDestinationOver);
        }];
        [NSGraphicsContext restoreGraphicsState];
    }
    return rep;
}

namespace {

// What CoreAnimation shows for a layer: renders the live tree through Metal, top row first.
std::shared_ptr<HostImage> renderLayerRaw(CALayer* layer, int w, int h, int scale, bool bottomUp) {
    static id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    static id<MTLCommandQueue> q = [dev newCommandQueue];
    if (!dev || !q) return nullptr;
    const int pw = w * scale, ph = h * scale;
    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:NSUInteger(pw) height:NSUInteger(ph) mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModeShared;
    id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
    CARenderer* r = [CARenderer rendererWithMTLTexture:tex options:@{kCARendererColorSpace : (__bridge id)imaging::srgb(), kCARendererMetalCommandQueue : q}];
    CALayer* old = layer.superlayer;
    CGRect keep = layer.frame;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CALayer* root = [CALayer layer];
    root.frame = CGRectMake(0, 0, pw, ph);
    CALayer* zoom = [CALayer layer];
    zoom.anchorPoint = CGPointZero;
    zoom.bounds = CGRectMake(0, 0, w, h);
    zoom.transform = CATransform3DMakeScale(scale, scale, 1);
    [root addSublayer:zoom];
    [zoom addSublayer:layer];
    layer.frame = CGRectMake(0, 0, w, h);
    r.layer = root;                                       // before the commit, or the renderer sees an empty tree
    r.bounds = CGRectMake(0, 0, pw, ph);
    [CATransaction commit];
    [CATransaction flush];
    [r beginFrameAtTime:CACurrentMediaTime() timeStamp:nullptr];
    [r addUpdateRect:r.bounds];
    [r render];
    [r endFrame];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    [cb commit];
    [cb waitUntilCompleted];
    std::vector<u32> px(size_t(pw) * size_t(ph));
    [tex getBytes:px.data() bytesPerRow:NSUInteger(pw * 4) fromRegion:MTLRegionMake2D(0, 0, NSUInteger(pw), NSUInteger(ph)) mipmapLevel:0];
    if (bottomUp) for (int y = 0; y < ph / 2; ++y) std::swap_ranges(px.begin() + y * pw, px.begin() + (y + 1) * pw, px.begin() + (ph - 1 - y) * pw);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [layer removeFromSuperlayer];
    if (old) [old insertSublayer:layer atIndex:0];
    layer.frame = keep;
    [CATransaction commit];
    auto shot = std::make_shared<HostImage>();
    shot->w = pw;
    shot->h = ph;
    shot->px = std::move(px);
    return shot;
}

// Raw texture values: NSBitmapImageRep's colours would go through a display profile first.
u32 colorAt(const std::shared_ptr<HostImage>& s, int x, int y) { return s->px[size_t(y) * size_t(s->w) + size_t(x)] & 0xFFFFFF; }
}  // namespace
void selftest::save(const std::shared_ptr<HostImage>& s, const std::string& name) {
    CGImageRef cg = imaging::createCGImage(*s);
    saveImage(cg, name);
    CGImageRelease(cg);
}

// The row order of the renderer's texture is found out with a plain image whose orientation is beyond doubt:
// a CGImage's first row is its top, and a layer always shows it upright.
std::shared_ptr<HostImage> selftest::renderLayer(CALayer* layer, int w, int h, int scale) {
    static const int order = [] {
        HostImage i;
        i.w = i.h = 8;
        i.px.assign(64, 0xFFFFFFFF);
        std::fill(i.px.begin(), i.px.begin() + 32, 0xFF000000);     // black top half
        CGImageRef cg = imaging::createCGImage(i);
        CALayer* l = [CALayer layer];
        l.contents = (__bridge id)cg;
        CGImageRelease(cg);
        auto rep = renderLayerRaw(l, 8, 8, 1, false);
        if (!rep) return -1;
        bool blackFirst = colorAt(rep, 4, 1) == 0 && colorAt(rep, 4, 6) == 0xFFFFFF, whiteFirst = colorAt(rep, 4, 1) == 0xFFFFFF && colorAt(rep, 4, 6) == 0;
        CHECK(blackFirst || whiteFirst);
        printf("CARenderer delivers rows %s\n", whiteFirst ? "bottom up" : "top down");
        return int(whiteFirst);
    }();
    return order < 0 ? nullptr : renderLayerRaw(layer, w, h, scale, order == 1);
}

NSEvent* selftest::keyEvent(NSEventType t, NSWindow* w, NSString* chars, NSString* bare, u16 code, NSEventModifierFlags f, bool repeat) {
    return [NSEvent keyEventWithType:t location:NSZeroPoint modifierFlags:f timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber
                             context:nil characters:chars charactersIgnoringModifiers:bare isARepeat:repeat keyCode:code];
}

selftest::KeyFor selftest::keyFor(unichar c) {
    static const std::map<unichar, KeyFor> table = [] {
        std::map<unichar, KeyFor> t;
        const NSEventModifierFlags S = NSEventModifierFlagShift, O = NSEventModifierFlagOption;
        for (NSEventModifierFlags f : {NSEventModifierFlags(0), S, O, S | O})
            for (u16 code = 0; code < 0x33; ++code) {
                NSString* s = [keyEvent(NSEventTypeKeyDown, nil, @"", @"", code) charactersByApplyingModifiers:f];
                if (s.length == 1) t.insert({[s characterAtIndex:0], {code, f}});
            }
        return t;
    }();
    auto it = table.find(c);
    return it == table.end() ? KeyFor{} : it->second;
}

namespace {

std::shared_ptr<Surface> pattern(int w, int h, int scale) {
    auto s = std::make_shared<Surface>(w, h, scale);
    auto put = [&](int x, int y, u32 c) { if (x >= 0 && y >= 0 && x < s->pw() && y < s->ph()) s->px[size_t(y) * size_t(s->pw()) + size_t(x)] = 0xFF000000 | c; };
    auto fill = [&](Rect r, u32 c) { for (int y = r.top * scale; y < r.bottom * scale; ++y) for (int x = r.left * scale; x < r.right * scale; ++x) put(x, y, c); };
    fill({0, 0, w, h}, 0xFFFFFF);
    fill({0, 0, 20, 20}, 0xFF0000);              // red: top left
    fill({w - 20, 0, w, 20}, 0x00FF00);          // green: top right
    fill({0, h - 20, 20, h}, 0x0000FF);          // blue: bottom left
    fill({w - 20, h - 20, w, h}, 0xFFFF00);      // yellow: bottom right
    for (int y = 30; y < 60; ++y) for (int x = 30; x < 90; ++x) if ((x + y) & 1) fill({x, y, x + 1, y + 1}, 0);
    for (int i = 0; i < std::min(s->pw(), s->ph()); ++i) put(i, i, 0xFF00FF);
    return s;
}

bool nearColor(u32 a, u32 b) {
    for (int s = 0; s < 24; s += 8) if (std::abs(int(a >> s & 255) - int(b >> s & 255)) > 2) return false;
    return true;
}

std::vector<InputEvent> take(std::initializer_list<InputEvent::Type> types) {
    std::vector<InputEvent> v;
    for (InputEvent& e : g_events) if (std::find(types.begin(), types.end(), e.type) != types.end()) v.push_back(std::move(e));
    g_events.clear();
    return v;
}

constexpr int kFar = -20000;

HostWindowDesc mainDesc(int w, int h) {
    HostWindowDesc d;
    d.hwnd = 0x100;
    d.frame = {kFar, 200, kFar + w, 200 + h + platform().captionHeight()};
    d.title = "Notepad - README.TXT";
    d.hasCaption = d.resizable = d.minimizable = d.maximizable = d.closable = true;
    return d;
}

MenuItemModel item(u16 id, const char* text, const char* accel = "", bool enabled = true, bool checked = false) {
    MenuItemModel i;
    i.id = id;
    i.text = text;
    i.accel = accel;
    i.enabled = enabled;
    i.checked = checked;
    return i;
}
MenuItemModel sep() { MenuItemModel i; i.separator = true; return i; }
MenuItemModel sub(HMENU16 h, const char* text, std::vector<MenuItemModel> items) {
    MenuItemModel i;
    i.text = text;
    i.sub = std::make_shared<MenuModel>();
    i.sub->hmenu = h;
    i.sub->items = std::move(items);
    return i;
}
std::shared_ptr<MenuModel> sampleMenu(bool pasteEnabled) {
    auto m = std::make_shared<MenuModel>();
    m->hmenu = 0x10;
    m->items = {
        sub(0x11, "File", {item(1, "New"), item(2, "Open..."), item(3, "Save", "Ctrl+S"), item(4, "Print", ""), sep(), item(5, "Exit", "Alt+F4")}),
        sub(0x12, "Edit", {item(10, "Undo", "Alt+Bksp"), sep(), item(11, "Cut", "Shift+Del"), item(12, "Copy", "Ctrl+Ins"), item(13, "Paste", "Shift+Ins", pasteEnabled),
                           item(14, "Delete", "Del"), item(15, "Find Next", "F3"), item(16, "Word Wrap", "", true, true)}),
        sub(0x13, "Help", {item(20, "Contents", "F1"), item(21, "About Notepad...")}),
    };
    return m;
}

void testWindows() {
    MacPlatform& p = *g_mac;
    const int cap = p.captionHeight(), scale = p.scale();
    int sw, sh;
    p.screenSize(sw, sh);
    Rect wa = p.workArea();
    printf("screen %dx%d scale %d caption %d work area %d,%d,%d,%d\n", sw, sh, scale, cap, wa.left, wa.top, wa.right, wa.bottom);
    CHECK(cap > 16 && cap < 60);
    CHECK(wa.top > 0 && wa.bottom <= sh);

    HostWindowDesc d = mainDesc(480, 300);
    HostWin id = p.createWindow(d, pattern(480, 300, scale));
    spin(5);
    MacWinRef w = p.find(id);
    CHECK(w && w->win && w->view);
    CHECK(int(w->view.bounds.size.width) == 480 && int(w->view.bounds.size.height) == 300);
    CHECK(p.mGuestFrame(*w) == d.frame);
    CHECK((w->win.styleMask & NSWindowStyleMaskResizable) != 0);
    CHECK((w->win.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary) != 0);
    p.showWindow(id, true, true, false, false);
    p.present(id, {0, 0, 480, 300});
    spin(60);
    CHECK(w->win.isVisible && !w->view.needsFirstPaint);
    CHECK(w->win.alphaValue == 0);
    save(snapshot(w->win), "window-main");

    // The layer that is on screen: orientation, scale and pixel exactness.
    if (auto live = renderLayer(w->view.layer, 480, 300, scale)) {
        save(live, "layer-main");
        CHECK(nearColor(colorAt(live, 5 * scale + 3, 3), 0xFF0000));
        CHECK(nearColor(colorAt(live, 475 * scale, 5 * scale), 0x00FF00));
        CHECK(nearColor(colorAt(live, 5 * scale, 295 * scale), 0x0000FF));
        CHECK(nearColor(colorAt(live, 475 * scale, 295 * scale), 0xFFFF00));
        CHECK(nearColor(colorAt(live, 40 * scale, 41 * scale), 0x000000));      // checkerboard stays sharp
        CHECK(nearColor(colorAt(live, 41 * scale + 4, 41 * scale), 0xFFFFFF));     // off the diagonal line
    }

    // Layer coordinates of the live window: the picture's origin is the upper left corner under the title bar.
    {
        CALayer* frameLayer = w->view.superview.layer;
        CGFloat total = w->win.frame.size.height;
        CGPoint tl = [w->view.layer convertPoint:CGPointMake(0, 0) toLayer:frameLayer], br = [w->view.layer convertPoint:CGPointMake(480, 300) toLayer:frameLayer];
        bool flipped = w->view.superview.isFlipped;
        CHECK(tl.x == 0 && br.x == 480);
        CHECK(flipped ? tl.y == cap && br.y == total : tl.y == total - cap && br.y == 0);
        CALayer* picture = nil;                        // AppKit keeps a backdrop layer of its own in the view
        for (CALayer* l in w->view.layer.sublayers) if (l.contents) picture = l;
        CHECK(picture != nil && picture == w->view.layer.sublayers.lastObject);
        CGRect pf = picture.frame;
        CHECK(CGRectEqualToRect(pf, CGRectMake(0, 0, 480, 300)));
    }

    // --- frame protocol: a stale frame pushed with a title change must not move the window back
    g_events.clear();
    Rect f0 = d.frame, f1 = d.frame.offset(40, 25);
    [w->win setFrame:MacPlatform::toCocoa(f1) display:NO];                       // the user drags
    std::vector<InputEvent> ev;
    for (InputEvent& e : g_events) if (e.type == InputEvent::Call || e.type == InputEvent::WindowMoved) ev.push_back(std::move(e));
    g_events.clear();
    CHECK(ev.size() == 2 && ev[0].type == InputEvent::Call && ev[1].type == InputEvent::WindowMoved && ev[1].frame == f1);
    d.title = "changed";
    p.updateWindow(id, d, w->surface);                                           // the guest has not seen the move yet
    spin(5);
    CHECK(p.mGuestFrame(*w) == f1);
    CHECK([w->win.title isEqualToString:@"changed"]);
    if (!ev.empty()) ev[0].call();                                               // now it has ...
    d.frame = f0;
    p.updateWindow(id, d, w->surface);                                           // ... and moves back on purpose
    spin(5);
    CHECK(p.mGuestFrame(*w) == f0);
    CHECK(take({InputEvent::WindowMoved, InputEvent::WindowResized}).empty());

    // --- resize by the user, then the guest delivers the new surface
    Rect big = f0;
    big.right += 60;
    big.bottom += 40;
    [w->win setFrame:MacPlatform::toCocoa(big) display:NO];
    ev = take({InputEvent::WindowResized});
    CHECK(ev.size() == 1 && ev[0].frame == big);
    // Until the program has drawn, the old picture stays in the upper left corner, not stretched.
    if (auto live = renderLayer(w->view.layer, 540, 340, scale)) {
        save(live, "layer-resizing");
        CHECK(nearColor(colorAt(live, 10 * scale, 2 * scale), 0xFF0000) && nearColor(colorAt(live, 478 * scale, 2 * scale), 0x00FF00));
        CHECK(nearColor(colorAt(live, 10 * scale, 298 * scale), 0x0000FF) && nearColor(colorAt(live, 478 * scale, 298 * scale), 0xFFFF00));
    }
    d.frame = big;
    p.updateWindow(id, d, pattern(540, 340, scale));
    p.present(id, {0, 0, 540, 340});
    spin(40);
    CHECK(int(w->view.bounds.size.width) == 540 && int(w->view.bounds.size.height) == 340);
    if (auto live = renderLayer(w->view.layer, 540, 340, scale)) {
        CHECK(nearColor(colorAt(live, 535 * scale, 335 * scale), 0xFFFF00));
        // Partial update: only the changed part is copied, the rest must survive the buffer swap.
        for (int round = 0; round < 4; ++round) {
            {
                std::lock_guard<std::mutex> lk(w->surface->mu);
                for (int y = (100 + round * 10) * scale; y < (110 + round * 10) * scale; ++y)
                    for (int x = 200 * scale; x < 210 * scale; ++x) w->surface->px[size_t(y) * size_t(w->surface->pw()) + size_t(x)] = 0xFF008080;
            }
            p.present(id, {200, 100 + round * 10, 210, 110 + round * 10});
            spin(25);
        }
        live = renderLayer(w->view.layer, 540, 340, scale);
        save(live, "layer-partial");
        bool all = true;
        for (int round = 0; round < 4; ++round) all &= nearColor(colorAt(live, 205 * scale, (105 + round * 10) * scale), 0x008080);
        CHECK(all);
        CHECK(nearColor(colorAt(live, 535 * scale, 335 * scale), 0xFFFF00) && nearColor(colorAt(live, 5 * scale + 3, 3), 0xFF0000));
    }

    // --- the title names the document like the Finder does
    w->docDos = @"D:\\MYLETT~1.TXT";
    w->docName = @"My letter $1.txt";
    CHECK([withFileName(*w, @"Notepad - MYLETT~1.TXT") isEqualToString:@"Notepad - My letter $1.txt"]);
    CHECK([withFileName(*w, @"The text in the D:\\MYLETT~1.TXT file has changed.") isEqualToString:@"The text in the My letter $1.txt file has changed."]);
    CHECK([withFileName(*w, @"[mylett~1.txt]") isEqualToString:@"[My letter $1.txt]"]);
    CHECK([withFileName(*w, @"Cannot find MYLETT~1.TXT.") isEqualToString:@"Cannot find My letter $1.txt."]);
    for (NSString* other in @[ @"XMYLETT~1.TXT", @"C:\\MYLETT~1.TXT", @"MYLETT~1.TXT.BAK", @"D:\\SUB\\MYLETT~1.TXT" ])
        check([withFileName(*w, other) isEqualToString:other], other.UTF8String);
    w->docDos = w->docName = nil;

    // --- close and zoom buttons only ask
    g_events.clear();
    [w->win performClose:nil];
    CHECK(take({InputEvent::WindowClose}).size() == 1 && w->win.isVisible);
    [w->win performZoom:nil];
    CHECK(take({InputEvent::WindowZoom}).size() == 1);

    // --- modal dialog over a disabled owner
    HostWindowDesc dd;
    dd.owner = id;
    dd.frame = {kFar + 60, 260, kFar + 360, 260 + 160 + cap};
    dd.title = "Find";
    dd.hasCaption = dd.closable = dd.dialog = true;
    HostWin dlg = p.createWindow(dd, pattern(300, 160, scale));
    p.setMenu(id, sampleMenu(false));
    p.enable(id, false);
    p.showWindow(dlg, true, true, false, false);
    p.present(dlg, {0, 0, 300, 160});
    spin(40);
    MacWinRef dw = p.find(dlg);
    CHECK(dw->win.parentWindow == w->win);
    CHECK([dw->win standardWindowButton:NSWindowZoomButton].hidden && ![dw->win standardWindowButton:NSWindowCloseButton].hidden);
    CHECK(p.mModalChildOf(*w) == dw.get());
    CHECK(!w->win.canBecomeKeyWindow && dw->win.canBecomeKeyWindow);
    save(snapshot(dw->win), "window-dialog");

    // --- drop-down list
    HostWindowDesc pd;
    pd.owner = dlg;
    pd.popup = true;
    pd.frame = {kFar + 80, 300, kFar + 200, 390};
    HostWin pop = p.createWindow(pd, pattern(120, 90, scale));
    p.showWindow(pop, true, false, false, false);
    p.present(pop, {0, 0, 120, 90});
    spin(40);
    MacWinRef pw = p.find(pop);
    CHECK(!pw->win.canBecomeKeyWindow && pw->win.parentWindow == dw->win);
    CHECK(pw->view.layer.cornerRadius > 0 && !pw->win.opaque);
    CHECK(p.mGuestFrame(*pw) == pd.frame);
    save(snapshot(pw->win), "window-popup");
    p.destroyWindow(pop);
    p.destroyWindow(dlg);
    p.enable(id, true);
    spin(20);
    CHECK(!p.find(dlg) && dw->win == nil && w->win.childWindows.count == 0);
    p.destroyWindow(id);
    spin(150);
    CHECK(p.allWindows().empty());
}

void testMenus() {
    MacPlatform& p = *g_mac;
    HostWindowDesc d = mainDesc(400, 200);
    HostWin id = p.createWindow(d, pattern(400, 200, p.scale()));
    bool paste = false;
    g_tap->menu = [&](HMENU16) { return sampleMenu(paste); };
    p.setMenu(id, sampleMenu(false));
    p.showWindow(id, true, true, false, false);
    spin(20);
    std::string s = MenuBar::get().describe();
    FILE* f = fopen((dir + "/menus.txt").c_str(), "w");
    if (f) { fputs(s.c_str(), f); fclose(f); }
    auto has = [&](const char* t) { return s.find(t) != std::string::npos; };
    CHECK(has("Save  [cmd-S]"));
    CHECK(has("New  [cmd-N]"));
    CHECK(has("Open…  [cmd-O]"));
    CHECK(has("Undo  [cmd-Z]"));
    CHECK(has("Cut  [cmd-X]"));
    CHECK(has("Copy  [cmd-C]"));
    CHECK(has("Paste  [cmd-V] (disabled)"));
    CHECK(has("Delete  [del]"));
    CHECK(has("Find Next  [F3]"));
    CHECK(has("Word Wrap *"));
    CHECK(has("Exit  [opt-F4]"));
    CHECK(has("Quit Self Test  [cmd-Q]"));
    CHECK(has("Minimize  [cmd-M]"));
    size_t win = s.find("\nWindow\n"), help = s.find("\nHelp\n");
    CHECK(win != std::string::npos && help != std::string::npos && win < help);

    // A shortcut refreshes the menu first: Paste became available in the meantime.
    MacWinRef w = p.find(id);
    paste = true;
    g_events.clear();
    auto shortcut = [&](NSString* c, u16 code, NSEventModifierFlags f) {
        g_events.clear();
        BOOL used = [NSApp.mainMenu performKeyEquivalent:keyEvent(NSEventTypeKeyDown, w->win, c, c, code, f)];
        return std::pair(bool(used), take({InputEvent::MenuCommand}));
    };
    auto [used, cmds] = shortcut(@"v", 9, NSEventModifierFlagCommand);
    CHECK(used && cmds.size() == 1 && cmds[0].id == 13 && cmds[0].hmenu == 0x12 && cmds[0].win == id);
    paste = false;                           // greyed again: the key is used up, but no command is sent
    std::tie(used, cmds) = shortcut(@"v", 9, NSEventModifierFlagCommand);
    CHECK(used && cmds.empty());
    paste = true;
    std::tie(used, cmds) = shortcut(@"s", 1, NSEventModifierFlagCommand);
    CHECK(used && cmds.size() == 1 && cmds[0].id == 3 && cmds[0].hmenu == 0x11);
    std::tie(used, cmds) = shortcut(@"k", 40, NSEventModifierFlagCommand);
    CHECK(!used && cmds.empty());            // free for the program as Ctrl+K
    // Choosing an item with the mouse
    NSMenu* edit = [NSApp.mainMenu itemWithTitle:@"Edit"].submenu;
    CHECK(edit != nil);
    [edit.delegate menuNeedsUpdate:edit];
    NSMenuItem* pasteItem = [edit itemWithTag:13];
    CHECK(pasteItem.enabled);
    g_events.clear();
    [NSApp sendAction:pasteItem.action to:pasteItem.target from:pasteItem];
    auto c = take({InputEvent::MenuCommand});
    CHECK(c.size() == 1 && c[0].id == 13 && c[0].win == id);

    // A dialog without a menu shows its owner's, greyed out.
    HostWindowDesc dd;
    dd.owner = id;
    dd.frame = {kFar, 260, kFar + 200, 400};
    dd.title = "Dialog";
    dd.hasCaption = dd.dialog = true;
    HostWin dlg = p.createWindow(dd, pattern(200, 140 - p.captionHeight(), p.scale()));
    p.enable(id, false);
    p.showWindow(dlg, true, true, false, false);
    spin(20);
    s = MenuBar::get().describe();
    CHECK(s.find("Save  [cmd-S] (disabled)") != std::string::npos);
    p.destroyWindow(dlg);
    p.destroyWindow(id);
    spin(150);
}

void testInput() {
    MacPlatform& p = *g_mac;
    HostWindowDesc d = mainDesc(400, 200);
    HostWin id = p.createWindow(d, pattern(400, 200, p.scale()));
    p.showWindow(id, true, true, false, false);
    spin(20);
    MacWinRef w = p.find(id);
    MWContentView* v = w->view;
    g_events.clear();

    auto mouse = [&](NSEventType t, int x, int y, NSEventModifierFlags f = 0, int clicks = 1) {
        return [NSEvent mouseEventWithType:t location:NSMakePoint(x, 200 - y) modifierFlags:f timestamp:0 windowNumber:w->win.windowNumber context:nil
                               eventNumber:0 clickCount:clicks pressure:1];
    };
    [v mouseDown:mouse(NSEventTypeLeftMouseDown, 10, 20)];
    [v mouseUp:mouse(NSEventTypeLeftMouseUp, 10, 20)];
    auto e = take({InputEvent::MouseDown, InputEvent::MouseUp});
    CHECK(e.size() == 2 && e[0].button == 0 && e[0].x == kFar + 10 && e[0].y == 200 + p.captionHeight() + 20);
    [v mouseDown:mouse(NSEventTypeLeftMouseDown, 10, 20, NSEventModifierFlagControl)];
    [v mouseUp:mouse(NSEventTypeLeftMouseUp, 10, 20)];
    e = take({InputEvent::MouseDown, InputEvent::MouseUp});
    CHECK(e.size() == 2 && e[0].button == 1 && e[1].button == 1 && !e[0].ctrl);
    [v mouseDown:mouse(NSEventTypeLeftMouseDown, 10, 20, NSEventModifierFlagCommand, 2)];
    [v mouseUp:mouse(NSEventTypeLeftMouseUp, 10, 20)];
    e = take({InputEvent::MouseDown});
    CHECK(e.size() == 1 && e[0].ctrl && e[0].clicks == 2);

    auto down = [&](NSString* c, NSString* bare, u16 code, NSEventModifierFlags f = 0) {
        [v keyDown:keyEvent(NSEventTypeKeyDown, w->win, c, bare, code, f)];
        [v keyUp:keyEvent(NSEventTypeKeyUp, w->win, c, bare, code, f)];
        return take({InputEvent::KeyDown, InputEvent::KeyUp});
    };
    e = down(@"\r", @"\r", 0x24);
    CHECK(e.size() == 2 && e[0].vk == 0x0D && e[0].scan == 0x1C && e[0].chars == "\r" && e[1].type == InputEvent::KeyUp);
    NSString* left = [NSString stringWithFormat:@"%C", unichar(NSLeftArrowFunctionKey)];
    e = down(left, left, 0x7B, NSEventModifierFlagFunction | NSEventModifierFlagNumericPad);
    CHECK(e.size() == 2 && e[0].vk == 0x25 && e[0].extended && e[0].chars.empty());
    NSString* f3 = [NSString stringWithFormat:@"%C", unichar(NSF3FunctionKey)];
    e = down(f3, f3, 0x63, NSEventModifierFlagFunction);
    CHECK(e.size() == 2 && e[0].vk == 0x72 && e[0].chars.empty());
    e = down(@"a", @"a", 0x00);
    CHECK(e.size() == 2 && e[0].scan == 0x1E && e[0].chars == "a");
    // Ctrl+C: modifier first, control character, no accelerator taken by the menu
    e = down(@"\x03", @"c", 0x08, NSEventModifierFlagControl);
    CHECK(e.size() == 3 && e[0].vk == 0x11 && e[1].vk == 'C' && e[1].ctrl && e[1].chars == "\x03");
    // Cmd+C that no menu wants arrives as Ctrl+C
    [v flagsChanged:keyEvent(NSEventTypeFlagsChanged, w->win, @"", @"", 0x3B, 0)];
    g_events.clear();
    [v handleKey:keyEvent(NSEventTypeKeyDown, w->win, @"c", @"c", 0x08, NSEventModifierFlagCommand) down:YES asControl:YES];
    [v handleKey:keyEvent(NSEventTypeKeyUp, w->win, @"c", @"c", 0x08, NSEventModifierFlagCommand) down:NO asControl:YES];
    [v flagsChanged:keyEvent(NSEventTypeFlagsChanged, w->win, @"", @"", 0x37, 0)];
    e = take({InputEvent::KeyDown, InputEvent::KeyUp});
    CHECK(e.size() == 4 && e[0].vk == 0x11 && e[1].vk == 'C' && e[1].ctrl && e[1].chars == "\x03" && e[3].vk == 0x11 && e[3].type == InputEvent::KeyUp);
    CHECK(!p.keyDown(0x11) && !p.keyDown('C'));
    // Text input client: an accent composed elsewhere, and characters from the palette
    [v insertText:@"é…" replacementRange:NSMakeRange(NSNotFound, 0)];
    e = take({InputEvent::Char});
    CHECK(e.size() == 1 && e[0].chars == "\xE9\x85");
    // Shift released where this window could not see it: the click must not extend a selection
    [v flagsChanged:keyEvent(NSEventTypeFlagsChanged, w->win, @"", @"", 0x38, NSEventModifierFlagShift)];
    g_events.clear();
    [v mouseDown:mouse(NSEventTypeLeftMouseDown, 10, 20)];
    [v mouseUp:mouse(NSEventTypeLeftMouseUp, 10, 20)];
    e = take({InputEvent::KeyUp, InputEvent::MouseDown});
    CHECK(e.size() == 2 && e[0].type == InputEvent::KeyUp && e[0].vk == 0x10 && e[1].type == InputEvent::MouseDown && !e[1].shift && !p.keyDown(0x10));
    // Shift held all along stays down
    [v flagsChanged:keyEvent(NSEventTypeFlagsChanged, w->win, @"", @"", 0x38, NSEventModifierFlagShift)];
    g_events.clear();
    [v mouseDown:mouse(NSEventTypeLeftMouseDown, 10, 20, NSEventModifierFlagShift)];
    [v mouseUp:mouse(NSEventTypeLeftMouseUp, 10, 20, NSEventModifierFlagShift)];
    e = take({InputEvent::KeyUp, InputEvent::MouseDown});
    CHECK(e.size() == 1 && e[0].shift && p.keyDown(0x10));
    [v flagsChanged:keyEvent(NSEventTypeFlagsChanged, w->win, @"", @"", 0x38, 0)];
    g_events.clear();
    // Wheel and trackpad: notches, points that add up to lines, and both ways of scrolling sideways
    auto scroll = [&](CGScrollEventUnit unit, int dy, int dx) {
        CGEventRef c = CGEventCreateScrollWheelEvent(nullptr, unit, 2, dy, dx);
        NSEvent* n = [NSEvent eventWithCGEvent:c];
        CFRelease(c);
        [v scrollWheel:n];
    };
    scroll(kCGScrollEventUnitLine, 2, 0);
    e = take({InputEvent::Wheel});
    CHECK(e.size() == 1 && e[0].delta > 0 && !e[0].shift);
    for (int i = 0; i < 8; ++i) scroll(kCGScrollEventUnitPixel, -5, 1);
    e = take({InputEvent::Wheel});
    CHECK(e.size() == 2 && e[0].delta == -1 && !e[0].shift);
    scroll(kCGScrollEventUnitPixel, 1, 40);
    e = take({InputEvent::Wheel});
    CHECK(e.size() == 1 && e[0].delta == 2 && e[0].shift);
    // Accent keys: nothing arrives before the letter does
    [v setMarkedText:@"´" selectedRange:NSMakeRange(1, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    CHECK(v.hasMarkedText && take({InputEvent::Char, InputEvent::KeyDown}).empty());
    [v insertText:@"é" replacementRange:NSMakeRange(NSNotFound, 0)];
    e = take({InputEvent::Char});
    CHECK(!v.hasMarkedText && e.size() == 1 && e[0].chars == "\xE9");
    // Return pressed here comes up in another window, over a dialog it opened
    {
        HostWin other = p.createWindow(d, pattern(400, 200, p.scale()));
        p.showWindow(other, true, false, false, false);
        spin(20);
        MWContentView* v2 = p.find(other)->view;
        g_events.clear();
        [v keyDown:keyEvent(NSEventTypeKeyDown, w->win, @"\r", @"\r", 0x24)];
        [v2 keyUp:keyEvent(NSEventTypeKeyUp, v2.window, @"\r", @"\r", 0x24)];
        e = take({InputEvent::KeyUp});
        CHECK(e.size() == 1 && e[0].vk == 0x0D && !p.keyDown(0x0D));
        p.destroyWindow(other);
        spin(20);
        g_events.clear();
    }
    // Disabled windows take no input
    p.enable(id, false);
    spin(5);
    g_events.clear();
    e = down(@"a", @"a", 0x00);
    CHECK(e.empty());

    CHECK(p.keyDown(1) == false);
    p.destroyWindow(id);
    spin(150);
}

void testPlacement() {
    const ScreenArea main{{0, 0, 1728, 1117}, {0, 33, 1728, 1040}}, right{{1728, 0, 4288, 1440}, {1728, 25, 4288, 1440}};
    const Rect inside{100, 100, 700, 500}, second{2000, 200, 4200, 1400}, high{100, 0, 700, 400}, below{200, 3000, 800, 3400};
    CHECK(reachable(inside, 32, true, {main}) == inside);
    CHECK(reachable(high, 32, true, {main}) == high.offset(0, 33));
    CHECK(reachable(second, 32, true, {main, right}) == second);
    // The second screen was unplugged: onto the first one, no larger than that
    const Rect r = reachable(second, 32, true, {main}), fixed = reachable(second, 32, false, {main});
    CHECK(r == (Rect{0, 33, 1728, 1040}));
    CHECK(fixed.w() == second.w() && fixed.h() == second.h() && fixed.left == 0 && fixed.top == 33);
    CHECK(reachable(below, 32, false, {main}) == (Rect{200, 640, 800, 1040}));
    CHECK(reachable({1700, 100, 2300, 500}, 32, false, {main}).right == 1728);         // only 28 points of the title show
    CHECK(reachable({1600, 100, 2200, 500}, 32, false, {main}).left == 1600);

    // Titles of small windows
    HostWindowDesc d = mainDesc(150, 80);
    d.title = "Minesweeper";
    d.maximizable = d.resizable = false;
    HostWin id = g_mac->createWindow(d, pattern(150, 80, g_mac->scale()));
    g_mac->showWindow(id, true, false, false, false);
    spin(20);
    MacWinRef w = g_mac->find(id);
    CHECK([w->win standardWindowButton:NSWindowZoomButton].hidden && w->smallTitle);
    NSTextField* label = (NSTextField*)w->smallTitle.view.subviews.firstObject;
    CHECK([label.stringValue isEqualToString:@"Minesweeper"] && label.intrinsicContentSize.width <= label.superview.frame.size.width);
    save(snapshot(w->win), "small-title");
    d.title = "Mine";
    g_mac->updateWindow(id, d, nullptr);
    spin(20);
    CHECK(!w->smallTitle && w->win.titleVisibility == NSWindowTitleVisible);
    g_mac->destroyWindow(id);
    spin(20);
}

void testFilePanels() {
    FileDialogReq r;
    r.title = "Open Picture";
    r.multi = r.mustExist = true;
    r.initialHostDir = std::filesystem::temp_directory_path().string();
    r.filters = {{"Pictures (*.BMP;*.PCX)", {"*.BMP", "*.PCX"}}, {"All Files (*.*)", {"*.*"}}};
    int shown = 0;
    g_desk.filePanel = [&](NSSavePanel* p) {
        ++shown;
        NSOpenPanel* o = [p isKindOfClass:NSOpenPanel.class] ? (NSOpenPanel*)p : nil;
        NSString* base = NSTemporaryDirectory();
        auto enabled = [&](NSString* n) { return !p.delegate || [p.delegate panel:p shouldEnableURL:[NSURL fileURLWithPath:[base stringByAppendingPathComponent:n]]]; };
        CHECK(o && o.allowsMultipleSelection && o.canChooseFiles && !o.canChooseDirectories);
        CHECK([p.message isEqualToString:@"Open Picture"] || [p.title isEqualToString:@"Open Picture"]);
        CHECK(p.accessoryView && o.accessoryViewDisclosed);
        CHECK(enabled(@"a.bmp") && enabled(@"B.PCX") && !enabled(@"c.txt"));
        g_desk.testFiles = {"/tmp/a.bmp", "/tmp/b.pcx"};
        return NSModalResponseOK;
    };
    CHECK(g_mac->fileDialog(r) && r.results.size() == 2);
    FileDialogReq s;
    s.save = s.promptOverwrite = true;
    s.initialName = "LETTER";
    s.defaultExt = "txt";
    s.filters = {{"Text Files (*.TXT)", {"*.TXT"}}};
    g_desk.filePanel = [&](NSSavePanel* p) {
        ++shown;
        CHECK(![p isKindOfClass:NSOpenPanel.class] && [p.nameFieldStringValue.lowercaseString isEqualToString:@"letter.txt"] && p.canCreateDirectories);
        return NSModalResponseCancel;
    };
    CHECK(g_mac->fileDialog(s) && s.results.empty() && shown == 2);
    g_desk.filePanel = nullptr;
}

}  // namespace
void selftest::checkUnseen(const std::string& when) {
    // The window server knows; AppKit calls some helper windows of its own visible that never reach the screen.
    NSArray* all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary* d in all) {
        if ([d[(id)kCGWindowOwnerPID] intValue] != getpid() || [d[(id)kCGWindowAlpha] doubleValue] == 0) continue;
        NSWindow* w = [NSApp windowWithWindowNumber:[d[(id)kCGWindowNumber] integerValue]];
        check(false, "window \"" + std::string(w.title.UTF8String ?: "") + "\" can be seen " + when);
    }
}
namespace {
// Title bars, alerts and panels are AppKit's, the rest of a window is ours: both must agree on light or dark.
void testAppearance(bool dark) {
    CHECK(theme::darkMode() == dark);
    HostWindowDesc d = mainDesc(300, 100);
    HostWin id = g_mac->createWindow(d, pattern(300, 100, g_mac->scale()));
    g_mac->showWindow(id, true, false, false, false);
    spin(20);
    auto isDark = [](NSAppearance* a) {
        return [[a bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua];
    };
    CHECK(isDark(NSApp.effectiveAppearance) == dark);
    CHECK(isDark(g_mac->find(id)->win.effectiveAppearance) == dark);
    std::vector<int> ids;
    CHECK(isDark(makeMessageAlert({0, "Self Test", "Text", 0x30}, "", ids).window.effectiveAppearance) == dark);
    g_mac->destroyWindow(id);
    spin(20);
}

void testPanels() {
    struct { const char* name; MessageBoxReq r; std::vector<int> ids; } boxes[] = {
        {"alert-save", {0, "Self Test", "LETTER.TXT has unsaved changes.\n\nSave them now?", 0x33}, {6, 7, 2}},
        {"alert-stop", {0, "Self Test", "This drawing is too large for the printer. Choose a smaller size or another sheet of paper, or print it in several parts.", 0x10}, {1}},
        {"alert-title", {0, "Printer Error", "The printer is out of paper.", 0x15}, {4, 2}},
        {"alert-default2", {0, "Self Test", "Delete file?", 0x124}, {7, 6}},
    };
    for (auto& b : boxes) {
        std::vector<int> ids;
        NSAlert* a = makeMessageAlert(b.r, "", ids);
        check(ids == b.ids, b.name);
        [a layout];
        a.window.alphaValue = 0;
        save(snapshot(a.window), b.name);
    }
    int shown = 0;
    g_desk.alert = [&](NSAlert* a) {
        ++shown;
        [a layout];
        save(snapshot(a.window), "crash");
        return NSModalResponse(NSAlertFirstButtonReturn);
    };
    g_mac->appCrashed("Notepad", "General protection fault in module NOTEPAD.EXE at 0001:1234\n\nAX=0000 BX=0001 CX=0002 DX=0003");
    CHECK(shown == 1);
    g_desk.alert = nullptr;
    FontDialogReq fr;
    fr.face = "Helvetica";
    fr.pointSize = 14;
    fr.bold = true;
    id keep = nil;
    NSWindow* fw = makeFontWindow(fr, &keep);
    save(snapshot(fw), "font-dialog");
    save(snapshot(settingsWindow()), "settings");
}

// A pop-up menu that programs close, and one that is open when another program wants to show a message.
void testPopups() {
    auto m = std::make_shared<MenuModel>();
    m->hmenu = 4;
    m->items.resize(1);
    m->items[0].text = "Item";
    std::atomic<bool> open{false};
    bool closed = false, under = false;
    int alerts = 0;
    g_desk.popup = [&](NSMenu*) -> u16 {
        open = true;
        closed = mainexecDrainUntil(std::chrono::steady_clock::now() + std::chrono::seconds(2), [] { return g_desk.popupClosed.load(); });
        open = false;
        return 0;
    };
    g_desk.alert = [&](NSAlert*) { ++alerts; under |= open; return NSAlertFirstButtonReturn; };
    auto untilAllEnded = [] { mainexecDrainUntil(std::chrono::steady_clock::now() + std::chrono::seconds(5), [] { return !sched::anyAlive(); }); };
    for (int how = 0; how < 3; ++how) {
        closed = false;
        g_mac->closeMenu(m);                             // too early: not this time
        Task* t = sched::create([&, how](Task&) {
            const sched::Serve serve = [&](std::optional<sched::Clock::time_point>&) {
                if (how == 0) g_mac->closeMenu(m);       // before it is on the screen
                if (how == 1 && !open) sched::wait(sched::Clock::now() + std::chrono::milliseconds(1));
                if (how == 1 && open) g_mac->closeMenu(m);
                return how == 1 && !open;
            };
            g_mac->trackPopup(0, m, 10, 10, true, serve);
        });
        if (how == 2) sched::terminate(t);
        untilAllEnded();
        CHECK(!sched::anyAlive() && !open);
        CHECK(closed || how == 2);
        g_mac->closeMenu(m);                             // too late
    }
    closed = false;
    sched::create([&](Task&) { g_mac->trackPopup(0, m, 10, 10, true, [](std::optional<sched::Clock::time_point>&) { return false; }); });
    sched::create([&](Task&) {
        while (!open) sched::wait(sched::Clock::now() + std::chrono::milliseconds(1));
        MessageBoxReq r{0, "Self Test", "Text", 0};
        g_mac->messageBox(r);
        CHECK(r.result == 1);
    });
    untilAllEnded();
    CHECK(!sched::anyAlive());
    CHECK(closed && alerts == 1 && !under);
    g_desk.popup = nullptr;
    g_desk.alert = nullptr;
}

void testIcons() {
    // A 32x32 test icon: framed page with lines, transparent outside.
    HostImage i;
    i.w = i.h = 32;
    i.px.assign(32 * 32, 0);
    auto set = [&](int x, int y, u32 c) { i.px[size_t(y * 32 + x)] = 0xFF000000 | c; };
    for (int y = 2; y < 30; ++y) for (int x = 6; x < 27; ++x) set(x, y, x == 6 || x == 26 || y == 2 || y == 29 ? 0 : 0xFFFFFF);
    for (int y = 6; y < 27; y += 3) for (int x = 9; x < 24; ++x) set(x, y, y == 6 ? 0x000080 : 0x808080);
    for (int px : {512, 128, 64, 32, 16}) {
        CGImageRef t = imaging::createAppTile(i, px);
        CHECK(int(CGImageGetWidth(t)) == px);
        saveImage(t, "icon-" + std::to_string(px));
        CGImageRelease(t);
    }
    CGImageRef none = imaging::createAppTile({}, 128);
    saveImage(none, "icon-none");
    CGImageRelease(none);
    CHECK(imaging::writeIcns(i, dir + "/test.icns"));
    NSImage* back = [[NSImage alloc] initWithContentsOfFile:ns(dir + "/test.icns")];
    CHECK(back != nil && back.representations.count >= 8);

    // Cursors side by side
    NSImage* strip = [NSImage imageWithSize:NSMakeSize(13 * 40, 40) flipped:NO drawingHandler:^BOOL(NSRect r) {
        [NSColor.lightGrayColor setFill];
        NSRectFill(r);
        for (int s = 0; s <= int(CursorShape::Hand); ++s) {
            HostCursor c;
            c.shape = CursorShape(s);
            NSCursor* n = cursorFor(c);
            [n.image drawAtPoint:NSMakePoint(s * 40 + 6, 6) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1];
        }
        return YES;
    }];
    NSRect rr = NSMakeRect(0, 0, 13 * 40, 40);
    saveImage([strip CGImageForProposedRect:&rr context:nil hints:@{NSImageHintCTM : [NSAffineTransform transform]}], "cursors");
    HostCursor custom;
    custom.shape = CursorShape::Icon;
    custom.image = i;
    custom.hotX = 5;
    custom.hotY = 7;
    NSCursor* n = cursorFor(custom);
    CHECK(n.image.size.width == 32 && n.hotSpot.x == 5 && n.hotSpot.y == 7);
}

void testClipboardImage() {
    HostImage i;
    i.w = 3;
    i.h = 2;
    i.px = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF, 0xFF000000, 0xFF808080};
    CGImageRef cg = imaging::createCGImage(i);
    HostImage b = imaging::fromCGImage(cg, 3, 2);
    CGImageRelease(cg);
    CHECK(b.px == i.px);
}
}  // namespace

// ---- a real program in the invisible app ------------------------------------------------------------
namespace {
std::atomic<bool> g_guestDone{false};

bool waitFor(int ms, const std::function<bool()>& cond) {        // polls on the main thread, sleeps on this one
    for (auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);;) {
        bool ok = false;
        mainexec::run([&] { ok = cond(); });
        if (ok || std::chrono::steady_clock::now() > end) return ok;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
MacWin* mainGuestWindow() {
    for (const MacWinRef& w : g_mac->allWindows())
        if (w->win && !w->destroyed && w->wantVisible && !w->desc.owner && (w->desc.hasCaption || w->desc.frame.w() > 200) && !w->view.needsFirstPaint) return w.get();
    return nullptr;
}
bool uniform(const Surface& s) {
    for (u32 p : s.px) if ((p ^ s.px[0]) & 0xFFFFFF) return false;
    return true;
}

void guestScript() {
    using namespace std::chrono_literals;
    bool up = waitFor(15000, [] { return mainGuestWindow() != nullptr || !sched::anyAlive(); });
    if (up && !sched::anyAlive()) { printf("the program ended by itself without a window\n"); return; }
    bool icon = false;
    mainexec::run([&] {
        check(up, "the program shows a painted window");
        MacWin* w = mainGuestWindow();
        icon = w && w->minimized;
        if (icon) printf("guest window \"%s\" is minimized\n", w->win.title.UTF8String);
    });
    if (up && icon) {
        mainexec::run([] { g_mac->mQuitRequested(); });
    } else if (up) {
        std::this_thread::sleep_for(600ms);
        mainexec::run([] {
            MacWin* w = mainGuestWindow();
            if (!w) return check(false, "window still there");
            CHECK(w->win.alphaValue == 0);
            checkUnseen("after the start");
            { std::lock_guard<std::mutex> lk(w->surface->mu); if (uniform(*w->surface)) printf("note: the window is empty\n"); }
            save(snapshot(w->win), "guest-start");
            printf("guest window \"%s\" %gx%g\n", w->win.title.UTF8String, w->view.bounds.size.width, w->view.bounds.size.height);
            // Open every menu the way AppKit does; the program answers WM_INITMENU while the main thread waits.
            auto t0 = std::chrono::steady_clock::now();
            int menus = 0;
            for (NSMenuItem* i in [NSApp.mainMenu.itemArray copy])
                if (i.submenu.delegate && [i.submenu.delegate respondsToSelector:@selector(menuNeedsUpdate:)]) { [i.submenu.delegate menuNeedsUpdate:i.submenu]; ++menus; }
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            printf("%d menus asked in %d ms\n", menus, int(ms));
            check(ms < 100 * (menus + 1), "menus answer quickly");
            if (FILE* f = fopen((dir + "/guest-menus.txt").c_str(), "w")) { fputs(MenuBar::get().describe().c_str(), f); fclose(f); }
            [NSNotificationCenter.defaultCenter postNotificationName:NSMenuDidEndTrackingNotification object:NSApp.mainMenu];
            struct { NSString* c; u16 code; } keys[] = {{@"1", 0x12}, {@"2", 0x13}, {@"a", 0x00}, {@"b", 0x0B}};
            for (auto& k : keys) {
                [w->view keyDown:keyEvent(NSEventTypeKeyDown, w->win, k.c, k.c, k.code)];
                [w->view keyUp:keyEvent(NSEventTypeKeyUp, w->win, k.c, k.c, k.code)];
            }
        });
        std::this_thread::sleep_for(500ms);
        bool canResize = false;
        mainexec::run([&] {
            MacWin* w = mainGuestWindow();
            if (!w) return;
            save(snapshot(w->win), "guest-typed");
            if (!w->desc.resizable) return;
            canResize = true;
            NSRect f = w->win.frame;
            f.size.width += 70;
            f.size.height -= 50;
            f.origin.y += 50;
            [w->win setFrame:f display:NO];
        });
        if (canResize) {
            bool same = waitFor(3000, [] {
                MacWin* w = mainGuestWindow();
                return w && w->surface && w->surface->w == int(w->view.bounds.size.width) && w->surface->h == int(w->view.bounds.size.height);
            });
            std::this_thread::sleep_for(300ms);
            mainexec::run([&] {
                check(same, "the program follows a resize");
                if (MacWin* w = mainGuestWindow()) save(snapshot(w->win), "guest-resized");
            });
        }
        // A document from the Finder while the program is running: dropped on it, or a second instance.
        std::string file = std::filesystem::absolute(dir).string() + "/From the Finder.txt";
        std::ofstream(file) << "Opened later.\r\n";
        mainexec::run([&] { [NSApp.delegate application:NSApp openURLs:@[ [NSURL fileURLWithPath:ns(file)] ]]; });
        std::this_thread::sleep_for(1500ms);
        mainexec::run([] {
            for (const MacWinRef& w : g_mac->allWindows())
                if (w->win && w->wantVisible && w->desc.hasCaption) {
                    printf("after opening a document: \"%s\"%s\n", w->win.title.UTF8String, w->win.representedURL ? " with proxy icon" : "");
                    save(snapshot(w->win), "guest-opened-" + std::to_string(w->id));
                }
        });
        mainexec::run([] { g_mac->mQuitRequested(); });
    }
    for (int i = 0; i < 100 && !g_guestDone; ++i) std::this_thread::sleep_for(100ms);
    if (g_guestDone) return;
    // A dialog of the program's own is an answer as well.
    std::string open;
    mainexec::run([&] {
        for (const MacWinRef& w : g_mac->allWindows())
            if (w->wantVisible && w->desc.dialog && w.get() != mainGuestWindow()) { open = w->desc.title; save(snapshot(w->win), "guest-quit-dialog"); }
    });
    if (!open.empty()) {
        printf("the program asks in a dialog \"%s\" before it quits\n%d checks, %d failed; pictures in %s\n", open.c_str(), checks, failed, dir.c_str());
        fflush(stdout);
        _exit(failed ? 1 : 0);
    }
    printf("FAIL the program did not end after Quit\n");
    fflush(stdout);
    _exit(1);
}
}  // namespace

void macapp::watchGuest(const std::string& to, const std::string& script) {
    dir = to;
    if (!script.empty()) { runScript(script); return; }
    g_desk.alert = [](NSAlert* a) {
        // "No" where the program offers it, so that nothing is saved; otherwise the first button.
        [a layout];
        save(snapshot(a.window), "guest-alert");
        printf("alert \"%s\"\n", a.messageText.UTF8String);
        for (NSUInteger i = 0; i < a.buttons.count; ++i) if ([a.buttons[i].title isEqualToString:@"No"]) return NSModalResponse(NSAlertFirstButtonReturn + NSInteger(i));
        return NSModalResponse(NSAlertFirstButtonReturn);
    };
    std::thread(guestScript).detach();
}
int macapp::guestFailures(int exitCode) {
    g_guestDone = true;
    scriptEnded(exitCode);
    printf("%d checks, %d failed; pictures in %s\n", checks, failed, dir.c_str());
    return failed;
}

int macapp::selfTest(const std::string& to, bool dark) {
    dir = to;
    TestTap tap;
    tap.event = [](InputEvent& e) { g_events.push_back(e); };
    tap.menu = [](HMENU16) { return std::shared_ptr<MenuModel>(); };
    g_tap = &tap;
    [NSApp finishLaunching];
    spin(50);
    testWindows();
    testMenus();
    testInput();
    testAppearance(dark);
    testPlacement();
    testFilePanels();
    testPanels();
    testPopups();
    testIcons();
    testClipboardImage();
    g_tap = nullptr;
    printf("%d checks, %d failed; pictures in %s\n", checks, failed, dir.c_str());
    return failed;
}
