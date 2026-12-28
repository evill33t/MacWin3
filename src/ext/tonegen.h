// Plays a queue of square-wave notes through the default output. No project headers here: the audio
// headers define Point and Rect themselves. All functions are thread-safe and never wait.
#pragma once
#include <functional>
#include <vector>

namespace tonegen {
struct Tone { double hz = 0; int soundMs = 0, gapMs = 0; float volume = 0.5f; bool noise = false; };
// Replaces what is playing. done runs on a background thread when the last tone has ended (not after stop).
void play(std::vector<Tone> tones, std::function<void()> done);
void stop();
}  // namespace tonegen
