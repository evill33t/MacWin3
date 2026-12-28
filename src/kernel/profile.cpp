// INI files. The parsed text of each file is cached and re-read when the file changed on disk; writes
// go through at once with an atomic replacement, keeping comments, blank lines and order.
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <limits.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>

#include "common/log.h"
#include "kernel/dosfs.h"
#include "kernel/hostinfo.h"

namespace kernel {
namespace {

struct Ini {
    bool exists = false;
    bool unreadable = false;               // there, but nobody knows what is in it: must not be replaced
    timespec mtime{};
    off_t size = -1;
    ino_t ino = 0;
    std::string eol = "\r\n";
    std::vector<std::string> lines;
};
std::recursive_mutex& g_mu = vfs::mutex(); // the platform layer may read settings on the main thread
std::map<std::string, Ini> g_files;        // by host path

std::string_view trim(std::string_view s) {
    while (!s.empty() && u8(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && u8(s.back()) <= ' ') s.remove_suffix(1);
    return s;
}
std::optional<std::string_view> sectionName(std::string_view line) {
    line = trim(line);
    if (line.empty() || line[0] != '[') return std::nullopt;
    size_t e = line.find(']');
    return trim(line.substr(1, e == std::string_view::npos ? std::string_view::npos : e - 1));
}
// Key of a "key=value" line; empty for comments, blank lines and lines without '='.
std::string_view keyName(std::string_view line) {
    size_t eq = line.find('=');
    if (eq == std::string_view::npos) return {};
    std::string_view k = trim(line.substr(0, eq));
    return !k.empty() && k[0] == ';' ? std::string_view() : k;
}

Ini& load(const std::string& host) {
    Ini& f = g_files[host];
    struct stat st;
    if (stat(host.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) { f = Ini{}; return f; }
    // FAT volumes have time stamps of two seconds and give a new file the number of the one it replaces.
    const bool coarse = st.st_mtimespec.tv_nsec == 0 && time(nullptr) - st.st_mtimespec.tv_sec < 4;
    if (f.exists && !coarse && f.size == st.st_size && f.ino == st.st_ino && f.mtime.tv_sec == st.st_mtimespec.tv_sec &&
        f.mtime.tv_nsec == st.st_mtimespec.tv_nsec) return f;
    std::string raw;
    int fd = ::open(host.c_str(), O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : 1;
    while (fd >= 0) {
        char buf[16384];
        n = ::read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        raw.append(buf, size_t(n));
    }
    if (fd >= 0) ::close(fd);
    f = Ini{};
    f.exists = true;
    if (n < 0) { f.unreadable = true; return f; }
    f.mtime = st.st_mtimespec;
    f.size = st.st_size;
    f.ino = st.st_ino;
    if (raw.find('\n') != std::string::npos && raw.find("\r\n") == std::string::npos) f.eol = "\n";
    while (!raw.empty() && raw.back() == 0x1A) raw.pop_back();
    for (size_t i = 0; i < raw.size();) {
        size_t e = raw.find('\n', i);
        if (e == std::string::npos) e = raw.size();
        size_t len = e - i;
        if (len && raw[i + len - 1] == '\r') len--;
        f.lines.push_back(raw.substr(i, len));
        i = e + 1;
    }
    return f;
}

bool store(const std::string& hostPath, const std::string& hostDir, Ini& f) {
    char resolved[PATH_MAX];
    std::string target = realpath(hostPath.c_str(), resolved) ? resolved : hostPath;   // keep links intact
    std::string text;
    for (const std::string& l : f.lines) { text += l; text += f.eol; }
    struct stat st;
    mode_t mode = stat(target.c_str(), &st) == 0 ? st.st_mode & 07777 : 0644;
    if (!(mode & 0200)) return dos::fail(dos::kAccessDenied);
    // The leading dot hides the temporary from the guest's directory listings.
    std::string tmp = target.substr(0, target.rfind('/') + 1) + ".macwin3-ini-XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) return dos::fail(dos::fromErrno(errno));
    size_t done = 0;
    while (done < text.size()) {
        ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += size_t(n);
    }
    fchmod(fd, mode);
    dos::writeMetadata(tmp, dos::readMetadata(target));
    bool ok = ::close(fd) == 0 && done == text.size() && ::rename(tmp.c_str(), target.c_str()) == 0;
    if (!ok) { unlink(tmp.c_str()); return dos::fail(dos::kAccessDenied); }
    vfs::changed(hostDir);
    if (stat(hostPath.c_str(), &st) == 0) {
        f.exists = true;
        f.mtime = st.st_mtimespec;
        f.size = st.st_size;
        f.ino = st.st_ino;
    }
    return true;
}

// [first, last) lines after the header of a section; false when the section does not exist.
bool findSection(const Ini& f, std::string_view name, size_t& first, size_t& last) {
    name = trim(name);
    for (size_t i = 0; i < f.lines.size(); i++) {
        auto s = sectionName(f.lines[i]);
        if (!s || text::icmp(*s, name) != 0) continue;
        first = i + 1;
        for (last = first; last < f.lines.size() && !sectionName(f.lines[last]); last++) {}
        return true;
    }
    return false;
}
std::optional<size_t> findKey(const Ini& f, size_t first, size_t last, std::string_view key) {
    key = trim(key);
    if (key.empty()) return std::nullopt;
    for (size_t i = first; i < last; i++) if (text::icmp(keyName(f.lines[i]), key) == 0) return i;
    return std::nullopt;
}
}  // namespace

std::string profilePath(std::string_view file) {
    file = trim(file);
    if (file.empty()) return vfs::windowsDir() + "\\WIN.INI";
    if (file.find_first_of("\\/:") != std::string_view::npos) return vfs::fullPath(file);
    return vfs::fullPath(vfs::windowsDir() + "\\" + std::string(file));
}

std::string profileQuery(const char* section, const char* key, std::string_view file, bool& found) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    found = false;
    vfs::Resolved r = vfs::resolve(profilePath(file));
    if (r.err || !r.exists) return {};
    const Ini& f = load(r.host);
    std::string out;
    if (!section) {
        for (const std::string& l : f.lines) if (auto s = sectionName(l)) { out += *s; out += '\0'; found = true; }
        return out;
    }
    size_t a, b;
    if (!findSection(f, section, a, b)) return {};
    if (!key) {
        found = true;
        for (size_t i = a; i < b; i++) if (auto k = keyName(f.lines[i]); !k.empty()) { out += k; out += '\0'; }
        return out;
    }
    auto line = findKey(f, a, b, key);
    if (!line) return {};
    found = true;
    std::string_view v = f.lines[*line];
    v = trim(v.substr(v.find('=') + 1));
    if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
    return std::string(v);
}

std::string profileString(std::string_view section, std::string_view key, std::string_view def, std::string_view file) {
    bool found;
    std::string v = profileQuery(std::string(section).c_str(), std::string(key).c_str(), file, found);
    return found ? v : std::string(def);
}

int profileInt(std::string_view section, std::string_view key, int def, std::string_view file) {
    bool found;
    std::string v = profileQuery(std::string(section).c_str(), std::string(key).c_str(), file, found);
    if (!found || v.empty()) return def;
    size_t i = 0;
    bool neg = v[0] == '-';
    if (neg || v[0] == '+') i++;
    u32 n = 0;
    while (i < v.size() && v[i] >= '0' && v[i] <= '9') n = n * 10 + u32(v[i++] - '0');
    return neg ? -int(n) : int(n);
}

bool writeProfileString(std::string_view section, const char* key, const char* value, std::string_view file) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    vfs::Resolved r = vfs::resolve(profilePath(file));
    if (r.err || r.root) return dos::fail(dos::kPathNotFound);
    section = trim(section);
    if (section.empty()) return false;
    vfs::FolderLock lock(r.hostDir);       // all MacWin3 apps share WIN.INI
    Ini& f = load(r.host);
    if (f.unreadable) return dos::fail(dos::kAccessDenied);
    std::vector<std::string> before = f.lines;
    size_t a = 0, b = 0;
    bool have = findSection(f, section, a, b);
    if (!key) {
        if (have) f.lines.erase(f.lines.begin() + long(a) - 1, f.lines.begin() + long(b));
    } else {
        std::string k(trim(key));
        if (k.empty()) return false;
        auto line = have ? findKey(f, a, b, k) : std::nullopt;
        if (!value) {
            if (line) f.lines.erase(f.lines.begin() + long(*line));
        } else {
            std::string v(value);
            for (char& c : v) if (c == '\r' || c == '\n') c = ' ';
            if (line) {
                std::string& l = f.lines[*line];
                l = l.substr(0, l.find('=') + 1) + v;
            } else if (have) {
                size_t at = b;     // behind the last line in use, before the blank lines separating sections
                while (at > a && trim(f.lines[at - 1]).empty()) at--;
                f.lines.insert(f.lines.begin() + long(at), k + "=" + v);
            } else {
                if (!f.lines.empty() && !trim(f.lines.back()).empty()) f.lines.emplace_back();
                f.lines.push_back("[" + std::string(section) + "]");
                f.lines.push_back(k + "=" + v);
            }
        }
    }
    if (f.lines == before) return true;
    if (store(r.host, r.hostDir, f)) return true;
    f.lines = std::move(before);
    return false;
}

void flushProfiles() {
    // Writes are already on disk; dropping the cache is all WriteOutProfiles still has to do.
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    g_files.clear();
}

// ---- initial files -------------------------------------------------------------------------------
namespace {
struct Region { const char* iso; int phone; const char* name; const char* locale; };
constexpr Region kRegions[] = {
    {"US", 1, "United States", "en_US"}, {"CA", 2, "Canada", "en_CA"}, {"NL", 31, "Netherlands", "nl_NL"},
    {"BE", 32, "Belgium", "nl_BE"}, {"FR", 33, "France", "fr_FR"}, {"ES", 34, "Spain", "es_ES"},
    {"HU", 36, "Hungary", "hu_HU"}, {"IT", 39, "Italy", "it_IT"}, {"RO", 40, "Romania", "ro_RO"},
    {"CH", 41, "Switzerland", "de_CH"}, {"CZ", 42, "Czech Republic", "cs_CZ"}, {"AT", 43, "Austria", "de_AT"},
    {"GB", 44, "United Kingdom", "en_GB"}, {"DK", 45, "Denmark", "da_DK"}, {"SE", 46, "Sweden", "sv_SE"},
    {"NO", 47, "Norway", "nb_NO"}, {"PL", 48, "Poland", "pl_PL"}, {"DE", 49, "Germany", "de_DE"},
    {"MX", 52, "Mexico", "es_MX"}, {"BR", 55, "Brazil", "pt_BR"}, {"AU", 61, "Australia", "en_AU"},
    {"NZ", 64, "New Zealand", "en_NZ"}, {"JP", 81, "Japan", "ja_JP"}, {"KR", 82, "Korea", "ko_KR"},
    {"CN", 86, "China", "zh_CN"}, {"TR", 90, "Turkey", "tr_TR"}, {"IN", 91, "India", "en_IN"},
    {"PT", 351, "Portugal", "pt_PT"}, {"LU", 352, "Luxembourg", "fr_LU"}, {"IE", 353, "Ireland", "en_IE"},
    {"IS", 354, "Iceland", "is_IS"}, {"FI", 358, "Finland", "fi_FI"}, {"GR", 30, "Greece", "el_GR"},
    {"RU", 7, "Russia", "ru_RU"}, {"IL", 972, "Israel", "he_IL"}};

std::string languageCode(const std::string& lang, const std::string& region) {
    if (lang == "en") return region == "US" ? "enu" : "eng";
    if (lang == "de") return region == "CH" ? "des" : region == "AT" ? "dea" : "deu";
    if (lang == "fr") return region == "CA" ? "frc" : region == "BE" ? "frb" : region == "CH" ? "frs" : "fra";
    if (lang == "es") return region == "MX" ? "esm" : "esn";
    if (lang == "pt") return region == "BR" ? "ptb" : "ptg";
    static const std::pair<const char*, const char*> kMap[] = {
        {"it", "ita"}, {"nl", "nld"}, {"sv", "sve"}, {"da", "dan"}, {"nb", "nor"}, {"no", "nor"}, {"nn", "non"}, {"fi", "fin"},
        {"is", "isl"}, {"pl", "plk"}, {"cs", "csy"}, {"hu", "hun"}, {"tr", "trk"}, {"el", "ell"}, {"ru", "rus"}};
    for (auto& [k, v] : kMap) if (lang == k) return v;
    return "enu";
}

// ICU pattern -> Windows picture string.
std::string datePicture(const std::string& utf8) {
    std::string in = text::fromUtf8(utf8), out;
    bool quoted = false;
    for (size_t i = 0; i < in.size();) {
        char c = in[i];
        size_t n = 1;
        while (i + n < in.size() && in[i + n] == c) n++;
        if (c == '\'') { quoted = !quoted; out += c; i++; continue; }
        if (quoted) { out += c; i++; continue; }
        i += n;
        switch (c) {
            case 'y': case 'u': out += n == 2 ? "yy" : "yyyy"; break;
            case 'M': case 'L': out.append(std::min<size_t>(n, 4), 'M'); break;
            case 'd': out.append(std::min<size_t>(n, 2), 'd'); break;
            case 'E': case 'e': case 'c': out += n >= 4 ? "dddd" : "ddd"; break;
            case 'G': case '?': break;
            default: out.append(n, c == char(0xA0) ? ' ' : c);
        }
    }
    return std::string(trim(out));
}
std::string single(const std::string& utf8, const char* def) {     // separators are one character in Windows
    std::string s = text::fromUtf8(utf8);
    if (s.empty() || s[0] == '?') return def;
    if (s[0] == char(0xA0)) return " ";
    if (s[0] == char(0x92)) return "'";
    return s.substr(0, 1);
}
std::string quoteBlank(const std::string& s) { return !s.empty() && (s.front() == ' ' || s.back() == ' ') ? "\"" + s + "\"" : s; }

// Short texts of a locale in the letters Windows has: the original, a transliteration, or the substitute.
std::string inLetters(const std::string& utf8, const std::string& substitute) {
    std::string s = text::fromUtf8(utf8);
    if (s.find('?') != std::string::npos) s = hostinfo::toAscii(utf8);
    std::erase(s, '!');                    // separates the fields in CONTROL.INF
    return s.empty() ? substitute : s;
}
// Characters between the parts of a date can be words of a language Windows cannot write. Without them the
// parts would run together.
std::string longPicture(const std::string& utf8) {
    if (text::fromUtf8(utf8).find('?') == std::string::npos) return datePicture(utf8);
    size_t first = utf8.find_first_of("Mdy");
    return first != std::string::npos && utf8[first] == 'y' ? "dddd, yyyy MMMM d" : "dddd, d MMMM yyyy";
}

// The settings of WIN.INI [intl] that follow from a Mac locale.
struct Intl {
    std::string shortDate, longDate, dateSep = "/", timeSep = ":", currency, am, pm;
    int order = 0, curr = 0, negCurr = 0, digits = 2;
    bool h24 = false, hourZero = false;
};
Intl intlOf(const hostinfo::Locale& l) {
    Intl r;
    std::string& shortDate = r.shortDate, & sep = r.dateSep, & timeSep = r.timeSep;
    shortDate = datePicture(l.shortDate);
    r.longDate = longPicture(l.longDate);
    size_t first = shortDate.find_first_of("Mdy");
    r.order = first == std::string::npos || shortDate[first] == 'M' ? 0 : shortDate[first] == 'd' ? 1 : 2;
    if (first != std::string::npos)
        if (size_t e = shortDate.find_first_not_of("Mdy", first); e != std::string::npos && shortDate[e] != '\'') sep = shortDate.substr(e, 1);
    size_t hour = l.shortTime.find_first_of("Hhk");
    r.h24 = hour != std::string::npos && l.shortTime[hour] != 'h';
    r.hourZero = hour != std::string::npos && hour + 1 < l.shortTime.size() && l.shortTime[hour + 1] == l.shortTime[hour];
    if (hour != std::string::npos)
        if (size_t e = l.shortTime.find_first_not_of("Hhk", hour); e != std::string::npos && u8(l.shortTime[e]) < 0x80 && l.shortTime[e] != 'm') timeSep = l.shortTime.substr(e, 1);
    r.currency = inLetters(l.currency, l.currencyCode);
    r.curr = (l.currencyAfter ? 1 : 0) + (l.currencySpace ? 2 : 0);
    static const int kNegative[] = {0, 5, 9, 8};      // ($1) / -1$ / -$ 1 / -1 $
    r.negCurr = kNegative[r.curr];
    r.digits = std::clamp(l.currencyDigits, 0, 9);
    if (!r.h24) {
        r.am = inLetters(l.am, "AM").substr(0, 8);
        r.pm = inLetters(l.pm, "PM").substr(0, 8);
    }
    return r;
}
}  // namespace

std::string defaultWinIni() {
    const hostinfo::Locale l = hostinfo::locale();
    const Intl in = intlOf(l);
    const Region* reg = &kRegions[0];
    for (const Region& r : kRegions) if (l.region == r.iso) reg = &r;
    std::string o;
    auto line = [&](const std::string& s) { o += s; o += "\r\n"; };
    auto num = [&](const char* k, int v) { line(std::string(k) + "=" + std::to_string(v)); };
    line("[windows]");
    line("load=");
    line("run=");
    line("Beep=yes");
    line("Spooler=yes");
    line("NullPort=None");
    line("BorderWidth=1");
    line("CursorBlinkRate=530");
    line("DoubleClickSpeed=500");
    line("KeyboardSpeed=31");
    line("KeyboardDelay=1");
    line("Programs=com exe bat pif");
    line("Documents=");
    line("DeviceNotSelectedTimeout=15");
    line("TransmissionRetryTimeout=45");
    line("ScreenSaveActive=0");
    line("ScreenSaveTimeOut=600");
    line("CoolSwitch=1");
    line("");
    line("[Desktop]");
    line("Pattern=(None)");
    line("Wallpaper=(None)");
    line("TileWallpaper=0");
    line("GridGranularity=0");
    line("IconSpacing=75");
    line("");
    line("[intl]");
    line("sLanguage=" + languageCode(l.language, l.region));
    line(std::string("sCountry=") + reg->name);
    num("iCountry", reg->phone);
    num("iDate", in.order);
    num("iTime", in.h24);
    num("iTLZero", in.hourZero);
    num("iCurrency", in.curr);
    num("iCurrDigits", in.digits);
    num("iNegCurr", in.negCurr);
    num("iLzero", 1);
    num("iDigits", 2);
    num("iMeasure", l.metric ? 0 : 1);
    line("s1159=" + in.am);
    line("s2359=" + in.pm);
    line("sCurrency=" + in.currency);
    line("sThousand=" + quoteBlank(single(l.thousand, ",")));
    line("sDecimal=" + single(l.decimal, "."));
    line("sDate=" + in.dateSep);
    line("sTime=" + in.timeSep);
    line("sList=" + l.list);
    line("sShortDate=" + in.shortDate);
    line("sLongDate=" + in.longDate);
    line("");
    line("[extensions]");
    static const std::pair<const char*, const char*> kExt[] = {
        {"txt", "notepad.exe"}, {"ini", "notepad.exe"}, {"wri", "write.exe"}, {"bmp", "pbrush.exe"}, {"pcx", "pbrush.exe"},
        {"crd", "cardfile.exe"}, {"cal", "calendar.exe"}, {"trm", "terminal.exe"}, {"rec", "recorder.exe"}, {"hlp", "winhelp.exe"}};
    for (auto& [ext, app] : kExt) line(std::string(ext) + "=" + app + " ^." + ext);
    line("");
    line("[ports]");
    for (const char* p : {"LPT1:", "LPT2:", "LPT3:"}) line(std::string(p) + "=");
    for (const char* p : {"COM1:", "COM2:", "COM3:", "COM4:"}) line(std::string(p) + "=9600,n,8,1,x");
    line("FILE:=");
    line("");
    line("[fonts]");
    for (const char* f : {"Arial", "Courier New", "Times New Roman", "Symbol", "Wingdings"}) {
        std::string file(f);
        std::erase(file, ' ');
        line(std::string(f) + " (TrueType)=" + text::upperStr(file).substr(0, 8) + ".FOT");
    }
    line("");
    line("[FontSubstitutes]");
    line("Helv=MS Sans Serif");
    line("Tms Rmn=MS Serif");
    line("Helvetica=Arial");
    line("Times=Times New Roman");
    line("");
    line("[TrueType]");
    line("TTEnable=1");
    line("");
    line("[mci extensions]");
    line("wav=waveaudio");
    line("mid=sequencer");
    line("rmi=sequencer");
    line("");
    // Without such files the events have the sounds of the Mac. The list makes them known to Control Panel.
    line("[sounds]");
    line("SystemDefault=ding.wav,Default Beep");
    line("SystemHand=chord.wav,Critical Stop");
    line("SystemQuestion=chord.wav,Question");
    line("SystemExclamation=chord.wav,Exclamation");
    line("SystemAsterisk=chord.wav,Asterisk");
    return o;
}

// The International dialog of Control Panel takes its countries from CONTROL.INF. A line is a name in quotes
// and the [intl] values of WIN.INI, separated by exclamation marks.
std::string defaultControlInf() {
    std::string o = "; Countries for the International dialog of Control Panel, made from the Mac's own locales.\r\n\r\n[country]\r\n";
    for (const Region& r : kRegions) {
        const hostinfo::Locale l = hostinfo::locale(r.locale);
        const Intl in = intlOf(l);
        std::string v;
        for (int n : {r.phone, in.order, in.curr, 2, int(in.h24), 1, l.metric ? 0 : 1, in.digits, in.negCurr, int(in.hourZero)}) v += std::to_string(n) + "!";
        for (const std::string& s : {in.am, in.pm, in.currency, single(l.thousand, ","), single(l.decimal, "."), in.dateSep, in.timeSep, l.list, in.shortDate, in.longDate})
            v += s + "!";
        o += std::string("\"") + r.name + "\",\"" + v + languageCode(l.language, l.region) + "\"\r\n";
    }
    // The list of printers that can be added: every printer of the Mac is reached through this one.
    o += "\r\n[io.device]\r\n1:MACPRN.DRV,\"Mac Printer\",\"DEVICESPECIFIC\"\r\n";
    return o;
}
// Its languages and keyboards come from SETUP.INF. Both are the Mac's business: there is one entry each.
std::string defaultSetupInf() {
    return "[language]\r\nenu = ,\"English (American)\"\r\n\r\n[keyboard.tables]\r\nnodll = ,\"US\"\r\n\r\n[installable.drivers]\r\n";
}
// Schemes and patterns for the Color and Desktop dialogs. "Windows Default" is added by GDI, which knows the
// colours of the Mac. Order of a scheme: desktop, application workspace, window, its text, menu, its text,
// title, inactive title, title text, active border, inactive border, window frame, scroll bar, button, its shadow,
// its text, disabled text, selection, its text, inactive title text, button highlight; each as BBGGRR.
std::string defaultControlIni() {
    static const char* const kLines[] = {
        "[current]", "color schemes=Windows Default", "", "[color schemes]",
        "Classic=C0C0C0,FFFFFF,FFFFFF,0,FFFFFF,0,800000,FFFFFF,FFFFFF,C0C0C0,C0C0C0,0,C0C0C0,C0C0C0,808080,0,808080,800000,FFFFFF,0,FFFFFF",
        "Graphite=505050,707070,F0F0F0,101010,DCDCDC,101010,404040,B4B4B4,FFFFFF,909090,B4B4B4,303030,C8C8C8,C8C8C8,787878,101010,8C8C8C,404040,FFFFFF,505050,F8F8F8",
        "Paper=A8C8D8,C4DCE8,E4F4FC,182838,D4E8F4,182838,205080,B8D0DC,FFFFFF,A8C8D8,C4DCE8,203040,C4DCE8,C4DCE8,7898A8,182838,7898A8,205080,FFFFFF,385060,F4FCFF",
        "Night=201810,302820,302018,E8E0D8,382820,E8E0D8,805020,403830,FFFFFF,504840,403830,908880,403830,504840,282018,F0E8E0,989088,906030,FFFFFF,B0A8A0,807870",
        "", "[patterns]", "(None)=(None)", "Gray=170 85 170 85 170 85 170 85", "Dots=0 0 0 16 0 0 0 0",
        "Lines=255 0 0 0 255 0 0 0", "Grid=255 128 128 128 128 128 128 128", "Diagonal=128 64 32 16 8 4 2 1"};
    std::string o;
    for (const char* l : kLines) { o += l; o += "\r\n"; }
    return o;
}

std::string defaultSystemIni() {
    static const char* const kLines[] = {
        "[boot]", "shell=progman.exe", "display.drv=display.drv", "keyboard.drv=keyboard.drv", "mouse.drv=mouse.drv",
        "system.drv=system.drv", "sound.drv=sound.drv", "comm.drv=comm.drv", "language.dll=", "network.drv=", "drivers=mmsystem.dll",
        "", "[boot.description]", "display.drv=Mac display", "keyboard.typ=Mac keyboard", "mouse.drv=Mac pointing device",
        "system.drv=MacWin3", "language.dll=English (American)", "network.drv=No Network Installed",
        "", "[keyboard]", "type=4", "subtype=", "keyboard.dll=",
        "", "[386Enh]", "Paging=On", "FileSysChange=On",
        "", "[drivers]", "timer=timer.drv",
        "", "[mci]", "WaveAudio=mciwave.drv", "Sequencer=mciseq.drv", "CDAudio=mcicda.drv"};
    std::string o;
    for (const char* l : kLines) { o += l; o += "\r\n"; }
    return o;
}
}  // namespace kernel

namespace dos {
Country country() {
    Country c;
    auto s = [](const char* k, const std::string& d) { return kernel::profileString("intl", k, d); };
    auto n = [](const char* k, int d) { return kernel::profileInt("intl", k, d); };
    c.code = u16(n("iCountry", 1));
    c.dateFormat = u16(n("iDate", 0));
    c.currency = s("sCurrency", c.currency).substr(0, 4);
    c.thousand = s("sThousand", c.thousand).substr(0, 1);
    c.decimal = s("sDecimal", c.decimal).substr(0, 1);
    c.dateSep = s("sDate", c.dateSep).substr(0, 1);
    c.timeSep = s("sTime", c.timeSep).substr(0, 1);
    c.list = s("sList", c.list).substr(0, 1);
    int curr = n("iCurrency", 0);
    c.currencyFormat = u8(curr & 3);
    c.currencyDigits = u8(n("iCurrDigits", 2));
    c.timeFormat = u8(n("iTime", 0) & 1);
    return c;
}
}  // namespace dos
