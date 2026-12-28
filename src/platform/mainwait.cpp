#include "platform/mainwait.h"

#include <condition_variable>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>

#include "common/log.h"
#include "core/task.h"
#include "platform/mainqueue.h"

namespace {
struct Item {
    std::function<void()> fn;
    bool sync = false, done = false;
    std::exception_ptr error;
};
std::mutex g_mu;
std::condition_variable g_mainCv;    // the main thread, waiting in mainexecDrainUntil
std::condition_variable g_doneCv;    // guest threads, waiting for a synchronous item
std::deque<std::shared_ptr<Item>> g_queue;
std::function<void()> g_waker;
unsigned g_wakeups = 0;

void runner(std::function<void()> fn, bool sync) {
    auto it = std::make_shared<Item>();
    it->fn = std::move(fn);
    it->sync = sync;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_queue.push_back(it);
    }
    g_mainCv.notify_all();
    if (g_waker) g_waker();
    if (!sync) return;
    std::unique_lock<std::mutex> lk(g_mu);
    g_doneCv.wait(lk, [&] { return it->done; });
    lk.unlock();
    if (it->error) std::rethrow_exception(it->error);
}
}  // namespace

namespace mainqueue {

void install(std::function<void()> waker) {
    g_waker = std::move(waker);
    mainexec::install(runner);
}

void pump() {
    // Items leave the queue before they run: a work item that starts a modal session pumps again.
    for (;;) {
        std::shared_ptr<Item> it;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_queue.empty()) return;
            it = std::move(g_queue.front());
            g_queue.pop_front();
        }
        try {
            it->fn();
        } catch (...) {
            it->error = std::current_exception();
            if (!it->sync) WARN("platform", "exception in posted main thread work");
        }
        it->fn = nullptr;   // drop captures (surfaces, menus) on the main thread
        if (it->sync) {
            std::lock_guard<std::mutex> lk(g_mu);
            it->done = true;
            g_doneCv.notify_all();
        }
    }
}

bool pending() {
    std::lock_guard<std::mutex> lk(g_mu);
    return !g_queue.empty();
}

}  // namespace mainqueue

bool mainexecDrainUntil(std::chrono::steady_clock::time_point deadline, const std::function<bool()>& done) {
    using Clock = std::chrono::steady_clock;
    for (;;) {
        unsigned seen;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            seen = g_wakeups;
        }
        mainqueue::pump();
        if (done && done()) return true;
        auto now = Clock::now();
        if (now >= deadline) return false;
        std::unique_lock<std::mutex> lk(g_mu);
        g_mainCv.wait_until(lk, std::min(deadline, now + std::chrono::milliseconds(1)),
                            [&] { return !g_queue.empty() || g_wakeups != seen; });
    }
}

void mainexecWake() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ++g_wakeups;
    }
    g_mainCv.notify_all();
}
