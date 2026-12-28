#include "platform/keymap.h"

#include <array>

#include "core/memory.h"

namespace keymap {
namespace {

constexpr u8 kOem1 = 0xBA, kPlus = 0xBB, kComma = 0xBC, kMinus = 0xBD, kPeriod = 0xBE, kOem2 = 0xBF, kOem3 = 0xC0,
             kOem4 = 0xDB, kOem5 = 0xDC, kOem6 = 0xDD, kOem7 = 0xDE, kOem102 = 0xE2;

struct MacEntry { u8 mac; Key key; };
constexpr MacEntry kMac[] = {
    {0x00, {'A', 0x1E}}, {0x01, {'S', 0x1F}}, {0x02, {'D', 0x20}}, {0x03, {'F', 0x21}}, {0x04, {'H', 0x23}},
    {0x05, {'G', 0x22}}, {0x06, {'Z', 0x2C}}, {0x07, {'X', 0x2D}}, {0x08, {'C', 0x2E}}, {0x09, {'V', 0x2F}},
    {0x0A, {kOem102, 0x56}}, {0x0B, {'B', 0x30}}, {0x0C, {'Q', 0x10}}, {0x0D, {'W', 0x11}}, {0x0E, {'E', 0x12}},
    {0x0F, {'R', 0x13}}, {0x10, {'Y', 0x15}}, {0x11, {'T', 0x14}}, {0x12, {'1', 0x02}}, {0x13, {'2', 0x03}},
    {0x14, {'3', 0x04}}, {0x15, {'4', 0x05}}, {0x16, {'6', 0x07}}, {0x17, {'5', 0x06}}, {0x18, {kPlus, 0x0D}},
    {0x19, {'9', 0x0A}}, {0x1A, {'7', 0x08}}, {0x1B, {kMinus, 0x0C}}, {0x1C, {'8', 0x09}}, {0x1D, {'0', 0x0B}},
    {0x1E, {kOem6, 0x1B}}, {0x1F, {'O', 0x18}}, {0x20, {'U', 0x16}}, {0x21, {kOem4, 0x1A}}, {0x22, {'I', 0x17}},
    {0x23, {'P', 0x19}}, {0x24, {0x0D, 0x1C}}, {0x25, {'L', 0x26}}, {0x26, {'J', 0x24}}, {0x27, {kOem7, 0x28}},
    {0x28, {'K', 0x25}}, {0x29, {kOem1, 0x27}}, {0x2A, {kOem5, 0x2B}}, {0x2B, {kComma, 0x33}}, {0x2C, {kOem2, 0x35}},
    {0x2D, {'N', 0x31}}, {0x2E, {'M', 0x32}}, {0x2F, {kPeriod, 0x34}}, {0x30, {0x09, 0x0F}}, {0x31, {0x20, 0x39}},
    {0x32, {kOem3, 0x29}}, {0x33, {0x08, 0x0E}}, {0x35, {0x1B, 0x01}},
    // modifiers
    {0x36, {0x11, 0x1D, true}}, {0x37, {0x11, 0x1D}}, {0x38, {0x10, 0x2A}}, {0x39, {0x14, 0x3A}}, {0x3A, {0x12, 0x38}},
    {0x3B, {0x11, 0x1D}}, {0x3C, {0x10, 0x36}}, {0x3D, {0x12, 0x38, true}}, {0x3E, {0x11, 0x1D, true}},
    // keypad
    {0x41, {0x6E, 0x53}}, {0x43, {0x6A, 0x37}}, {0x45, {0x6B, 0x4E}}, {0x47, {0x0C, 0x4C}}, {0x4B, {0x6F, 0x35, true}},
    {0x4C, {0x0D, 0x1C, true}}, {0x4E, {0x6D, 0x4A}}, {0x51, {kPlus, 0x0D}}, {0x52, {0x60, 0x52}}, {0x53, {0x61, 0x4F}},
    {0x54, {0x62, 0x50}}, {0x55, {0x63, 0x51}}, {0x56, {0x64, 0x4B}}, {0x57, {0x65, 0x4C}}, {0x58, {0x66, 0x4D}},
    {0x59, {0x67, 0x47}}, {0x5B, {0x68, 0x48}}, {0x5C, {0x69, 0x49}},
    // function keys; F13-F15 sit where PCs have PrintScreen, ScrollLock and Pause
    {0x7A, {0x70, 0x3B}}, {0x78, {0x71, 0x3C}}, {0x63, {0x72, 0x3D}}, {0x76, {0x73, 0x3E}}, {0x60, {0x74, 0x3F}},
    {0x61, {0x75, 0x40}}, {0x62, {0x76, 0x41}}, {0x64, {0x77, 0x42}}, {0x65, {0x78, 0x43}}, {0x6D, {0x79, 0x44}},
    {0x67, {0x7A, 0x57}}, {0x6F, {0x7B, 0x58}}, {0x69, {0x2C, 0x37, true}}, {0x6B, {0x91, 0x46}}, {0x71, {0x13, 0x45}},
    {0x6A, {0x7F, 0x67}},
    // navigation
    {0x72, {0x2D, 0x52, true}}, {0x73, {0x24, 0x47, true}}, {0x74, {0x21, 0x49, true}}, {0x75, {0x2E, 0x53, true}},
    {0x77, {0x23, 0x4F, true}}, {0x79, {0x22, 0x51, true}}, {0x7B, {0x25, 0x4B, true}}, {0x7C, {0x27, 0x4D, true}},
    {0x7D, {0x28, 0x50, true}}, {0x7E, {0x26, 0x48, true}},
};

struct Tables { std::array<Key, 128> mac{}; std::array<Key, 256> vk{}; };
const Tables& tables() {
    static const Tables t = [] {
        Tables r;
        for (const auto& e : kMac) {
            r.mac[e.mac] = e.key;
            if (!r.vk[e.key.vk]) r.vk[e.key.vk] = e.key;
        }
        r.vk[0x0D] = {0x0D, 0x1C};
        r.vk[kPlus] = {kPlus, 0x0D};
        r.vk[0x11] = {0x11, 0x1D};
        return r;
    }();
    return t;
}
Key vkKey(u8 vk) { Key k = tables().vk[vk]; if (!k) k.vk = vk; return k; }

struct Named { const char* name; u8 vk; };
constexpr Named kNames[] = {
    {"ENTER", 0x0D}, {"RETURN", 0x0D}, {"TAB", 0x09}, {"ESC", 0x1B}, {"ESCAPE", 0x1B}, {"SPACE", 0x20},
    {"BKSP", 0x08}, {"BACKSPACE", 0x08}, {"BACK", 0x08}, {"DEL", 0x2E}, {"DELETE", 0x2E}, {"INS", 0x2D}, {"INSERT", 0x2D},
    {"HOME", 0x24}, {"END", 0x23}, {"PGUP", 0x21}, {"PAGEUP", 0x21}, {"PGDN", 0x22}, {"PAGEDOWN", 0x22}, {"PGDOWN", 0x22},
    {"LEFT", 0x25}, {"UP", 0x26}, {"RIGHT", 0x27}, {"DOWN", 0x28}, {"SHIFT", 0x10}, {"CTRL", 0x11}, {"CONTROL", 0x11},
    {"ALT", 0x12}, {"CAPSLOCK", 0x14}, {"PAUSE", 0x13}, {"BREAK", 0x13}, {"PLUS", kPlus}, {"MINUS", kMinus},
    {"NUM+", 0x6B}, {"NUM-", 0x6D}, {"NUM*", 0x6A}, {"NUM/", 0x6F}, {"NUM.", 0x6E}, {"CLEAR", 0x0C},
};
}  // namespace

Key fromMac(u16 code, char32_t base) {
    if (code >= 128) return {};
    Key k = tables().mac[code];
    if (base >= 'A' && base <= 'Z') base += 32;
    if (base >= 'a' && base <= 'z' && k.vk != 0x20 && (k.vk >= 'A' || k.vk == 0)) {
        // The key types a Latin letter: Windows names the key after it, the scan code stays positional.
        bool letterKey = (k.vk >= 'A' && k.vk <= 'Z') || k.vk >= 0xBA;
        if (letterKey || !k.vk) k.vk = u8(base - 32);
    } else if (base && base < 0x250 && k.vk >= 'A' && k.vk <= 'Z') {
        // Punctuation on a letter position (AZERTY 'm' <-> ',').
        switch (base) {
        case ',': k.vk = kComma; break;
        case '.': k.vk = kPeriod; break;
        case ';': k.vk = kOem1; break;
        case '-': k.vk = kMinus; break;
        case '\'': k.vk = kOem7; break;
        default: break;
        }
    }
    return k;
}

Key fromName(std::string_view name) {
    std::string n = text::upperStr(name);
    if (n.size() == 1) {
        Typed t = forChar(text::lower(u8(n[0])));
        return t.key;
    }
    for (const auto& e : kNames) if (n == e.name) return vkKey(e.vk);
    if (n[0] == 'F' && n.size() <= 3) {
        int f = atoi(n.c_str() + 1);
        if (f >= 1 && f <= 24) return vkKey(u8(0x6F + f));
    }
    if (n.size() == 4 && n.compare(0, 3, "NUM") == 0 && n[3] >= '0' && n[3] <= '9') return vkKey(u8(0x60 + n[3] - '0'));
    if (n.size() > 2 && n[0] == '0' && n[1] == 'X') return vkKey(u8(strtoul(n.c_str(), nullptr, 16)));
    return {};
}

Typed forChar(u8 ch) {
    if (ch >= 'a' && ch <= 'z') return {vkKey(u8(ch - 32)), false, false};
    if (ch >= 'A' && ch <= 'Z') return {vkKey(ch), true, false};
    if (ch >= '0' && ch <= '9') return {vkKey(ch), false, false};
    struct E { char c; u8 vk; bool shift; };
    static constexpr E kPunct[] = {
        {' ', 0x20, false}, {'\r', 0x0D, false}, {'\n', 0x0D, false}, {'\t', 0x09, false}, {'\b', 0x08, false}, {0x1B, 0x1B, false},
        {'!', '1', true}, {'@', '2', true}, {'#', '3', true}, {'$', '4', true}, {'%', '5', true}, {'^', '6', true},
        {'&', '7', true}, {'*', '8', true}, {'(', '9', true}, {')', '0', true}, {'-', kMinus, false}, {'_', kMinus, true},
        {'=', kPlus, false}, {'+', kPlus, true}, {'[', kOem4, false}, {'{', kOem4, true}, {']', kOem6, false}, {'}', kOem6, true},
        {'\\', kOem5, false}, {'|', kOem5, true}, {';', kOem1, false}, {':', kOem1, true}, {'\'', kOem7, false}, {'"', kOem7, true},
        {',', kComma, false}, {'<', kComma, true}, {'.', kPeriod, false}, {'>', kPeriod, true}, {'/', kOem2, false}, {'?', kOem2, true},
        {'`', kOem3, false}, {'~', kOem3, true},
    };
    for (const E& e : kPunct) if (u8(e.c) == ch) return {vkKey(e.vk), e.shift, false};
    if (ch >= 1 && ch <= 26) return {vkKey(u8('A' + ch - 1)), false, true};
    return {};
}

u8 controlChar(u8 vk) {
    if (vk >= 'A' && vk <= 'Z') return u8(vk - 'A' + 1);
    switch (vk) {
    case kOem4: return 0x1B;
    case kOem5: return 0x1C;
    case kOem6: return 0x1D;
    case 0x08: return 0x7F;
    case 0x0D: return 0x0A;
    case 0x1B: return 0x1B;
    case 0x20: return 0x20;
    default: return 0;
    }
}

}  // namespace keymap
