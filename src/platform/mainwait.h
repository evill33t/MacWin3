// Waiting on the host UI thread for the guest without deadlocking: while the main thread waits it keeps
// executing the work guest tasks hand over through mainexec::run/post (they hold the baton meanwhile).
#pragma once
#include <chrono>
#include <functional>

// Runs queued mainexec work until done() is true or the deadline passes; returns the final done().
// done() is evaluated on the calling thread, at least every few milliseconds and after every work item.
// May be called on the main thread (normal use) or, in headless mode, on the input/script thread.
bool mainexecDrainUntil(std::chrono::steady_clock::time_point deadline, const std::function<bool()>& done);

// Optional: makes a pending mainexecDrainUntil re-evaluate done() at once. Any thread.
void mainexecWake();
