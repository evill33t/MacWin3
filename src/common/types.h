// MacWin3 - basic types shared by every module.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;

// A 16:16 guest pointer. Never a host pointer.
struct FarPtr {
    u32 v = 0;
    constexpr FarPtr() = default;
    constexpr explicit FarPtr(u32 raw) : v(raw) {}
    constexpr FarPtr(u16 sel, u16 off) : v((u32(sel) << 16) | off) {}
    constexpr u16 off() const { return u16(v); }
    constexpr u16 sel() const { return u16(v >> 16); }
    constexpr explicit operator bool() const { return v != 0; }
    // Offset arithmetic wraps inside the segment, as it does for the guest.
    constexpr FarPtr operator+(int n) const { return FarPtr(sel(), u16(off() + n)); }
    constexpr bool operator==(const FarPtr& o) const { return v == o.v; }
    constexpr bool operator!=(const FarPtr& o) const { return v != o.v; }
};

// Guest handles are all 16-bit.
using HANDLE16 = u16;
using HWND16 = u16;
using HDC16 = u16;
using HMENU16 = u16;
using HGDIOBJ16 = u16;
using HINST16 = u16;
using HTASK16 = u16;
using HMODULE16 = u16;
using ATOM16 = u16;

constexpr u16 lo16(u32 v) { return u16(v); }
constexpr u16 hi16(u32 v) { return u16(v >> 16); }
constexpr u32 make32(u16 lo, u16 hi) { return (u32(hi) << 16) | lo; }

struct Point {
    int x = 0, y = 0;
    bool operator==(const Point&) const = default;
};

// Half-open rectangle in host ints. Guest RECT is 4 x s16 (left, top, right, bottom).
struct Rect {
    int left = 0, top = 0, right = 0, bottom = 0;
    int w() const { return right - left; }
    int h() const { return bottom - top; }
    bool empty() const { return right <= left || bottom <= top; }
    bool contains(int x, int y) const { return x >= left && x < right && y >= top && y < bottom; }
    Rect offset(int dx, int dy) const { return {left + dx, top + dy, right + dx, bottom + dy}; }
    Rect intersect(const Rect& o) const {
        Rect r{left > o.left ? left : o.left, top > o.top ? top : o.top,
               right < o.right ? right : o.right, bottom < o.bottom ? bottom : o.bottom};
        return r.empty() ? Rect{} : r;
    }
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        return {left < o.left ? left : o.left, top < o.top ? top : o.top,
                right > o.right ? right : o.right, bottom > o.bottom ? bottom : o.bottom};
    }
    bool operator==(const Rect&) const = default;
};
