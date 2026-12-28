#include "kernel/hostinfo.h"

#include <CoreFoundation/CoreFoundation.h>

#include <cstring>

namespace hostinfo {
namespace {
std::string fromCF(CFStringRef s) {
    if (!s) return {};
    std::string out(size_t(CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8)) + 1, 0);
    if (!CFStringGetCString(s, out.data(), CFIndex(out.size()), kCFStringEncodingUTF8)) return {};
    out.resize(strlen(out.c_str()));
    return out;
}
std::string localeString(CFLocaleRef loc, CFLocaleKey key, const std::string& def) {
    CFTypeRef v = CFLocaleGetValue(loc, key);
    if (!v || CFGetTypeID(v) != CFStringGetTypeID()) return def;
    std::string s = fromCF(static_cast<CFStringRef>(v));
    return s.empty() ? def : s;
}
std::string pattern(CFLocaleRef loc, CFDateFormatterStyle date, CFDateFormatterStyle time, const std::string& def) {
    CFDateFormatterRef f = CFDateFormatterCreate(nullptr, loc, date, time);
    if (!f) return def;
    std::string s = fromCF(CFDateFormatterGetFormat(f));
    CFRelease(f);
    return s.empty() ? def : s;
}
std::string symbol(CFLocaleRef loc, CFStringRef key, const std::string& def) {
    CFDateFormatterRef f = CFDateFormatterCreate(nullptr, loc, kCFDateFormatterShortStyle, kCFDateFormatterShortStyle);
    if (!f) return def;
    CFTypeRef v = CFDateFormatterCopyProperty(f, key);
    std::string s = v && CFGetTypeID(v) == CFStringGetTypeID() ? fromCF(static_cast<CFStringRef>(v)) : std::string();
    if (v) CFRelease(v);
    CFRelease(f);
    return s.empty() ? def : s;
}
}  // namespace

static std::string changed(const std::string& s, void (*change)(CFMutableStringRef)) {
    CFStringRef in = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(s.data()), CFIndex(s.size()), kCFStringEncodingUTF8, false);
    if (!in) return s;
    CFMutableStringRef m = CFStringCreateMutableCopy(nullptr, 0, in);
    CFRelease(in);
    if (!m) return s;
    change(m);
    std::string out = fromCF(m);
    CFRelease(m);
    return out.empty() ? s : out;
}
std::string composeUtf8(const std::string& s) {
    return changed(s, [](CFMutableStringRef m) { CFStringNormalize(m, kCFStringNormalizationFormC); });
}
std::string lowerUtf8(const std::string& s) {
    return changed(s, [](CFMutableStringRef m) { CFStringLowercase(m, nullptr); });
}

std::string toAscii(const std::string& s) {
    CFMutableStringRef m = CFStringCreateMutable(nullptr, 0);
    if (!m) return {};
    CFStringAppendCString(m, s.c_str(), kCFStringEncodingUTF8);
    std::string out;
    if (CFStringTransform(m, nullptr, CFSTR("Any-Latin; Latin-ASCII"), false)) out = fromCF(m);
    CFRelease(m);
    for (unsigned char c : out) if (c >= 0x80) return {};
    return out;
}

Locale locale(const char* identifier) {
    Locale l;
    CFLocaleRef loc = nullptr;
    if (!identifier) {
        loc = CFLocaleCopyCurrent();
    } else if (CFStringRef id = CFStringCreateWithCString(nullptr, identifier, kCFStringEncodingUTF8)) {
        loc = CFLocaleCreate(nullptr, id);
        CFRelease(id);
    }
    if (!loc) return l;
    l.region = localeString(loc, kCFLocaleCountryCode, l.region);
    l.language = localeString(loc, kCFLocaleLanguageCode, l.language);
    l.decimal = localeString(loc, kCFLocaleDecimalSeparator, l.decimal);
    l.thousand = localeString(loc, kCFLocaleGroupingSeparator, l.thousand);
    l.currency = localeString(loc, kCFLocaleCurrencySymbol, l.currency);
    l.currencyCode = localeString(loc, kCFLocaleCurrencyCode, l.currencyCode);
    l.list = l.decimal == "," ? ";" : ",";
    if (CFTypeRef m = CFLocaleGetValue(loc, kCFLocaleUsesMetricSystem))
        l.metric = CFGetTypeID(m) == CFBooleanGetTypeID() && CFBooleanGetValue(static_cast<CFBooleanRef>(m));
    l.shortDate = pattern(loc, kCFDateFormatterShortStyle, kCFDateFormatterNoStyle, l.shortDate);
    l.longDate = pattern(loc, kCFDateFormatterFullStyle, kCFDateFormatterNoStyle, l.longDate);
    l.shortTime = pattern(loc, kCFDateFormatterNoStyle, kCFDateFormatterShortStyle, l.shortTime);
    l.am = symbol(loc, kCFDateFormatterAMSymbol, l.am);
    l.pm = symbol(loc, kCFDateFormatterPMSymbol, l.pm);
    if (CFNumberFormatterRef f = CFNumberFormatterCreate(nullptr, loc, kCFNumberFormatterCurrencyStyle)) {
        std::string fmt = fromCF(CFNumberFormatterGetFormat(f));
        if (size_t p = fmt.find("\xC2\xA4"); p != std::string::npos && p > 0) {
            l.currencyAfter = true;
            l.currencySpace = !isdigit(static_cast<unsigned char>(fmt[p - 1])) && fmt[p - 1] != '#';
        } else if (p == 0) {
            l.currencySpace = fmt.size() > 2 && fmt[2] != '#' && fmt[2] != '0' && !isdigit(static_cast<unsigned char>(fmt[2]));
        }
        if (CFTypeRef v = CFNumberFormatterCopyProperty(f, kCFNumberFormatterMaxFractionDigits)) {
            if (CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberIntType, &l.currencyDigits);
            CFRelease(v);
        }
        CFRelease(f);
    }
    CFRelease(loc);
    return l;
}
}  // namespace hostinfo
