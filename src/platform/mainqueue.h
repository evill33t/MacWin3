// The queue behind mainexec. Private to the platform implementations and the program entry point.
#pragma once
#include <functional>

namespace mainqueue {
// Routes mainexec::run/post into the queue. waker is called from any thread whenever work arrives; it
// must make the main thread call pump() soon (the mac platform signals a run loop source).
void install(std::function<void()> waker);
// Main thread: executes everything queued so far. Re-entrant, so a work item may run a modal session.
void pump();
bool pending();
}
