// The USER module: collects the exports of the files in this directory.
#include <cstdio>

#include "user/msgq.h"

namespace user {
void registerApi() {
    api::ModuleDef& m = api::module("USER");
    registerWndApi(m);          // first: its task clean-up has to see queues and menus alive
    registerPaintApi(m);
    registerMsgApi(m);
    registerInputApi(m);
    registerMenuApi(m);
    registerDialogApi(m);
    registerControls(m);
    registerMdiApi(m);
    registerClipboardApi(m);
    registerCommApi(m);
    registerResApi(m);          // last: fills gaps the others left
}

// Window tree as text, for the test scripts of the headless platform.
std::string debugTree() {
    std::string out;
    std::function<void(const Wnd*, int)> dump = [&](const Wnd* w, int depth) {
        char b[256];
        snprintf(b, sizeof b, "%*s%04x %s id=%u \"%.60s\" window=(%d,%d %dx%d) client=%dx%d%s%s%s%s%s\n", depth * 2, "", w->h,
                 w->cls ? w->cls->name.c_str() : "?", w->id, text::toUtf8(w->text).c_str(), w->window.left, w->window.top, w->window.w(), w->window.h(),
                 w->client.w(), w->client.h(), w->visible() ? "" : " hidden", w->enabled() ? "" : " disabled", focus() == w->h ? " focus" : "",
                 activeWindow() == w->h ? " active" : "", capture() == w->h ? " capture" : "");
        out += b;
        for (const Wnd* c = w->firstChild; c; c = c->next) dump(c, depth + 1);
    };
    forEachTopLevel([&](Wnd* w) { dump(w, 0); });
    return out;
}
}  // namespace user
