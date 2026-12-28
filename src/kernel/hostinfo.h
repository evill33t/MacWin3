// CoreFoundation helpers for the kernel. Kept apart from the contract headers because MacTypes.h and
// common/types.h both define global names such as Point and Rect.
#pragma once
#include <string>

namespace hostinfo {
std::string composeUtf8(const std::string& s);      // canonical composition (NFC)
std::string lowerUtf8(const std::string& s);        // small letters of all scripts; the length can change
std::string toAscii(const std::string& s);          // "K\u010D" -> "Kc"; empty if there is no spelling in plain letters

struct Locale {                                     // UTF-8
    std::string region = "US", language = "en";
    std::string decimal = ".", thousand = ",", currency = "$", list = ",", am = "AM", pm = "PM";
    std::string shortDate = "M/d/yy", longDate = "EEEE, MMMM d, yyyy", shortTime = "h:mm a";  // ICU patterns
    bool metric = false, currencyAfter = false, currencySpace = false;
    int currencyDigits = 2;
    std::string currencyCode = "USD";
};
Locale locale(const char* identifier = nullptr);    // "de_DE"; nullptr: the user's own
}  // namespace hostinfo
