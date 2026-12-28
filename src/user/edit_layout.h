// Line layout of edit controls: paragraphs, word wrap, tab stops. No windows, no drawing, so that it can
// be tested alone. Works on Windows-1252 text up to 64K with incremental updates.
#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

namespace user {

struct EditLine {
    int start = 0;
    int end = 0;                 // without the line break characters
    int next = 0;                // start of the following line
    int width = 0;               // pixels
    bool hard = true;            // ends a paragraph (or the text)
};

class EditLayout {
public:
    enum BreakCode { kLeft = 0, kRight = 1, kDelimiter = 2 };

    // --- inputs; call rebuild() after changing them
    int adv[256] = {};                       // advance width per character
    // Used instead of adv when widths do not add up: caret positions (n + 1) of a run without tabs.
    std::function<std::vector<int>(std::string_view)> measure;
    bool multi = false;
    int wrapWidth = 0;                       // 0 = lines end only at line breaks
    std::vector<int> tabs;                   // pixels; one entry = regular interval
    int defaultTab = 64;
    u8 mask = 0;                             // password character shown for every character
    // Program supplied word break: (paragraph, index, code) -> index, see EM_SETWORDBREAKPROC.
    std::function<int(std::string_view, int, int)> wordBreak;

    const std::vector<EditLine>& lines() const { return lines_; }
    int count() const { return int(lines_.size()); }
    const EditLine& line(int i) const { return lines_[size_t(std::clamp(i, 0, count() - 1))]; }

    void rebuild(std::string_view text) {
        std::vector<EditLine> fresh;         // wordBreak may run a program that ends in the middle
        layoutFrom(text, 0, int(text.size()), true, fresh);
        lines_ = std::move(fresh);
    }

    struct Change { int first = 0, before = 0, after = 0; };   // lines replaced: [first, first+before) -> after
    // The text changed: [at, at + removed) of the old text became `inserted` characters.
    Change update(std::string_view text, int at, int removed, int inserted) {
        const int oldCount = count();
        if (!multi) {
            rebuild(text);
            return {0, oldCount, count()};
        }
        const int delta = inserted - removed;
        const int oldSize = int(text.size()) - delta;
        // One character more on both sides, because CR and LF may join or split.
        int l0 = lineOf(std::max(0, at - 1));
        while (l0 > 0 && !lines_[size_t(l0 - 1)].hard) l0--;
        int l1 = lineOf(std::min(oldSize, at + removed + 1));
        while (l1 < oldCount - 1 && !lines_[size_t(l1)].hard) l1++;
        const bool toEnd = l1 == oldCount - 1;
        const int stop = toEnd ? int(text.size()) : lines_[size_t(l1)].next + delta;
        std::vector<EditLine> fresh;
        const int reached = layoutFrom(text, lines_[size_t(l0)].start, stop, toEnd, fresh);
        if (!toEnd && reached != stop) {
            rebuild(text);
            return {0, oldCount, count()};
        }
        const Change ch{l0, l1 - l0 + 1, int(fresh.size())};
        for (size_t i = size_t(l1) + 1; i < lines_.size(); i++) {
            lines_[i].start += delta;
            lines_[i].end += delta;
            lines_[i].next += delta;
        }
        const auto from = lines_.begin() + l0;
        const size_t common = std::min(fresh.size(), size_t(ch.before));
        std::copy_n(fresh.begin(), common, from);
        if (fresh.size() > common) lines_.insert(from + long(common), fresh.begin() + long(common), fresh.end());
        else lines_.erase(from + long(common), from + ch.before);
        return ch;
    }

    // Line holding a character index. At a soft break the index belongs to the following line.
    int lineOf(int index) const {
        auto it = std::upper_bound(lines_.begin(), lines_.end(), index, [](int v, const EditLine& l) { return v < l.start; });
        return std::max(0, int(it - lines_.begin()) - 1);
    }

    // x of every caret position in a line, end - start + 1 values.
    std::vector<int> positions(std::string_view text, const EditLine& l) const {
        std::vector<int> pos;
        pos.reserve(size_t(l.end - l.start) + 1);
        pos.push_back(0);
        int x = 0, i = l.start;
        while (i < l.end) {
            if (!mask && text[size_t(i)] == '\t') {
                x = nextTab(x);
                pos.push_back(x);
                i++;
                continue;
            }
            int e = i;
            while (e < l.end && (mask || text[size_t(e)] != '\t')) e++;
            if (measure) {
                const std::string run = mask ? std::string(size_t(e - i), char(mask)) : std::string(text.substr(size_t(i), size_t(e - i)));
                const std::vector<int> p = measure(run);
                for (int k = 1; k <= e - i; k++) pos.push_back(x + (size_t(k) < p.size() ? p[size_t(k)] : p.empty() ? 0 : p.back()));
                x = pos.back();
            } else {
                for (; i < e; i++) pos.push_back(x += adv[mask ? mask : u8(text[size_t(i)])]);
            }
            i = e;
        }
        return pos;
    }
    int nextTab(int x) const {
        if (tabs.size() > 1)
            for (int t : tabs) if (t > x) return t;
        const int step = std::max(1, tabs.size() == 1 ? tabs[0] : defaultTab);
        return (x / step + 1) * step;
    }
    int maxWidth() const {
        int w = 0;
        for (const EditLine& l : lines_) w = std::max(w, l.width);
        return w;
    }

private:
    std::vector<EditLine> lines_ = {EditLine{}};   // never empty: an empty text has one line, too

    // Lays out paragraphs from `at` until `stop` is reached; with toEnd the whole rest including the
    // empty line after a final line break. Returns the position reached.
    int layoutFrom(std::string_view text, int at, int stop, bool toEnd, std::vector<EditLine>& out) const {
        const int size = int(text.size());
        if (!multi) {
            EditLine l{0, size, size, 0, true};
            l.width = positions(text, l).back();
            out.push_back(l);
            return size;
        }
        for (;;) {
            int e = at, brk = 0;
            while (e < size && text[size_t(e)] != '\r' && text[size_t(e)] != '\n') e++;
            if (e < size) brk = text[size_t(e)] == '\r' && e + 1 < size && text[size_t(e + 1)] == '\n' ? 2 : 1;
            paragraph(text, at, e, brk, out);
            at = e + brk;
            if (!brk) return at;
            if (!toEnd && at >= stop) return at;
        }
    }
    void paragraph(std::string_view text, int s, int e, int brk, std::vector<EditLine>& out) const {
        EditLine whole{s, e, e + brk, 0, true};
        const std::vector<int> all = positions(text, whole);
        whole.width = all.back();
        if (wrapWidth <= 0 || whole.width <= wrapWidth || s == e) { out.push_back(whole); return; }
        const std::string_view para = text.substr(size_t(s), size_t(e - s));
        int ls = s;
        while (true) {
            // Widths from the paragraph as a whole; tabs depend on the line they are in.
            int x = 0, i = ls, cut = -1;
            while (i < e) {
                const char c = text[size_t(i)];
                const int step = c == '\t' && !mask ? nextTab(x) - x : all[size_t(i - s) + 1] - all[size_t(i - s)];
                if (c == ' ') {              // blanks hang over the edge
                    x += step;
                    cut = ++i;
                    continue;
                }
                if (x + step > wrapWidth && i > ls) break;
                x += step;
                i++;
                if (c == '\t') cut = i;
            }
            if (i >= e) break;
            if (wordBreak) {
                int b = s + wordBreak(para, i - s, kLeft);
                if (b > ls && b <= i) i = b;
            } else if (cut > ls) {
                i = cut;
            }
            EditLine l{ls, i, i, 0, false};
            l.width = positions(text, l).back();
            out.push_back(l);
            ls = i;
        }
        EditLine l{ls, e, e + brk, 0, true};
        l.width = positions(text, l).back();
        out.push_back(l);
    }
};
}  // namespace user
