// GetOpenFileName and GetSaveFileName: the Mac open and save panels, and a dialog with the controls of
// Windows 3.1 for programs that hook it or extend its template.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>

#include "common/log.h"
#include "ext/commdlg_internal.h"
#include "ext/shell.h"
#include "kernel/dosfs.h"

namespace commdlg {
namespace {
namespace ofn {
constexpr int kOwner = 4, kInst = 6, kFilter = 8, kCustFilter = 12, kMaxCust = 16, kFilterIndex = 20, kFile = 24, kMaxFile = 28, kFileTitle = 32,
              kMaxTitle = 36, kInitialDir = 40, kTitle = 44, kFlags = 48, kFileOffset = 52, kFileExt = 54, kDefExt = 56, kHook = 64, kTemplate = 68, kSize = 72;
}
constexpr const char* kAll = "*.*";

// ---- strings -------------------------------------------------------------------------------------
std::string trim(std::string_view s) {
    while (!s.empty() && u8(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && u8(s.back()) <= ' ') s.remove_suffix(1);
    return std::string(s);
}
std::vector<std::string> split(std::string_view s, const char* seps) {
    std::vector<std::string> v;
    for (size_t p = 0; p <= s.size();) {
        size_t e = std::min(s.find_first_of(seps, p), s.size());
        if (std::string x = trim(s.substr(p, e - p)); !x.empty()) v.push_back(x);
        p = e + 1;
    }
    return v;
}
std::string lowerStr(std::string s) { for (char& c : s) c = char(text::lower(u8(c))); return s; }
bool wild(std::string_view s) { return s.find_first_of("*?") != std::string_view::npos; }
size_t leafPos(std::string_view p) { size_t s = p.find_last_of("\\/:"); return s == std::string_view::npos ? 0 : s + 1; }
std::string leafOf(std::string_view p) { return std::string(p.substr(leafPos(p))); }
std::string extOf(std::string_view p) {            // without the dot
    const std::string l = leafOf(p);
    const size_t d = l.rfind('.');
    return d == std::string::npos ? std::string() : l.substr(d + 1);
}
// "C:\DIR" of "C:\DIR\FILE", "C:\" of "C:\FILE".
std::string dirOf(std::string_view full) {
    size_t s = full.rfind('\\');
    if (s == std::string_view::npos) return std::string(full);
    return std::string(full.substr(0, s == 2 ? 3 : s));
}
std::string joinPath(std::string dir, std::string_view leaf) { if (!dir.empty() && dir.back() != '\\') dir += '\\'; return dir.append(leaf); }

std::string currentDir() { return vfs::fullPath("."); }
void enterDir(const std::string& full) {
    if (full.size() < 3 || !dos::changeDir(full)) return;
    sched::cur()->curDrive = u8(full[0] - 'A');
}

// ---- the structure -------------------------------------------------------------------------------
struct Filter { std::string label, spec; };        // "Text Files (*.TXT)", "*.TXT;*.DOC"

std::vector<Filter> readPairs(FarPtr p, size_t maxPairs) {
    std::vector<Filter> v;
    while (v.size() < maxPairs && guest::readable(p)) {
        Filter f;
        const u32 room = std::min<u32>(mem::desc(p.sel()).limit + 1 - p.off(), 0x10000u - p.off());
        auto next = [&](u32& at) {
            std::string s;
            while (at < room) { const char c = char(mem::rd8(p + int(at++))); if (!c) break; s += c; }
            return s;
        };
        u32 at = 0;
        f.label = next(at);
        if (f.label.empty()) break;
        f.spec = next(at);
        v.push_back(f);
        if (at >= room) break;
        p = p + int(at);
    }
    return v;
}

struct Request {
    FarPtr p;
    bool save;
    u32 flags;
    HWND16 owner;
    std::vector<Filter> filters;
    bool hasCustom = false;                        // filters[0] is the caller's custom filter
    int index = 0;                                 // into filters, -1 = none
    std::string name, pattern, dir, title, defExt; // name: initial file name without directory
    bool dirRequested = false;

    Request(FarPtr lp, bool s) : p(lp), save(s), flags(mem::rd32(lp + ofn::kFlags)), owner(mem::rd16(lp + ofn::kOwner)) {
        if (mem::rdFar(p + ofn::kCustFilter))
            if (auto c = readPairs(mem::rdFar(p + ofn::kCustFilter), 1); !c.empty() && !c[0].spec.empty()) { filters.push_back(c[0]); hasCustom = true; }
        for (Filter& f : readPairs(mem::rdFar(p + ofn::kFilter), 200)) filters.push_back(std::move(f));
        const u32 i = mem::rd32(p + ofn::kFilterIndex);
        const int base = hasCustom ? 1 : 0;
        index = filters.empty() ? -1 : i ? std::min(int(std::min<u32>(i, 1000)) - 1 + base, int(filters.size()) - 1) : 0;

        title = guest::str(mem::rdFar(p + ofn::kTitle));
        defExt = trim(guest::str(mem::rdFar(p + ofn::kDefExt)));
        if (!defExt.empty() && defExt[0] == '.') defExt.erase(0, 1);
        defExt = defExt.substr(0, 3);
        // With multiple selection the buffer may still hold "dir file1 file2" from the last time.
        std::string file = trim(guest::str(mem::rdFar(p + ofn::kFile)));
        if ((flags & OFN_ALLOWMULTISELECT) && file.find(' ') != std::string::npos) file = file.substr(0, file.find(' '));
        const std::string initial = trim(guest::str(mem::rdFar(p + ofn::kInitialDir)));
        const std::string filePath = file.substr(0, leafPos(file));
        std::string leaf = leafOf(file);
        if (!filePath.empty() && dos::isDir(filePath)) { dir = vfs::fullPath(filePath); dirRequested = true; }
        else if (!initial.empty() && dos::isDir(initial)) { dir = vfs::fullPath(initial); dirRequested = true; }
        else dir = currentDir();
        if (!leaf.empty() && !wild(leaf) && leaf.find('.') == std::string::npos && !save && dos::isDir(joinPath(dir, leaf))) { dir = joinPath(dir, text::upperStr(leaf)); leaf.clear(); }
        if (wild(leaf)) pattern = leaf; else name = leaf;
    }
    std::string currentSpec() const { return !pattern.empty() ? pattern : index >= 0 && !filters[size_t(index)].spec.empty() ? filters[size_t(index)].spec : kAll; }
    bool multi() const { return flags & OFN_ALLOWMULTISELECT; }
};

// Writes the user's choice into the caller's structure. files: full DOS paths. False when the buffer is too
// small: the first word then holds the size that would do.
bool store(const Request& q, std::vector<std::string> files, int index, bool readOnly) {
    const FarPtr p = q.p;
    std::string out;
    u16 nameAt = 0, extAt = 0;
    if (files.size() > 1) {
        // One directory and names, the names in lower case like the list shows them; the panel can only mix
        // directories in search results.
        const std::string dir = dirOf(files[0]);
        out = dir;
        nameAt = u16(dir.size() + 1);
        for (const std::string& f : files) if (dirOf(f) != dir) LOG("commdlg", "%s is in another directory", f.c_str());
        else for (char c : " " + leafOf(f)) out += char(text::lower(u8(c)));
    } else {
        out = files[0];
        nameAt = u16(leafPos(out));
        const size_t dot = out.find_last_of('.');
        // Offset of the terminating zero when there is no extension, 0 when the name ends with a period.
        extAt = dot == std::string::npos || dot < nameAt ? u16(out.size()) : dot + 1 == out.size() ? u16(0) : u16(dot + 1);
    }
    const FarPtr file = mem::rdFar(p + ofn::kFile);
    const u32 cap = file ? guest::room(file, mem::rd32(p + ofn::kMaxFile)) : 0;     // without a buffer only the title comes back
    if (file && cap < out.size() + 1) {
        if (cap >= 2) mem::wr16(file, u16(out.size() + 1));
        setError(FNERR_BUFFERTOOSMALL);
        return false;
    }
    if (cap) mem::putStr(file, out, cap);
    const FarPtr title = mem::rdFar(p + ofn::kFileTitle);
    if (const u32 n = title ? guest::room(title, mem::rd32(p + ofn::kMaxTitle)) : 0) mem::putStr(title, files.size() > 1 ? "" : out.substr(nameAt), n);
    mem::wr16(p + ofn::kFileOffset, nameAt);
    mem::wr16(p + ofn::kFileExt, extAt);

    u32 f = mem::rd32(p + ofn::kFlags) & ~u32(OFN_READONLY | OFN_EXTENSIONDIFFERENT);
    if (readOnly) f |= OFN_READONLY;
    if (!q.defExt.empty() && files.size() == 1 && text::icmp(extOf(files[0]), q.defExt) != 0) f |= OFN_EXTENSIONDIFFERENT;
    mem::wr32(p + ofn::kFlags, f);
    if (index >= 0) mem::wr32(p + ofn::kFilterIndex, u32(q.hasCustom ? index : index + 1));
    return true;
}
// Remembers a pattern the user typed behind the label of the custom filter.
void storeCustomFilter(const Request& q, const std::string& pattern) {
    const FarPtr c = mem::rdFar(q.p + ofn::kCustFilter);
    if (pattern.empty() || !guest::readable(c)) return;
    const u32 skip = u32(mem::strLen(c)) + 1, cap = guest::room(c, mem::rd32(q.p + ofn::kMaxCust));
    if (skip + pattern.size() + 1 > cap) return;
    mem::putStr(c + int(skip), pattern, cap - skip);
    if (skip + pattern.size() + 2 <= cap) mem::wr8(c + int(skip + pattern.size() + 1), 0);
}

// ---- checks both dialogs make --------------------------------------------------------------------
bool hasIllegalChars(std::string_view name) {
    return std::any_of(name.begin(), name.end(), [](char c) { return u8(c) < ' ' || std::strchr("\"<>|", c); });
}
using Ask = std::function<s16(const std::string&, u16)>;
bool isReadOnly(const std::string& full) { dos::FileInfo i; return dos::getInfo(full, i) && (i.attr & dos::kReadOnly); }
bool dirWritable(const std::string& dir) {
    auto host = vfs::toHost(dir);
    return host && access(host->c_str(), W_OK) == 0;
}
std::string shown(const std::string& full) { return leafOf(full); }

// Tests a file the user picked against the OFN_ flags. False = the dialog stays open.
bool acceptable(const Request& q, const std::string& full, bool askOverwrite, const Ask& ask, const std::function<int(const std::string&)>& shareHook) {
    const u32 f = q.flags;
    if (f & OFN_NOVALIDATE) return true;
    const bool exists = dos::exists(full);
    if (!exists) {
        if ((f & (OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST)) && !dos::isDir(dirOf(full))) {
            ask("The folder " + dirOf(full) + " does not exist.\n\nCheck the path and try again.", MB_OK | MB_ICONEXCLAMATION);
            return false;
        }
        if (f & OFN_CREATEPROMPT) {
            if (ask(shown(full) + " does not exist yet.\n\nDo you want to create it?", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
        } else if (f & OFN_FILEMUSTEXIST) {
            ask(shown(full) + " cannot be found.\n\nCheck the name and the folder and try again.", MB_OK | MB_ICONEXCLAMATION);
            return false;
        }
    } else {
        // Is another program keeping the file to itself?
        const int fh = dos::openEx(full, 0x40);
        if (fh >= 0) vfs::close(fh);
        else if (dos::lastError() == dos::kShareViolation && !(f & OFN_SHAREAWARE)) {
            const int answer = shareHook ? shareHook(full) : int(OFN_SHAREWARN);
            if (answer == int(OFN_SHARENOWARN)) return false;
            if (answer != int(OFN_SHAREFALLTHROUGH)) {
                ask(shown(full) + " is being used by another program.\n\nChoose another name, or close the file there first.", MB_OK | MB_ICONEXCLAMATION);
                return false;
            }
        }
        if ((f & OFN_NOREADONLYRETURN) && isReadOnly(full)) {
            ask(shown(full) + " is read-only.\n\nChoose another file name.", MB_OK | MB_ICONEXCLAMATION);
            return false;
        }
        if (askOverwrite && ask(shown(full) + " already exists.\n\nDo you want to replace it?", MB_YESNO | MB_ICONEXCLAMATION | MB_DEFBUTTON2) != IDYES) return false;
    }
    if ((q.save || (f & OFN_NOREADONLYRETURN)) && !exists && !(f & OFN_NOTESTFILECREATE) && dos::isDir(dirOf(full)) && !dirWritable(dirOf(full))) {
        ask("Files cannot be created in " + dirOf(full) + ".\n\nChoose another folder.", MB_OK | MB_ICONEXCLAMATION);
        return false;
    }
    return true;
}

// ---- the Mac panels ------------------------------------------------------------------------------
// "Text Files (*.TXT)" -> "Text Files".
std::string plainLabel(const Filter& f) {
    const size_t open = f.label.rfind('('), close = f.label.find(')', open == std::string::npos ? 0 : open);
    if (open == std::string::npos || close == std::string::npos) return trim(f.label);
    const std::string inner = f.label.substr(open + 1, close - open - 1), rest = trim(f.label.substr(0, open) + f.label.substr(close + 1));
    return !rest.empty() && (wild(inner) || (!inner.empty() && inner[0] == '.')) ? rest : trim(f.label);
}

enum class Native { Unsupported, Cancelled, Done };
Native nativeDialog(const Request& q) {
    FileDialogReq r;
    r.save = q.save;
    r.multi = q.multi() && !q.save;
    r.mustExist = q.flags & OFN_FILEMUSTEXIST;
    r.promptOverwrite = q.flags & OFN_OVERWRITEPROMPT;
    r.title = text::toUtf8(q.title);
    r.defaultExt = text::toUtf8(q.defExt);
    // The name is shown the way the Mac knows it, not as its 8.3 alias, also when the document was deleted meanwhile.
    if (!q.name.empty()) {
        const auto host = wild(q.name) ? std::nullopt : vfs::toHost(joinPath(q.dir, q.name));
        r.initialName = host ? host->substr(host->rfind('/') + 1) : text::toUtf8(q.name);
    }
    // Programs that never chose a directory start in the Windows folder, where no documents live: let the
    // panel open where it was last.
    const std::string win = vfs::windowsDir();
    if (q.dirRequested || q.dir.compare(0, win.size(), win) != 0) r.initialHostDir = vfs::toHost(q.dir).value_or("");

    std::vector<int> back;                         // panel entry -> index into q.filters
    std::map<std::string, int> labels;
    for (const Filter& f : q.filters) labels[plainLabel(f)]++;
    auto add = [&](const std::string& label, const std::string& spec, int index) {
        FileDialogReq::Filter x;
        x.label = text::toUtf8(label);
        for (const std::string& s : split(spec, ";,")) x.patterns.push_back(text::toUtf8(s));
        r.filters.push_back(std::move(x));
        back.push_back(index);
    };
    if (!q.pattern.empty() && std::none_of(q.filters.begin(), q.filters.end(), [&](const Filter& f) { return text::icmp(f.spec, q.pattern) == 0; }))
        add(q.pattern, q.pattern, q.index);
    for (size_t i = 0; i < q.filters.size(); i++) {
        const std::string label = plainLabel(q.filters[i]);
        add(labels[label] > 1 ? q.filters[i].label : label, q.filters[i].spec, int(i));
    }
    for (size_t i = 0; i < back.size(); i++) {
        const bool byPattern = !q.pattern.empty() && text::icmp(i < r.filters.size() && back[i] >= 0 ? q.filters[size_t(back[i])].spec : "", q.pattern) == 0;
        if (byPattern) { r.filterIndex = int(i); break; }
        if (q.pattern.empty() && back[i] == q.index) { r.filterIndex = int(i); break; }
    }

    const Ask ask = [&](const std::string& s, u16 type) { return user::messageBox(q.owner, s, q.title.empty() ? (q.save ? "Save As" : "Open") : q.title, type); };
    for (;;) {
        r.owner = panelOwner(q.owner);
        if (!platform().fileDialog(r)) return Native::Unsupported;
        if (r.results.empty()) return Native::Cancelled;
        std::vector<std::string> files;
        bool ok = true;
        for (std::string host : r.results) {
            bool renamed = false;
            const size_t slash = host.rfind('/');
            if (q.save && !q.defExt.empty() && host.find('.', slash == std::string::npos ? 0 : slash) == std::string::npos) {
                host += "." + text::toUtf8(q.defExt.size() && q.defExt == text::upperStr(q.defExt) ? lowerStr(q.defExt) : q.defExt);
                renamed = true;
            }
            const std::string full = vfs::toDos(host);
            if (full.empty()) {
                ask(text::fromUtf8(host.substr(slash == std::string::npos ? 0 : slash + 1)) + " is in a place Windows programs cannot reach.", MB_OK | MB_ICONEXCLAMATION);
                ok = false;
                break;
            }
            // The save panel has asked about replacing the name it knew.
            ok = acceptable(q, full, renamed && (q.flags & OFN_OVERWRITEPROMPT), ask, nullptr);
            if (!ok) break;
            files.push_back(full);
        }
        if (!ok) {
            const std::string& h = r.results[0];
            if (const size_t s = h.rfind('/'); s != std::string::npos) { r.initialHostDir = h.substr(0, std::max<size_t>(s, 1)); if (q.save) r.initialName = h.substr(s + 1); }
            continue;
        }
        const int index = r.filterIndex >= 0 && r.filterIndex < int(back.size()) ? back[size_t(r.filterIndex)] : q.index;
        // The panel has no "read only" box. Programs that offer the choice get it for files they cannot write.
        const bool readOnly = !q.save && !(q.flags & OFN_HIDEREADONLY) && isReadOnly(files[0]);
        if (!store(q, files, index, readOnly)) return Native::Cancelled;
        if (!(q.flags & OFN_NOCHANGEDIR)) enterDir(dirOf(files[0]));
        return Native::Done;
    }
}

// ---- the emulated dialog -------------------------------------------------------------------------
class FileDialog : public Dialog {
public:
    explicit FileDialog(const Request& q) : q_(q), dir_(q.dir), filter_(q.index), spec_(q.currentSpec()) {
        Task* t = sched::cur();
        oldDrive_ = t->curDrive;
        for (int i = 0; i < 26; i++) oldDirs_.push_back(t->curDir[i]);
    }
    void restoreDirs() const {
        Task* t = sched::cur();
        t->curDrive = oldDrive_;
        for (size_t i = 0; i < 26; i++) t->curDir[i] = oldDirs_[i];
    }

    bool init() override {
        if (!q_.title.empty()) user::setWindowText(h, q_.title);
        if (!(q_.flags & OFN_SHOWHELP)) hide(pshHelp);
        if (q_.flags & OFN_HIDEREADONLY) hide(chx1);
        check(chx1, q_.flags & OFN_READONLY);
        hide(psh14);                               // "Network": the Finder connects to servers
        send(edt1, EM_LIMITTEXT, q_.multi() ? 2048 : 260);
        for (const Filter& f : q_.filters) sendStr(cmb1, CB_ADDSTRING, 0, f.label);
        if (q_.index >= 0) send(cmb1, CB_SETCURSEL, u16(q_.index)); else enable(cmb1, false);
        enterDir(dir_);
        dir_ = currentDir();
        fillDrives();
        showDir();
        setText(edt1, !q_.name.empty() ? lowerStr(q_.name) : specText());
        // A hook may move the focus here itself with SetFocus, which selects nothing. Typing has to replace the pattern.
        send(edt1, EM_SETSEL, 0, make32(0, 0x7FFF));
        return true;
    }

    void command(u16 id, u16 code) override {
        switch (id) {
        case IDOK: ok(); break;
        case edt1:
            if (code == EN_CHANGE && !setting_) dirPicked_ = false;
            break;
        case lst1:
            if (code == LBN_SELCHANGE) fileSelected();
            else if (code == LBN_DBLCLK) { dirPicked_ = false; ok(); }
            break;
        case lst2:
            if (code == LBN_SELCHANGE) { dirPicked_ = true; notify(lst2, u16(send(lst2, LB_GETCURSEL)), CD_LBSELCHANGE); }
            else if (code == LBN_DBLCLK) openSelectedDir();
            break;
        case cmb1:
            if (code == CBN_SELCHANGE) {
                const s16 i = s16(send(cmb1, CB_GETCURSEL));
                if (i < 0 || size_t(i) >= q_.filters.size()) break;
                filter_ = i;
                typed_.clear();
                spec_ = q_.filters[size_t(i)].spec.empty() ? kAll : q_.filters[size_t(i)].spec;
                fillFiles();
                put(nameForFilter());
                notify(cmb1, u16(i), CD_LBSELCHANGE);
            }
            break;
        case cmb2:
            if (code == CBN_SELCHANGE) {
                const s16 i = s16(send(cmb2, CB_GETCURSEL));
                if (i < 0 || size_t(i) >= drives_.size()) break;
                changeDir(vfs::fullPath(std::string(1, char('A' + drives_[size_t(i)])) + ":"));
                notify(cmb2, u16(i), CD_LBSELCHANGE);
            }
            break;
        default: break;
        }
    }

    u16 message(u16 msg, u16 wp, u32 lp) override {
        if (msg == WM_MEASUREITEM && mem::valid(FarPtr(lp), 14, true)) {
            mem::wr16(FarPtr(lp) + 8, 17);
            return 1;
        }
        if (msg == WM_DRAWITEM && mem::valid(FarPtr(lp), 26)) { draw(FarPtr(lp)); return 1; }
        return 0;
    }

private:
    Request q_;
    std::string dir_;                              // full DOS path, also the current directory
    int filter_;
    std::string spec_, typed_;                     // patterns shown; typed_ = entered by the user
    std::vector<int> drives_;
    size_t dirDepth_ = 0;                          // entries of lst2 above the subdirectories
    bool dirPicked_ = false, setting_ = false;
    u16 selCount_ = 0;
    u8 oldDrive_ = 0;
    std::vector<std::string> oldDirs_;

    std::string specText() const { return lowerStr(spec_); }
    // A name typed for saving keeps its base and takes over the new type's extension; otherwise the pattern.
    std::string nameForFilter() const {
        const std::string now = trim(text(edt1)), first = split(spec_ + ";", ";,")[0];
        if (!q_.save || now.empty() || wild(now)) return specText();
        if (first.size() < 3 || first.compare(0, 2, "*.") != 0 || wild(std::string_view(first).substr(2))) return now;
        const size_t dot = now.rfind('.');
        return (dot == std::string::npos || dot < leafPos(now) ? now : now.substr(0, dot)) + lowerStr(first.substr(1));
    }
    void put(const std::string& s) { setting_ = true; setText(edt1, s); setting_ = false; }
    void notify(u16 id, u16 index, u16 what) { if (hook && alive()) callHook(registered("commdlg_LBSelChangedNotify"), id, make32(index, what)); }

    // ---- lists
    void fillDrives() {
        send(cmb2, CB_RESETCONTENT);
        drives_.clear();
        for (int d = 0; d < 26; d++) {
            if (!vfs::driveMounted(d)) continue;
            drives_.push_back(d);
            std::string label = lowerStr(dos::volumeLabel(d)), s = std::string(1, char('a' + d)) + ":";
            if (!label.empty()) s += " [" + label + "]";
            sendStr(cmb2, CB_INSERTSTRING, 0xFFFF, s);
        }
    }
    void fillFiles() {
        const HWND16 l = item(lst1);
        if (!l) return;
        user::sendMsg(l, WM_SETREDRAW, 0, 0);
        user::sendMsg(l, LB_RESETCONTENT, 0, 0);
        std::set<std::string> seen;
        for (const std::string& s : split(spec_, ";, ")) {
            dos::FindState st;
            dos::FindData d;
            for (bool more = dos::findFirst(joinPath(dir_, s), 0, st, d); more; more = dos::findNext(st, d))
                if (!(d.info.attr & (dos::kDirectory | dos::kLabel))) seen.insert(lowerStr(d.name));
        }
        for (const std::string& n : seen) user::sendMsgStr(l, LB_ADDSTRING, 0, n);
        user::sendMsg(l, WM_SETREDRAW, 1, 0);
        user::invalidate(l, nullptr, true);
        selCount_ = 0;
    }
    std::string fitted(const std::string& path) const {        // "c:\...\last" when too wide for the line
        const HWND16 s = item(stc1);
        user::Wnd* w = user::wnd(s);
        if (!w) return path;
        const int width = w->client.w();
        user::CtlDC dc(s, u16(user::sendMsg(s, WM_GETFONT, 0, 0)));
        auto fits = [&](const std::string& x) { int cx = 0, cy = 0; gdi::textExtent(dc, x, cx, cy); return cx <= width; };
        if (fits(path)) return path;
        for (size_t p = path.find('\\', 3); p != std::string::npos; p = path.find('\\', p + 1))
            if (std::string x = path.substr(0, 3) + "..." + path.substr(p); fits(x)) return x;
        return user::ellipsize(dc, path, width);
    }
    void showDir() {
        setText(stc1, fitted(lowerStr(dir_)));
        for (size_t i = 0; i < drives_.size(); i++) if (drives_[i] == dir_[0] - 'A') send(cmb2, CB_SETCURSEL, u16(i));
        fillFiles();
        const HWND16 l = item(lst2);
        if (!l) return;
        user::sendMsg(l, WM_SETREDRAW, 0, 0);
        user::sendMsg(l, LB_RESETCONTENT, 0, 0);
        std::vector<std::string> path = {lowerStr(dir_.substr(0, 3))};
        for (const std::string& c : split(std::string_view(dir_).substr(3), "\\")) path.push_back(lowerStr(c));
        for (const std::string& c : path) user::sendMsgStr(l, LB_INSERTSTRING, 0xFFFF, c);
        dirDepth_ = path.size();
        std::set<std::string> subs;
        dos::FindState st;
        dos::FindData d;
        for (bool more = dos::findFirst(joinPath(dir_, kAll), dos::kDirectory | dos::kLinks, st, d); more; more = dos::findNext(st, d))
            if ((d.info.attr & dos::kDirectory) && d.name[0] != '.') subs.insert(lowerStr(d.name));
        for (const std::string& s : subs) user::sendMsgStr(l, LB_INSERTSTRING, 0xFFFF, s);
        user::sendMsg(l, LB_SETCURSEL, u16(dirDepth_ - 1), 0);
        user::sendMsg(l, LB_SETTOPINDEX, u16(dirDepth_ > 3 ? dirDepth_ - 3 : 0), 0);
        user::sendMsg(l, WM_SETREDRAW, 1, 0);
        user::invalidate(l, nullptr, true);
        dirPicked_ = false;
    }
    bool changeDir(const std::string& path) {
        const std::string full = vfs::fullPath(path);
        if (!dos::isDir(full)) { ask("The folder " + full + " cannot be opened.", MB_OK | MB_ICONEXCLAMATION); if (alive()) showDir(); return false; }
        enterDir(full);
        dir_ = currentDir();
        showDir();
        return true;
    }
    void openSelectedDir() {
        const s16 i = s16(send(lst2, LB_GETCURSEL));
        dirPicked_ = false;
        if (i < 0) return;
        std::string to;
        if (size_t(i) < dirDepth_) {
            to = dir_.substr(0, 3);
            const auto parts = split(std::string_view(dir_).substr(3), "\\");
            for (size_t k = 0; k < size_t(i) && k < parts.size(); k++) to = joinPath(to, parts[k]);
        } else {
            to = joinPath(dir_, itemText(lst2, LB_GETTEXT, u16(i)));
        }
        if (changeDir(to) && alive()) {
            put(specText());
            notify(lst2, u16(i), CD_LBSELCHANGE);
        }
    }
    void fileSelected() {
        dirPicked_ = false;
        const HWND16 l = item(lst1);
        user::Wnd* w = user::wnd(l);
        if (!w) return;
        if (!(w->style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL))) {
            const s16 i = s16(user::sendMsg(l, LB_GETCURSEL, 0, 0));
            if (i < 0) return;
            put(itemText(lst1, LB_GETTEXT, u16(i)));
            notify(lst1, u16(i), CD_LBSELCHANGE);
            return;
        }
        const u16 n = u16(user::sendMsg(l, LB_GETCOUNT, 0, 0));
        std::string s;
        u16 count = 0;
        for (u16 i = 0; i < n; i++)
            if (s16(user::sendMsg(l, LB_GETSEL, i, 0)) > 0) { s += (s.empty() ? "" : " ") + itemText(lst1, LB_GETTEXT, i); count++; }
        put(count ? s : specText());
        const u16 caret = u16(user::sendMsg(l, LB_GETCARETINDEX, 0, 0));
        const u16 before = selCount_;
        selCount_ = count;
        if (!count) notify(lst1, 0xFFFF, CD_LBSELNOITEMS);
        else notify(lst1, caret, count == 1 ? CD_LBSELCHANGE : count > before ? CD_LBSELADD : CD_LBSELSUB);
    }

    // ---- OK
    s16 ask(const std::string& s, u16 type) const { return user::messageBox(h, s, alive() ? user::windowText(h) : "", type); }

    // Full DOS path of what the user typed; long names are fine because the disk has them as well.
    std::string resolveName(const std::string& typed) const {
        const std::string leaf = leafOf(typed), dirPart = typed.substr(0, leafPos(typed));
        const std::string dir = dirPart.empty() ? dir_ : vfs::fullPath(dirPart);
        if (vfs::valid83(text::upperStr(leaf))) return joinPath(dir, text::upperStr(leaf));
        const auto host = vfs::toHost(dir);
        if (!host) return joinPath(dir, text::upperStr(leaf));
        const std::string full = vfs::toDos((*host == "/" ? "" : *host) + "/" + text::toUtf8(leaf));
        return full.empty() ? joinPath(dir, text::upperStr(leaf)) : full;
    }
    void ok() {
        if (user::focus() == item(lst2) || dirPicked_) { openSelectedDir(); return; }
        const std::string all = trim(text(edt1));
        if (all.empty()) return;
        std::vector<std::string> names = q_.multi() && all.find('"') == std::string::npos ? split(all, " ") : std::vector<std::string>{all};
        for (std::string& n : names) {
            if (n.size() >= 2 && n.front() == '"' && n.back() == '"') n = n.substr(1, n.size() - 2);
            std::replace(n.begin(), n.end(), '/', '\\');
        }
        if (names.size() == 1 && navigate(names[0])) return;

        std::vector<std::string> files;
        const Ask asker = [this](const std::string& s, u16 type) { return ask(s, type); };
        for (const std::string& n : names) {
            if (!(q_.flags & OFN_NOVALIDATE) && (hasIllegalChars(n) || leafOf(n).empty() || leafOf(n).find(':') != std::string::npos)) {
                ask(n + " is not a valid file name.", MB_OK | MB_ICONEXCLAMATION);
                if (alive()) focusOn(edt1);
                return;
            }
            std::string full = resolveName(n);
            const std::string leaf = leafOf(n);
            if (!q_.defExt.empty() && leaf.find('.') == std::string::npos && (q_.save || !dos::exists(full))) full = resolveName(n + "." + q_.defExt);
            else if (leaf.size() > 1 && leaf.back() == '.' && std::count(leaf.begin(), leaf.end(), '.') == 1) full = resolveName(n.substr(0, n.size() - 1));
            const bool good = acceptable(q_, full, q_.save && (q_.flags & OFN_OVERWRITEPROMPT), asker, [this](const std::string& path) {
                if (!hook) return int(OFN_SHAREWARN);
                api::Scratch s{std::string_view(path)};
                return int(lo16(callHook(registered("commdlg_ShareViolation"), 0, s.ptr().v)));
            });
            if (!alive()) return;
            if (!good) { focusOn(edt1); return; }
            files.push_back(full);
        }
        storeCustomFilter(q_, typed_);
        if (!store(q_, files, filter_, item(chx1) && checked(chx1))) { end(0); return; }
        if (hook && lo16(callHook(registered("commdlg_FileNameOK"), 0, params.v))) return;
        if (alive()) end(1);
    }
    // Patterns and directories change the lists instead of closing the dialog.
    bool navigate(const std::string& name) {
        if (wild(name)) {
            const std::string dir = name.substr(0, leafPos(name));
            if (!dir.empty() && !changeDir(dir)) return true;
            if (!alive()) return true;
            spec_ = typed_ = text::upperStr(leafOf(name));
            fillFiles();
        } else {
            const std::string full = vfs::fullPath(name);
            if (hasIllegalChars(name) || !dos::isDir(full)) return false;
            changeDir(full);
            if (!alive()) return true;
        }
        put(specText());
        focusOn(edt1);
        return true;
    }

    // ---- owner-drawn lists
    void draw(FarPtr d) const {
        const u16 id = mem::rd16(d + 2), index = mem::rd16(d + 4);
        if (id != lst2 && id != cmb2) { drawEntry(d); return; }
        using shell::MacIcon;
        MacIcon icon = MacIcon::HardDisk;
        int indent = 0;
        if (id == lst2) {
            indent = int(std::min({size_t(index), dirDepth_, size_t(8)})) * 8;
            icon = index == 0 ? MacIcon::HardDisk : size_t(index) < dirDepth_ ? MacIcon::OpenFolder : MacIcon::Folder;
        }
        static std::map<std::pair<int, int>, HostImage> cache;
        const int px = 16 * std::max(1, platform().scale());
        HostImage& img = cache[{int(icon), px}];
        if (!img) img = shell::macIcon(icon, px);
        drawEntry(d, &img, indent);
    }
};

std::vector<u8> fileTemplate(bool save, bool multi) {
    user::DlgBuilder b(save ? "Save As" : "Open", 0, 0, 288, 146, kDialogStyle);
    b.font(8, "MS Sans Serif")
        .item("STATIC", "File &Name:", stc3, 8, 7, 92, 9, SS_LEFT | WS_GROUP)
        .item("EDIT", "", edt1, 8, 17, 96, 12, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP | WS_GROUP)
        .item("LISTBOX", "", lst1, 8, 34, 96, 74, LBS_NOTIFY | LBS_SORT | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_BORDER | WS_TABSTOP | (multi ? LBS_EXTENDEDSEL : 0u))
        .item("STATIC", "&Folders:", 0xFFFF, 114, 7, 100, 9, SS_LEFT | WS_GROUP)
        .item("STATIC", "", stc1, 114, 18, 106, 10, SS_LEFT | SS_NOPREFIX | WS_GROUP)
        .item("LISTBOX", "", lst2, 114, 34, 106, 74, LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_BORDER | WS_TABSTOP)
        .item("STATIC", save ? "Save File as &Type:" : "List Files of &Type:", stc2, 8, 113, 96, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb1, 8, 124, 96, 80, CBS_DROPDOWNLIST | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("STATIC", "Dri&ves:", stc4, 114, 113, 106, 9, SS_LEFT | WS_GROUP)
        .item("COMBOBOX", "", cmb2, 114, 124, 106, 80, CBS_DROPDOWNLIST | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "OK", IDOK, 230, 8, 50, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP)
        .item("BUTTON", "Cancel", IDCANCEL, 230, 26, 50, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Help", pshHelp, 230, 48, 50, 14, BS_PUSHBUTTON | WS_TABSTOP)
        .item("BUTTON", "&Read Only", chx1, 230, 72, 54, 11, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP);
    return b.build();
}

u16 fileName(FarPtr lp, bool save) {
    if (!checkStruct(lp, ofn::kSize)) return 0;
    const FarPtr file = mem::rdFar(lp + ofn::kFile);
    if (file && (!guest::room(file, 1) || !mem::rd32(lp + ofn::kMaxFile))) { setError(CDERR_INITIALIZATION); return 0; }
    const u32 flags = mem::rd32(lp + ofn::kFlags);
    Custom c;
    c.owner = mem::rd16(lp + ofn::kOwner);
    c.params = lp;
    c.enableHook = flags & OFN_ENABLEHOOK;
    c.byName = flags & OFN_ENABLETEMPLATE;
    c.byHandle = flags & OFN_ENABLETEMPLATEHANDLE;
    c.hook = mem::rdFar(lp + ofn::kHook);
    c.inst = c.templateHandle = mem::rd16(lp + ofn::kInst);
    c.templateName = mem::rdFar(lp + ofn::kTemplate);
    if (!checkCustom(c)) return 0;
    if (!(flags & OFN_NOVALIDATE) && hasIllegalChars(guest::str(file))) { setError(FNERR_INVALIDFILENAME); return 0; }

    const Request q(lp, save);
    if (!c.any()) {
        if (flags & OFN_SHOWHELP) LOG("commdlg", "the Mac panel has no Help button");
        const Native r = nativeDialog(q);
        if (r != Native::Unsupported) return r == Native::Done;
    }
    auto d = std::make_shared<FileDialog>(q);
    const u16 r = runModal(d, c, fileTemplate(save, q.multi()), save ? kFileSaveProc : kFileOpenProc);
    if (mem::rd32(lp + ofn::kFlags) & OFN_NOCHANGEDIR) d->restoreDirs();
    return r != 0;
}
}  // namespace
u16 GetOpenFileName(FarPtr lp) { return fileName(lp, false); }
u16 GetSaveFileName(FarPtr lp) { return fileName(lp, true); }
}  // namespace commdlg
