// MacWin3 - native theme renderer.
//
// Produces small premultiplied ARGB bitmaps of current-macOS control artwork that
// the software-rendered Win16 window surfaces blit from. The artwork is captured
// from real AppKit controls living in an offscreen window that is never shown, so
// it follows the OS version, the accent colour, dark mode and accessibility
// settings. Text is never drawn: the caller draws labels on top.
//
// Plain C++20 header, safe to include from non-Objective-C code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace theme {

enum class Part {
    PushButton,
    DefaultButton,   // accent coloured while State::windowActive
    Checkbox,        // glyph centred in w x h; see Metrics::checkboxSize
    Radio,
    TextField,       // w x h includes the 1 pt border; opaque inside (controlBg)
    PopUpButton,     // drop-down list: bezel + up/down chevrons at the right
    ComboButton,     // arrow part of an editable combo; blit over a TextField
    ListFrame,       // like TextField, tighter corners so rows can touch the edge
    GroupBox,        // filled rounded box (native NSBox look); title goes above it
    ScrollTrackV,
    ScrollTrackH,
    ScrollKnobV,     // w x h is the whole thumb cell; the capsule is inset in it
    ScrollKnobH,
    ScrollArrowUp,   // includes the matching piece of track
    ScrollArrowDown,
    ScrollArrowLeft,
    ScrollArrowRight,
    TitleClose,      // traffic lights; State::hot shows the glyphs
    TitleMinimize,
    TitleZoom,
    MdiTitlebar,     // bar only; blit the traffic lights over it
    SelectionRow,    // list selection (accent if windowActive, else grey)
    FocusRing,       // pass the control rect grown by kFocusRingOutset on each side
    SizeGrip,        // corner between two scroll bars; disabled = no grip lines
    MenuSelection,   // highlighted row in a popped-up list or menu

    // Additions beyond the basic set:
    FrameOverlay,    // only the border of ListFrame (or TextField if State::mixed),
                     // transparent inside: re-blit after painting the contents
    GroupBoxOutline, // hairline box without fill, for apps that paint opaque
                     // backgrounds behind the controls inside a group
    MdiFrame,        // outline of a whole MDI child (caption + client), one device
                     // pixel wide, transparent inside: blit last
    Count
};

struct State {
    bool pressed = false, disabled = false, focused = false, checked = false, mixed = false,
         windowActive = true, hot = false;
    // focused: TextField, ListFrame, PopUpButton, PushButton and DefaultButton get a
    //          ring drawn INSIDE their bounds. For the real macOS look (ring outside)
    //          leave it false and blit Part::FocusRing around the control instead.
    // mixed:   Checkbox shows a dash; FocusRing becomes fully round (radio buttons).
    // checked: also selects the FocusRing variant for TextField/ListFrame, which covers
    //          the field's own border like the native one.
};

struct Image {
    int w = 0, h = 0;          // device pixels = points * scale
    std::vector<uint32_t> px;  // premultiplied 0xAARRGGBB, sRGB, top row first
};

constexpr int kFocusRingOutset = 4;  // points

// w, h in points; scale 1 or 2 (3 and 4 work too). Never draws text. May be called
// from any thread. Results are cached (LRU) and immutable. Never returns null; a
// non-positive size gives an empty image.
std::shared_ptr<const Image> render(Part part, State state, int w, int h, int scale);

struct Metrics {
    // points
    int scrollbarWidth, titlebarHeight, checkboxSize, radioSize, pushButtonHeight,
        textFieldHeight, comboHeight;
    // opaque 0xFFRRGGBB; translucent system colours are flattened over windowBg
    // (selText over selection), so they can be handed to Win16 apps as COLORREFs
    uint32_t accent, selText, controlText, disabledText, windowBg, controlBg, selection,
        selectionInactive, separator, gridline;
    float systemFontSize, smallSystemFontSize;
    // Additions:
    uint32_t secondaryText, textSelection, focusRing, scrollTrack, appWorkspace;
    int mdiTitlebarHeight;                        // compact bar for MDI children
    int trafficLightSize, trafficLightSpacing;    // native: 14 and 23 (origin to origin)
};
// The reference stays valid forever; after a colour or dark mode change call again.
const Metrics& metrics();

void setDarkMode(bool dark);  // default light
bool darkMode();

// Capturing AppKit controls needs the main thread. If the main thread can be blocked
// elsewhere, supply an executor that gets the closure run there; render() waits until
// it has finished. The default runs directly on the main thread or uses dispatch_sync.
void setMainExecutor(std::function<void(std::function<void()>)> executor);

// Captures the base artwork for one scale and the current light/dark mode up front
// (about 0.1 s on the main thread; without it every new base costs one trip there of
// roughly 0.6 ms). Afterwards render() and metrics() never need the main thread: any
// size of any part is composed on the calling thread. Required when the executor runs
// closures in place on worker threads (headless mode): call it on the main thread for
// every scale and mode in use. Call again after onChange fired.
void prewarm(int scale);
// The same in portions: captures a little and returns whether there is more to do. Main thread.
bool prewarmStep(int scale);

// Called on the main thread when the user changes accent colour, contrast or similar.
// Caches are already flushed at that point; the host should repaint.
void setOnChange(std::function<void()> callback);
void invalidate();  // drop all cached images and metrics

// Source-over blend onto a 0xAARRGGBB premultiplied surface; stride in pixels.
// clip is {left, top, right, bottom} in pixels, or null for the whole surface.
void composite(uint32_t* dst, int dstW, int dstH, int dstStride, const Image& src, int x, int y,
               const int* clip = nullptr);

struct Stats {
    uint64_t hits, misses, captures;  // captures = trips to the main thread
    size_t bytes, entries;
};
Stats stats();

}  // namespace theme
