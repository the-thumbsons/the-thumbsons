#include "language.h"
#include "manage.h"
#include "settings.h"
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <cctype>
#include <cstring>

namespace Language {

namespace {

const std::vector<Entry> kAll = {
    {"en", "English", "en", "en_US"},   {"da", "Dansk", "da", "da_DK"},      {"de", "Deutsch", "de", "de_DE"},
    {"es", "Español", "es", "es_ES"},   {"fr", "Français", "fr", "fr_FR"},   {"it", "Italiano", "it", "it_IT"},
    {"nl", "Nederlands", "nl", "nl_NL"}, {"no", "Norsk", "nb", "nb_NO"},     {"pt", "Português", "pt", "pt_BR"},
    {"sv", "Svenska", "sv", "sv_SE"},   {"tr", "Türkçe", "tr", "tr_TR"},     {"ru", "Русский", "ru", "ru_RU"},
    {"th", "ไทย", "th", "th_TH"},       {"ko", "한국어", "ko", "ko_KR"},      {"zh", "简体中文", "zh", "zh_CN"},
    {"tc", "繁體中文", "zh", "zh_TW"},
};

const Entry* find(const std::string& code) {
    for(auto& e : kAll)
        if(code == e.code)
            return &e;
    return nullptr;
}

const Entry* g_current = &kAll[0];

// A CF object, released at the end of its scope.
template <typename T>
struct Held {
    T ref;
    explicit Held(T r) : ref(r) {}
    ~Held() {
        if(ref)
            CFRelease(ref);
    }
    Held(const Held&) = delete;
    operator T() const { return ref; }
};

std::string text(CFStringRef s) {
    if(!s)
        return "";
    std::string out((size_t)CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1, '\0');
    if(!CFStringGetCString(s, out.data(), (CFIndex)out.size(), kCFStringEncodingUTF8))
        return "";
    out.resize(strlen(out.c_str()));
    return out;
}

// One of the Mac's languages ("es-419", "zh-Hant-TW", "nb") as the game has it, or "".
std::string fromMac(std::string tag) {
    std::replace(tag.begin(), tag.end(), '_', '-');
    std::string language = tag.substr(0, tag.find('-'));
    if(language == "zh" || language == "yue") {
        bool traditional = tag.find("-Hant") != std::string::npos || tag.find("-TW") != std::string::npos ||
                           tag.find("-HK") != std::string::npos || tag.find("-MO") != std::string::npos;
        return traditional && tag.find("-Hans") == std::string::npos ? "tc" : "zh";
    }
    if(language == "nb" || language == "nn")
        language = "no";
    return find(language) ? language : "";
}

std::string changeCase(const std::string& s, bool up) {
    bool ascii = std::all_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x80; });
    if(ascii && std::string(g_current->code) != "tr") {
        std::string v = s;
        for(auto& c : v)
            c = (char)(up ? toupper((unsigned char)c) : tolower((unsigned char)c));
        return v;
    }
    Held<CFStringRef> in(CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), (CFIndex)s.size(), kCFStringEncodingUTF8, false));
    if(!in)
        return s;
    Held<CFMutableStringRef> m(CFStringCreateMutableCopy(nullptr, 0, in));
    Held<CFStringRef> name(CFStringCreateWithCString(nullptr, g_current->locale, kCFStringEncodingUTF8));
    Held<CFLocaleRef> locale(CFLocaleCreate(nullptr, name));
    if(up)
        CFStringUppercase(m, locale);
    else
        CFStringLowercase(m, locale);
    return text(m);
}

}  // namespace

const std::vector<Entry>& all() {
    return kAll;
}

std::string choice() {
    std::string s = Settings::language();
    if(s == "auto" || find(s))
        return s;
    return Manage::hasTown() ? "en" : "auto";
}

bool choose(const std::string& code, std::string& error) {
    if(code != "auto" && !find(code)) {
        error = "There's no language called " + code + ".";
        return false;
    }
    if(!Settings::setLanguage(code, error))
        return false;
    if(wanted() != "en" && !Settings::contentDownloads())
        return Settings::setContentDownloadsForFirstSession(error);
    return true;
}

std::string macs() {
    Held<CFArrayRef> list(CFLocaleCopyPreferredLanguages());
    for(CFIndex i = 0; list && i < CFArrayGetCount(list); i++)
        if(std::string code = fromMac(text((CFStringRef)CFArrayGetValueAtIndex(list, i))); !code.empty())
            return code;
    return "en";
}

std::string wanted() {
    std::string c = choice();
    return c == "auto" ? macs() : c;
}

void settle() {
    std::string error;
    if(Settings::language().empty())
        Settings::setLanguage(choice(), error);
}

void use(const std::string& code) {
    const Entry* e = find(code);
    g_current = e ? e : &kAll[0];
}

const Entry& current() {
    return *g_current;
}

std::string upper(const std::string& s) {
    return changeCase(s, true);
}

std::string lower(const std::string& s) {
    return changeCase(s, false);
}

std::string date(time_t when, Date kind, bool gmt) {
    Held<CFStringRef> name(CFStringCreateWithCString(nullptr, g_current->locale, kCFStringEncodingUTF8));
    Held<CFLocaleRef> locale(CFLocaleCreate(nullptr, name));
    Held<CFDateFormatterRef> f(CFDateFormatterCreate(nullptr, locale,
                                                     kind == Date::Time ? kCFDateFormatterNoStyle : kCFDateFormatterLongStyle,
                                                     kind == Date::Day ? kCFDateFormatterNoStyle : kCFDateFormatterShortStyle));
    if(!f)
        return "";
    if(kind == Date::Day) {
        Held<CFStringRef> format(CFDateFormatterCreateDateFormatFromTemplate(nullptr, CFSTR("MMMMd"), 0, locale));
        if(format)
            CFDateFormatterSetFormat(f, format);
    }
    if(gmt) {
        Held<CFTimeZoneRef> zone(CFTimeZoneCreateWithTimeIntervalFromGMT(nullptr, 0));
        CFDateFormatterSetProperty(f, kCFDateFormatterTimeZone, zone);
    }
    Held<CFStringRef> s(CFDateFormatterCreateStringWithAbsoluteTime(nullptr, f, (double)when - kCFAbsoluteTimeIntervalSince1970));
    return text(s);
}

}  // namespace Language
