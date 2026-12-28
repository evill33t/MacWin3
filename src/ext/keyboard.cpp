// KEYBOARD.DRV: character set conversion and the static side of the keyboard (names, scan codes, layouts).
// Key events themselves come from the platform and are handled by USER.
#include <array>

#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "ext/keylayout.h"
#include "kernel/hostinfo.h"
#include "platform/keymap.h"
#include "platform/platform.h"

namespace {
enum : u8 { VK_BACK_ = 0x08, VK_TAB_ = 0x09, VK_RETURN_ = 0x0D, VK_SHIFT_ = 0x10, VK_CONTROL_ = 0x11, VK_MENU_ = 0x12,
            VK_CAPITAL_ = 0x14, VK_ESCAPE_ = 0x1B, VK_NUMPAD0_ = 0x60, VK_NUMLOCK_ = 0x90 };

// Set 1 scan code -> virtual key of a US keyboard. Keypad positions give the keypad keys.
constexpr size_t kScans = 0x59;
constexpr std::array<u8, kScans> kScanVk = {
    0,    0x1B, '1',  '2',  '3',  '4',  '5',  '6',  '7',  '8',  '9',  '0',  0xBD, 0xBB, 0x08, 0x09,
    'Q',  'W',  'E',  'R',  'T',  'Y',  'U',  'I',  'O',  'P',  0xDB, 0xDD, 0x0D, 0x11, 'A',  'S',
    'D',  'F',  'G',  'H',  'J',  'K',  'L',  0xBA, 0xDE, 0xC0, 0x10, 0xDC, 'Z',  'X',  'C',  'V',
    'B',  'N',  'M',  0xBC, 0xBE, 0xBF, 0x10, 0x6A, 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x24, 0x26, 0x21, 0x6D, 0x25, 0x0C, 0x27, 0x6B, 0x23,
    0x28, 0x22, 0x2D, 0x2E, 0x2C, 0,    0xE2, 0x7A, 0x7B};

// ---- layout --------------------------------------------------------------------------------------
// What each virtual key types, in cp1252: plain, Shift, Ctrl+Alt, Shift+Ctrl+Alt.
struct Layout {
    struct Key { u8 ch[4] = {}; bool dead[4] = {}; u8 scan = 0; };
    std::array<Key, 256> vk{};
    std::array<u8, kScans> scanVk = kScanVk;             // differs where letters trade places (QWERTZ, AZERTY)
};

Layout usLayout() {
    Layout l;
    for (int c = 0x20; c < 0x7F; c++) {
        keymap::Typed t = keymap::forChar(u8(c));
        if (t.key.vk && !t.ctrl) l.vk[t.key.vk].ch[t.shift ? 1 : 0] = u8(c);
    }
    l.vk[' '].ch[1] = ' ';
    return l;
}
void addScanCodes(Layout& l) {
    for (size_t s = kScans; --s > 0;) if (l.scanVk[s]) l.vk[l.scanVk[s]].scan = u8(s);   // lowest wins: left Shift
    for (int n = 0; n < 10; n++) {                                                  // keypad digits
        static constexpr u8 kPad[10] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49};
        Layout::Key& k = l.vk[size_t(VK_NUMPAD0_ + n)];
        k.scan = kPad[n];
        k.ch[0] = u8('0' + n);
    }
    struct Pad { u8 vk, scan; char ch; };
    for (Pad p : {Pad{0x6A, 0x37, '*'}, {0x6B, 0x4E, '+'}, {0x6D, 0x4A, '-'}, {0x6E, 0x53, '.'}, {0x6F, 0x35, '/'}}) {
        l.vk[p.vk].scan = p.scan;
        l.vk[p.vk].ch[0] = l.vk[p.vk].ch[1] = u8(p.ch);
    }
    struct Ctl { u8 vk, ch; };
    for (Ctl c : {Ctl{VK_BACK_, 8}, {VK_TAB_, 9}, {VK_RETURN_, 13}, {VK_ESCAPE_, 27}, {0x03, 3}}) l.vk[c.vk].ch[0] = l.vk[c.vk].ch[1] = c.ch;
    l.vk[0x03].scan = 0x46;
}
u8 toAnsi(u16 utf16) {
    if (utf16 < 0x20 || utf16 == 0x7F) return 0;
    std::string u;
    if (utf16 < 0x80) u = char(utf16);
    else if (utf16 < 0x800) u = {char(0xC0 | utf16 >> 6), char(0x80 | (utf16 & 63))};
    else u = {char(0xE0 | utf16 >> 12), char(0x80 | (utf16 >> 6 & 63)), char(0x80 | (utf16 & 63))};
    std::string a = text::fromUtf8(u);
    return a.size() != 1 || (a[0] == '?' && utf16 != '?') ? 0 : u8(a[0]);
}
bool macLayout(Layout& l) {
    if (std::string_view(platform().name()) != "mac") return false;
    static keylayout::KeyChars raw[128];
    bool ok = false;
    mainexec::run([&] { ok = keylayout::read(raw); });
    if (!ok) return false;
    int letters = 0;
    for (int code = 0; code < 128; code++) {
        const keylayout::KeyChars& k = raw[code];
        keymap::Key key = keymap::fromMac(u16(code), k.ch[0]);
        bool typing = key.vk == 0x20 || (key.vk >= '0' && key.vk <= 'Z') || key.vk >= 0xBA;
        if (!typing || l.vk[key.vk].ch[0]) continue;
        for (int m = 0; m < 4; m++) {
            l.vk[key.vk].ch[m] = toAnsi(k.ch[m]);
            l.vk[key.vk].dead[m] = k.dead[m] && l.vk[key.vk].ch[m];
        }
        if (key.scan < kScans) l.scanVk[key.scan] = key.vk;
        if (key.vk >= 'A' && key.vk <= 'Z' && l.vk[key.vk].ch[0]) letters++;
    }
    return letters >= 20;        // Cyrillic, Greek ... layouts: programs still expect Latin letters
}
const Layout& layout() {
    static Layout l;
    static u32 readAt = 0;
    u32 now = sched::ticks();
    if (!readAt || now - readAt > 3000) {   // the user may switch layouts at any time
        Layout n;
        if (!macLayout(n)) n = usLayout();
        addScanCodes(n);
        l = n;
        readAt = now | 1;
    }
    return l;
}
// Virtual key in the low byte, Shift/Ctrl/Alt in the high byte; 0xFFFF when the layout has no such key.
u16 keyFor(u8 ch) {
    const Layout& l = layout();
    static constexpr u8 kState[4] = {0, 1, 6, 7};
    for (int m = 0; m < 4; m++)
        for (int v = 1; v < 256; v++)
            if (l.vk[size_t(v)].ch[m] == ch && ch && v != 3 && !(v >= VK_NUMPAD0_ && v <= 0x6F)) return u16(v | kState[m] << 8);
    if (ch >= 1 && ch < 0x20) {
        for (int v = 1; v < 256; v++) if (keymap::controlChar(u8(v)) == ch) return u16(v | 2 << 8);
    }
    return 0xFFFF;
}

// ---- character sets ------------------------------------------------------------------------------
s16 convertStr(FarPtr src, FarPtr dst, std::string (*conv)(std::string_view)) {
    if (src.sel() && dst.sel() && mem::valid(src) && mem::valid(dst)) {
        std::string s = conv(mem::str(src));
        mem::ptr(dst, u32(s.size() + 1));
        mem::putStr(dst, s, s.size() + 1);
    }
    return -1;
}
void convertBuf(FarPtr src, FarPtr dst, u16 count, std::string (*conv)(std::string_view)) {
    u32 n = count ? count : 0x10000;                     // 0 means 64K, as in the driver
    if (!src.sel() || !dst.sel()) return;
    std::string in(reinterpret_cast<const char*>(mem::ptr(src, n)), n);
    std::string out = conv(in);
    if (out.size() == n) std::memcpy(mem::ptr(dst, n), out.data(), n);
}
s16 AnsiToOem(FarPtr src, FarPtr dst) { return convertStr(src, dst, text::ansiToOem); }
s16 OemToAnsi(FarPtr src, FarPtr dst) { return convertStr(src, dst, text::oemToAnsi); }
void AnsiToOemBuff(FarPtr src, FarPtr dst, u16 n) { convertBuf(src, dst, n, text::ansiToOem); }
void OemToAnsiBuff(FarPtr src, FarPtr dst, u16 n) { convertBuf(src, dst, n, text::oemToAnsi); }

// ---- keys ----------------------------------------------------------------------------------------
u16 VkKeyScan(u16 ch) { return keyFor(u8(ch)); }
u32 OemKeyScan(u16 oem) {
    std::string a = text::oemToAnsi(std::string(1, char(oem)));
    u16 k = a.empty() ? 0xFFFF : keyFor(u8(a[0]));
    u8 scan = k == 0xFFFF ? 0 : layout().vk[k & 0xFF].scan;
    return scan ? make32(scan, k >> 8) : ~0u;
}
u16 MapVirtualKey(u16 code, u16 type) {
    const Layout& l = layout();
    switch (type) {
    case 0: return code < 256 ? l.vk[code].scan : 0;
    case 1: return code < kScans ? l.scanVk[code] : 0;
    case 2: {
        if (code > 255) return 0;
        const Layout::Key& k = l.vk[code];
        return u16(text::upper(k.ch[0]) | (k.dead[0] ? 0x8000 : 0));
    }
    default: return 0;
    }
}

std::string keyName(u8 scan, bool extended, bool sideless) {
    struct Name { u8 scan; const char* plain; const char* ext; };
    static constexpr Name kNames[] = {
        {0x01, "Esc", nullptr}, {0x0E, "Backspace", nullptr}, {0x0F, "Tab", nullptr}, {0x1C, "Enter", "Num Enter"},
        {0x1D, "Ctrl", "Right Ctrl"}, {0x2A, "Shift", nullptr}, {0x35, nullptr, "Num /"}, {0x36, "Right Shift", nullptr},
        {0x37, "Num *", "Prnt Scrn"}, {0x38, "Alt", "Right Alt"}, {0x39, "Space", nullptr}, {0x3A, "Caps Lock", nullptr},
        {0x45, "Pause", "Num Lock"}, {0x46, "Scroll Lock", "Break"}, {0x47, "Num 7", "Home"}, {0x48, "Num 8", "Up"},
        {0x49, "Num 9", "Page Up"}, {0x4A, "Num -", nullptr}, {0x4B, "Num 4", "Left"}, {0x4C, "Num 5", nullptr},
        {0x4D, "Num 6", "Right"}, {0x4E, "Num +", nullptr}, {0x4F, "Num 1", "End"}, {0x50, "Num 2", "Down"},
        {0x51, "Num 3", "Page Down"}, {0x52, "Num 0", "Insert"}, {0x53, "Num Del", "Delete"}, {0x54, "Sys Req", nullptr},
        {0x57, "F11", nullptr}, {0x58, "F12", nullptr}};
    if (sideless) {
        if (scan == 0x36) scan = 0x2A;
        if (scan == 0x1D || scan == 0x38) extended = false;
    }
    if (scan >= 0x3B && scan <= 0x44) return "F" + std::to_string(scan - 0x3A);
    for (const Name& n : kNames)
        if (n.scan == scan) { const char* s = extended && n.ext ? n.ext : n.plain; if (s) return s; }
    u8 vk = scan < kScans ? layout().scanVk[scan] : 0;
    u8 ch = vk ? text::upper(layout().vk[vk].ch[0]) : 0;
    return ch > 0x20 ? std::string(1, char(ch)) : std::string();
}
s16 GetKeyNameText(u32 lParam, FarPtr buf, s16 size) {
    if (size <= 0) return 0;
    return s16(mem::putStr(buf, keyName(u8(lParam >> 16 & 0x7F), lParam >> 24 & 1, lParam >> 25 & 1), size_t(size)));
}

// The key state comes from the caller. Returns the number of characters, or -1 for a dead key.
s16 ToAscii(u16 vkArg, u16 scan, FarPtr state, FarPtr out, u16 flags) {
    static u8 pending = 0;
    static constexpr struct { u8 accent; const char* mark; } kAccents[] = {
        {'`', "\xCC\x80"}, {0xB4, "\xCC\x81"}, {'\'', "\xCC\x81"}, {'^', "\xCC\x82"}, {'~', "\xCC\x83"}, {0xA8, "\xCC\x88"},
        {'"', "\xCC\x88"}, {0xB0, "\xCC\x8A"}, {0xB8, "\xCC\xA7"}};
    u8 vk = u8(vkArg);
    if ((scan & 0x8000) || !vk) return 0;                // key released
    const u8* ks = mem::ptr(state, 256);
    bool shift = ks[VK_SHIFT_] & 0x80, ctrl = ks[VK_CONTROL_] & 0x80, alt = ks[VK_MENU_] & 0x80, caps = ks[VK_CAPITAL_] & 1;
    // Without NumLock the keypad moves the cursor; the platform always delivers digits, so it counts as on
    // unless Shift is held.
    if (vk >= VK_NUMPAD0_ && vk < VK_NUMPAD0_ + 10 && shift && !(ks[VK_NUMLOCK_] & 1)) return 0;
    const Layout::Key& k = layout().vk[vk];
    int m = shift ? 1 : 0;
    u8 ch = 0;
    if (ctrl && !alt) {
        ch = keymap::controlChar(vk);
        if (!ch && !(vk == '2' && shift)) return 0;
    } else {
        if (ctrl && alt) m |= 2;
        if (caps && !(m & 2) && text::upper(k.ch[0]) == k.ch[1] && k.ch[0] != k.ch[1]) m ^= 1;
        if (!(ch = k.ch[m])) return 0;
    }
    if (flags & 1) pending = 0;                          // a menu is active: accents are not combined
    else if (k.dead[m] && !(ctrl && !alt) && !pending) { pending = ch; mem::wr16(out, ch); return -1; }
    if (pending) {
        u8 accent = pending;
        pending = 0;
        if (ch == ' ') { mem::wr16(out, accent); return 1; }
        for (const auto& a : kAccents) {
            if (a.accent != accent) continue;
            std::string c = text::fromUtf8(hostinfo::composeUtf8(text::toUtf8(std::string(1, char(ch))) + a.mark));
            if (c.size() == 1 && c[0] != '?' && u8(c[0]) != ch) { mem::wr16(out, u8(c[0])); return 1; }
        }
        mem::wr16(out, accent);
        mem::wr16(out + 2, ch);
        return 2;
    }
    mem::wr16(out, ch);
    return 1;
}

s16 GetKeyboardType(s16 what) {
    switch (what) {
    case 0: return 4;            // enhanced, 101 or 102 keys
    case 2: return 12;           // function keys
    default: return 0;
    }
}
s16 GetKBCodePage() { return 437; }

// ---- driver interface ----------------------------------------------------------------------------
u16 Inquire(FarPtr info) {       // four bytes of double-byte ranges, word size of the state block
    if (!mem::valid(info, 6, true)) return 0;
    std::memset(mem::ptr(info, 6), 0, 6);
    return 6;
}
void Enable(FarPtr, FarPtr) {}
void Disable() {}
u16 SetSpeed(u16) { return 0xFFFF; }     // the repeat rate belongs to System Settings
u16 Wep(u16) { return 1; }
void ScreenSwitchEnable(u16) {}
void GetTableSeg() {}
void NewTable() {}
u16 EnableKbSysReq(u16 how) {            // 1 enable, 2 disable, counted; returns whether it is enabled
    static int count = 0;
    if (how & 1) count++;
    if ((how & 2) && count) count--;
    return count > 0;
}
FarPtr GetBiosKeyProc() {
    static const FarPtr p = api::addHostEntry([](Cpu& c) {
        u16 ip = c.pop16(), cs = c.pop16(), fl = c.pop16();
        c.setFlags(fl);
        c.loadSeg(S_CS, cs);
        c.eip = ip;
    }, "INT 09h");
    return p;
}
}  // namespace

void ext::registerKeyboard() {
    api::ModuleDef& m = api::module("KEYBOARD");
    m.fn(1, "INQUIRE", &Inquire);
    m.fn(2, "ENABLE", &Enable);
    m.fn(3, "DISABLE", &Disable);
    m.fn(4, "TOASCII", &ToAscii);
    m.fn(5, "ANSITOOEM", &AnsiToOem);
    m.fn(6, "OEMTOANSI", &OemToAnsi);
    m.fn(7, "SETSPEED", &SetSpeed);
    m.fn(8, "WEP", &Wep);
    m.fn(100, "SCREENSWITCHENABLE", &ScreenSwitchEnable);
    m.fn(126, "GETTABLESEG", &GetTableSeg);
    m.fn(127, "NEWTABLE", &NewTable);
    m.fn(128, "OEMKEYSCAN", &OemKeyScan);
    m.fn(129, "VKKEYSCAN", &VkKeyScan);
    m.fn(130, "GETKEYBOARDTYPE", &GetKeyboardType);
    m.fn(131, "MAPVIRTUALKEY", &MapVirtualKey);
    m.fn(132, "GETKBCODEPAGE", &GetKBCodePage);
    m.fn(133, "GETKEYNAMETEXT", &GetKeyNameText);
    m.fn(134, "ANSITOOEMBUFF", &AnsiToOemBuff);
    m.fn(135, "OEMTOANSIBUFF", &OemToAnsiBuff);
    m.fn(136, "ENABLEKBSYSREQ", &EnableKbSysReq);
    m.fn(137, "GETBIOSKEYPROC", &GetBiosKeyProc);
}
