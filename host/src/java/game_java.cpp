#include "game_java.h"
#include "prefs.h"
#include "../language.h"
#include "../bionic_extras.h"
#include "../host_paths.h"
#include "../apk/arsc.h"

#include <fake-jni/fake-jni.h>
#include <FileUtil.h>
#include <log.h>

#include <CommonCrypto/CommonDigest.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <mach/mach.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <mutex>

extern char** environ;

using namespace FakeJni;

namespace {

const char* TAG = "Java";
const char* GAME_VERSION = "4.69.5";

std::atomic<bool> g_quit{false};
std::atomic<bool> g_leave{false};  // SimpsonsActivity.pressBackButton
std::atomic<int> g_videoStop{-1};  // ScorpioJavaUtils.stopVideoIfPlaying: the value to report, -1 = none
std::atomic<int> g_videoPause{-1}; // ScorpioJavaUtils.suspendVideo (1) / resumeVideo (0), -1 = none
std::atomic<bool> g_assetsCopied{false};
bool g_firstRun = false;
std::mutex g_dialogMutex;
std::vector<GameJava::Dialog> g_dialogs;

using JStr = std::shared_ptr<JString>;
JStr jstr(const std::string& s) {
    return std::make_shared<JString>(s);
}
std::string str(const JStr& s) {
    return s ? s->asStdString() : std::string();
}

int run(const std::vector<std::string>& args) {
    std::vector<char*> argv;
    for(auto& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid;
    if(posix_spawn(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0)
        return -1;
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool exists(const std::string& p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}

// Copy assets/<sub>/ out of the APK into <writablePath>/<sub>/, like SimpsonsActivity.copyAssets() does.
bool extractApkAssets(const std::string& sub) {
    std::string staging = HostPaths::dataDir() + "staging/";
    run({"/bin/rm", "-rf", staging});
    FileUtil::mkdirRecursive(staging);
    int r = run({"/usr/bin/unzip", "-q", "-o", HostPaths::apkPath(), "assets/" + sub + "/*", "-d", staging});
    std::string from = staging + "assets/" + sub;
    if(r != 0 || !exists(from)) {
        Log::error(TAG, "Could not extract assets/%s from the APK (unzip exit %d)", sub.c_str(), r);
        return false;
    }
    std::string to = GameJava::writablePath() + "/" + sub;
    run({"/bin/rm", "-rf", to});
    bool ok = ::rename(from.c_str(), to.c_str()) == 0;
    run({"/bin/rm", "-rf", staging});
    return ok;
}

std::string randomHex(int bytes) {
    static const char* hex = "0123456789abcdef";
    std::string r;
    for(int i = 0; i < bytes; i++) {
        uint32_t v = arc4random_uniform(256);
        r += hex[v >> 4];
        r += hex[v & 15];
    }
    return r;
}

std::string randomUUID() {
    std::string h = randomHex(16);
    h[12] = '4';
    h[16] = "89ab"[arc4random_uniform(4)];
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

std::string persistentId(const char* key, int bytes) {
    auto& p = Prefs::get(kInstallPrefs);
    std::string v = p.getString(key);
    if(v.empty()) {
        v = randomHex(bytes);
        p.putString(key, v);
    }
    return v;
}

std::string sha256Hex(const std::string& s) {
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(s.data(), (CC_LONG)s.size(), d);
    static const char* hex = "0123456789abcdef";
    std::string r;
    for(unsigned char c : d) {
        r += hex[c >> 4];
        r += hex[c & 15];
    }
    return r;
}

// ---- dates, as Android's java.text.DateFormat would produce them: en_US here, other languages in language.cpp ----
const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

bool parseGmt(const std::string& s, time_t& out) {  // "yyyy-MM-dd-HH:mm:ss"
    struct tm t = {};
    if(sscanf(s.c_str(), "%d-%d-%d-%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6)
        return false;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    out = timegm(&t);
    return true;
}
std::string fmtTime(const struct tm& t) {
    char b[32];
    int h = t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12;
    snprintf(b, sizeof(b), "%d:%02d %s", h, t.tm_min, t.tm_hour < 12 ? "AM" : "PM");
    return b;
}
std::string fmtLongDate(const struct tm& t) {
    char b[48];
    snprintf(b, sizeof(b), "%s %d, %d", kMonths[t.tm_mon], t.tm_mday, t.tm_year + 1900);
    return b;
}
std::string formatTimestamp(const JStr& ts, int kind, bool gmt = false) {
    time_t when = time(nullptr);
    if(ts && !parseGmt(str(ts), when))
        return "";
    if(std::string(Language::current().code) != "en")
        return Language::date(when, kind == 0 ? Language::Date::DateTime : kind == 1 ? Language::Date::Day : Language::Date::Time, gmt);
    struct tm t;
    if(gmt)
        gmtime_r(&when, &t);
    else
        localtime_r(&when, &t);
    switch(kind) {
    case 0:
        return fmtLongDate(t) + " " + fmtTime(t);
    case 1:
        return std::string(kMonths[t.tm_mon]) + " " + std::to_string(t.tm_mday);
    default:
        return fmtTime(t);
    }
}

}  // namespace

// =============================================================================================================
// java.lang.ClassLoader: EA Nimble resolves its Java classes through a cached ClassLoader.
// Origin: answering findClass with loadClass follows mcpelauncher-client's src/jni/jni_descriptors.cpp
// (minecraft-linux, commit 78904982c13d; no license file of its own, see CREDITS.md). The rest is ours.
class ClassLoader : public JObject {
public:
    DEFINE_CLASS_NAME("java/lang/ClassLoader")
    std::shared_ptr<JClass> loadClass(JStr name) {
        std::string n = str(name);
        // Optional Nimble modules this build of the game ships without (no Java code for them in the APK).
        // On a phone loadClass throws ClassNotFoundException and the engine leaves those features off.
        static const char* absent[] = {"com.ea.nimble.identity.", "com.ea.nimble.friends.", "com.ea.nimble.mtx.",
                                       "com.ea.nimble.Facebook", "com.ea.nimble.IFacebook",
                                       "com.ea.nimble.bridge.Facebook2RequestCallback",
                                       "com.ea.nimble.bridge.LocalNotificationNativeCallback"};
        for(auto a : absent) {
            if(n.rfind(a, 0) == 0) {
                Log::debug("Thumbsons", "ClassLoader: %s is not part of this game build", n.c_str());
                return nullptr;
            }
        }
        for(auto& c : n)
            if(c == '.')
                c = '/';
        JniEnvContext ctx;
        return std::const_pointer_cast<JClass>(ctx.getJniEnv().getVM().findClass(n.c_str()));
    }
};
BEGIN_NATIVE_DESCRIPTOR(ClassLoader){Function<&ClassLoader::loadClass>{}, "loadClass"},
    {Function<&ClassLoader::loadClass>{}, "findClass"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// android.graphics.Bitmap (decoded with ImageIO, RGBA8888 premultiplied like Android's ARGB_8888)
class Bitmap : public JObject {
public:
    DEFINE_CLASS_NAME("android/graphics/Bitmap")
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    JInt getWidth() { return width; }
    JInt getHeight() { return height; }
    void recycle() { pixels.clear(); pixels.shrink_to_fit(); }
};
BEGIN_NATIVE_DESCRIPTOR(Bitmap){Function<&Bitmap::getWidth>{}, "getWidth"},
    {Function<&Bitmap::getHeight>{}, "getHeight"},
    {Function<&Bitmap::recycle>{}, "recycle"},
END_NATIVE_DESCRIPTOR

namespace {
std::shared_ptr<Bitmap> decodeImage(const std::string& path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path.c_str(), (CFIndex)path.size(), false);
    if(!url)
        return nullptr;
    CGImageSourceRef src = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if(!src)
        return nullptr;
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
    CFRelease(src);
    if(!img)
        return nullptr;
    auto bmp = std::make_shared<Bitmap>();
    bmp->width = (int)CGImageGetWidth(img);
    bmp->height = (int)CGImageGetHeight(img);
    bmp->pixels.assign((size_t)bmp->width * bmp->height * 4, 0);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(bmp->pixels.data(), bmp->width, bmp->height, 8, (size_t)bmp->width * 4, cs,
                                             kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    if(ctx) {
        CGContextSetBlendMode(ctx, kCGBlendModeCopy);
        CGContextDrawImage(ctx, CGRectMake(0, 0, bmp->width, bmp->height), img);
        CGContextRelease(ctx);
    }
    CGColorSpaceRelease(cs);
    CGImageRelease(img);
    return ctx ? bmp : nullptr;
}

std::shared_ptr<Bitmap> resolveBitmap(jobject obj) {
    if(!obj)
        return nullptr;
    JniEnvContext ctx;
    return std::dynamic_pointer_cast<Bitmap>(ctx.getJniEnv().resolveReference(obj));
}

struct AndroidBitmapInfo {
    uint32_t width, height, stride;
    int32_t format;
    uint32_t flags;
};
int AndroidBitmap_getInfo(JNIEnv*, jobject jbitmap, AndroidBitmapInfo* info) {
    auto b = resolveBitmap(jbitmap);
    if(!b || !info)
        return -1;
    info->width = b->width;
    info->height = b->height;
    info->stride = b->width * 4;
    info->format = 1;  // ANDROID_BITMAP_FORMAT_RGBA_8888
    info->flags = 0;
    return 0;
}
int AndroidBitmap_lockPixels(JNIEnv*, jobject jbitmap, void** addr) {
    auto b = resolveBitmap(jbitmap);
    if(!b || b->pixels.empty())
        return -1;
    if(addr)
        *addr = b->pixels.data();
    return 0;
}
int AndroidBitmap_unlockPixels(JNIEnv*, jobject) {
    return 0;
}
}  // namespace

// com.ea.simpsons.ImageHelperFunctions
class ImageHelperFunctions : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/ImageHelperFunctions")
    static std::shared_ptr<Bitmap> open(JStr path) {
        auto b = decodeImage(BionicExtras::rewritePath(str(path).c_str()));
        if(!b)
            Log::warn(TAG, "ImageHelperFunctions.open: could not decode %s", str(path).c_str());
        return b;
    }
    static JInt getWidth(std::shared_ptr<Bitmap> b) { return b ? b->width : 0; }
    static JInt getHeight(std::shared_ptr<Bitmap> b) { return b ? b->height : 0; }
    static std::shared_ptr<Bitmap> getResizedBitmap(std::shared_ptr<Bitmap> b, JInt w, JInt h) {
        if(!b || b->width <= 0 || b->height <= 0)
            return b;
        // Java computes the scale with integer division; keep the same result.
        int sx = w / b->width, sy = h / b->height;
        if(sx <= 0 || sy <= 0 || (sx == 1 && sy == 1))
            return b;
        auto r = std::make_shared<Bitmap>();
        r->width = b->width * sx;
        r->height = b->height * sy;
        r->pixels.resize((size_t)r->width * r->height * 4);
        for(int y = 0; y < r->height; y++)
            for(int x = 0; x < r->width; x++)
                memcpy(&r->pixels[((size_t)y * r->width + x) * 4], &b->pixels[((size_t)(y / sy) * b->width + x / sx) * 4], 4);
        return r;
    }
    static void close(std::shared_ptr<Bitmap> b) {
        if(b)
            b->recycle();
    }
};
BEGIN_NATIVE_DESCRIPTOR(ImageHelperFunctions){Function<&ImageHelperFunctions::open>{}, "open"},
    {Function<&ImageHelperFunctions::getWidth>{}, "getWidth"},
    {Function<&ImageHelperFunctions::getHeight>{}, "getHeight"},
    {Function<&ImageHelperFunctions::getResizedBitmap>{}, "getResizedBitmap"},
    {Function<&ImageHelperFunctions::close>{}, "close"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// com.ea.simpsons.SimpsonsActivity (static helpers)
class SimpsonsActivity : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/SimpsonsActivity")
    static JLong getFreeDiskSpace() {
        struct statfs s;
        if(statfs(HostPaths::dataDir().c_str(), &s) != 0)
            return 0;
        return (JLong)s.f_bavail * (JLong)s.f_bsize;
    }
    static JLong getExternalDiskSpaceForSharing() { return getFreeDiskSpace(); }
    static JBoolean getUseInternalStorage() { return true; }
    static JLong getAvailableMemory() {  // MemTotal
        int64_t mem = 0;
        size_t len = sizeof(mem);
        sysctlbyname("hw.memsize", &mem, &len, nullptr, 0);
        return (JLong)mem;
    }
    static JLong getFreeMemory() {  // MemFree (+ reclaimable)
        vm_statistics64_data_t vs;
        mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
        if(host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vs, &count) != KERN_SUCCESS)
            return 1024LL * 1024 * 1024;
        return (JLong)(vs.free_count + vs.inactive_count + vs.purgeable_count) * (JLong)vm_page_size;
    }
    static JBoolean isAirplaneMode() { return false; }
    static JBoolean hasConnectivity() { return true; }
    static JBoolean isThreadComplete() { return g_assetsCopied.load(); }
    static JBoolean isFirstRun() { return g_firstRun; }
    static JBoolean wasCreatedViaLocalNotification() { return false; }
    static JBoolean wasResumedViaLocalNotification() { return false; }
    static JStr getNotificationScriptName() { return jstr(""); }
    static JStr getNotificationLandID() { return jstr(""); }
    static JInt getNotificationInstanceID() { return 0; }
    static void clearNotificationSettings() {}
    static void pressBackButton() {
        Log::info(TAG, "SimpsonsActivity.pressBackButton");
        g_leave = true;
    }
    static void copyAssetsCore() {}
    static void copyAssetsAudio() {
        // AsyncTask on Android: copy assets/audio, then copyCompleted() marks storage as chosen and done.
        std::string marker = GameJava::writablePath() + "/.thumbsons-audio-" + GAME_VERSION;
        std::string older = GameJava::writablePath() + "/.springfield-audio-" + GAME_VERSION;  // before the new name
        if(!exists(marker) && !exists(older)) {
            Log::info(TAG, "Copying bundled audio assets");
            if(extractApkAssets("audio")) {
                if(FILE* f = fopen(marker.c_str(), "w"))
                    fclose(f);
            }
        }
        Prefs::app().putString("STORAGE", "in");
        g_assetsCopied = true;
    }
    static void onBillingServiceChanged(JStr) {}
};
BEGIN_NATIVE_DESCRIPTOR(SimpsonsActivity){Function<&SimpsonsActivity::getFreeDiskSpace>{}, "getFreeDiskSpace"},
    {Function<&SimpsonsActivity::getExternalDiskSpaceForSharing>{}, "getExternalDiskSpaceForSharing"},
    {Function<&SimpsonsActivity::getUseInternalStorage>{}, "getUseInternalStorage"},
    {Function<&SimpsonsActivity::getAvailableMemory>{}, "getAvailableMemory"},
    {Function<&SimpsonsActivity::getFreeMemory>{}, "getFreeMemory"},
    {Function<&SimpsonsActivity::isAirplaneMode>{}, "isAirplaneMode"},
    {Function<&SimpsonsActivity::hasConnectivity>{}, "hasConnectivity"},
    {Function<&SimpsonsActivity::isThreadComplete>{}, "isThreadComplete"},
    {Function<&SimpsonsActivity::isFirstRun>{}, "isFirstRun"},
    {Function<&SimpsonsActivity::wasCreatedViaLocalNotification>{}, "wasCreatedViaLocalNotification"},
    {Function<&SimpsonsActivity::wasResumedViaLocalNotification>{}, "wasResumedViaLocalNotification"},
    {Function<&SimpsonsActivity::getNotificationScriptName>{}, "getNotificationScriptName"},
    {Function<&SimpsonsActivity::getNotificationLandID>{}, "getNotificationLandID"},
    {Function<&SimpsonsActivity::getNotificationInstanceID>{}, "getNotificationInstanceID"},
    {Function<&SimpsonsActivity::clearNotificationSettings>{}, "clearNotificationSettings"},
    {Function<&SimpsonsActivity::pressBackButton>{}, "pressBackButton"},
    {Function<&SimpsonsActivity::copyAssetsCore>{}, "copyAssetsCore"},
    {Function<&SimpsonsActivity::copyAssetsAudio>{}, "copyAssetsAudio"},
    {Function<&SimpsonsActivity::onBillingServiceChanged>{}, "onBillingServiceChanged"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// com.ea.simpsons.ScorpioJavaUtils
class ScorpioJavaUtils : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/ScorpioJavaUtils")
    static JBoolean saveLogToDisk() { return false; }
    static JBoolean isOtherMusicPlaying() { return false; }
    static JBoolean getAudioFocus() { return true; }
    static JBoolean IsVideoStoredForResuming() { return false; }
    static void displayVideo(JStr path, JInt flags) {
        std::string file = BionicExtras::rewritePath(str(path).c_str());
        Log::info(TAG, "displayVideo %s (flags %d)", file.c_str(), (int)flags);
        GameJava::queueVideo(file, flags);
    }
    // Played by the host (main loop); these only pass the game's requests on.
    static void suspendVideo() { g_videoPause = 1; }
    static void stopVideoIfPlaying(JBoolean report) { g_videoStop = report ? 1 : 0; }
    static void resumeVideo() { g_videoPause = 0; }
    static void resumePreviousVideo() {}
    static void clearPreviousVideo() {}
    static void enableDisplayThrottle() { throttle = true; }
    static void disableDisplayThrottle() { throttle = false; }
    static void SetLocalErrorRedirect(JStr) {}
    // Web pages. Android opens web addresses in the browser or an in-game web view, and shows the pages that ship
    // with the game (the help page) in a full-screen web view. Here the host asks before anything goes to the
    // web, and shows the game's own pages in a window that can't reach the web.
    static void displayWebviewURIFromLocal(JStr path, JStr back) {
        showLocalFile(BionicExtras::rewritePath(str(path).c_str()), str(back));
    }
    static void displayWebviewURI(JStr uri, JStr back) {
        std::string u = str(uri);
        if(u.rfind("file://", 0) == 0)
            showLocalFile(BionicExtras::rewritePath(u.c_str() + 7), str(back));
        else
            queueLink(u, "web view");
    }
    static void displayPostWebviewURI(JStr uri, JStr, JStr) { queueLink(str(uri), "web view (form)"); }  // the form data is never sent
    static void triggerBrowserWithURL(JStr uri) { queueLink(str(uri), "browser"); }
    static void displayWebviewSrc(JStr src, JStr back, JStr locale) {
        // "raw/<name>": a page from the APK's res/raw for the game's language; anything else is the HTML itself.
        std::string s = str(src), html;
        if(s.rfind("raw/", 0) == 0) {
            if(!GameJava::readRawResource(s.substr(4), str(locale), html)) {
                Log::warn(TAG, "displayWebviewSrc: no page %s for language %s", s.c_str(), str(locale).c_str());
                return;
            }
        } else {
            html = s;
        }
        Log::info(TAG, "displayWebviewSrc %s (%zu bytes)", s.rfind("raw/", 0) == 0 ? s.c_str() : "(HTML)", html.size());
        queuePage(html, str(back));
    }
    static void showLocalFile(const std::string& path, const std::string& back) {
        std::ifstream f(path, std::ios::binary);
        if(!f) {
            Log::warn(TAG, "displayWebviewURIFromLocal: can't read %s", path.c_str());
            return;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        Log::info(TAG, "displayWebviewURIFromLocal %s", path.c_str());
        queuePage(ss.str(), back);
    }
    static void queuePage(std::string html, std::string back) {
        GameJava::Dialog d;
        d.kind = GameJava::Dialog::PAGE;
        d.message = std::move(html);
        d.buttons.push_back(std::move(back));
        std::lock_guard<std::mutex> lock(g_dialogMutex);
        g_dialogs.push_back(std::move(d));
    }
    static void queueLink(std::string url, const char* how) {
        // Android adds the scheme when it's missing (triggerBrowserWithURL).
        if(url.find("://") == std::string::npos)
            url = "http://" + url;
        // Not logged whole: these addresses can carry the device's IDs and EA tokens in the query.
        Log::info(TAG, "%s: %s", how, url.substr(0, url.find_first_of("?#")).c_str());
        GameJava::Dialog d;
        d.kind = GameJava::Dialog::LINK;
        d.message = std::move(url);
        std::lock_guard<std::mutex> lock(g_dialogMutex);
        g_dialogs.push_back(std::move(d));
    }
    static JBoolean setHasLanguageChanged(JStr lang) {
        auto& p = Prefs::activity();
        if(p.getString("last_language") == str(lang))
            return false;
        p.putString("last_language", str(lang));
        return true;
    }
    // The engine keeps the characters it gets here (GetStringUTFChars) after it lets go of the string. Android gave it
    // a copy of them; libjnivm gives it the string's own, so the string has to stay. Freed, the engine read garbage and
    // fell back to English.
    static JStr getLanguage() {
        static const JStr kept = jstr(Language::current().language);
        return kept;
    }
    // The sound levels the engine reads back at startup (getBooleanPreference / getFloatPreference). Same keys and
    // rules as Android: a level of 0 also switches that sound off.
    static void setAppDefaultLevels(JFloat music, JFloat sfx) {
        auto& p = Prefs::activity();
        p.putBool("play_music", music > 0.0f);
        p.putFloat("slider_music", music > 0.0f ? music : 0.0f);
        p.putBool("play_sfx", sfx > 0.0f);
        p.putFloat("slider_sfx", sfx > 0.0f ? sfx : 0.0f);
        Log::info(TAG, "Sound levels: music %.2f, effects %.2f", music, sfx);
    }
    static JBoolean getBooleanPreference(JStr k) { return Prefs::activity().getBool(str(k), false); }
    static JFloat getFloatPreference(JStr k) { return Prefs::activity().getFloat(str(k), 0.0f); }
    static JInt getDeviceDPIThreshold() { return 320; }
    static void showDialogNoButton(JStr t, JStr m) { dialog(t, m, {}); }
    static void showDialog(JStr t, JStr m, JStr b1) { dialog(t, m, {b1}); }
    static void showDialogTwoButton(JStr t, JStr m, JStr b1, JStr b2) { dialog(t, m, {b1, b2}); }
    static void showDialogThreeButtonCancelable(JStr t, JStr m, JStr b1, JStr b2, JStr b3) { dialog(t, m, {b1, b2, b3}); }
    static void showNetworkUnavailableError(JStr t, JStr m, JStr b1, JStr b2) { dialog(t, m, {b1, b2}); }
    static void showMobileDataError(JStr t, JStr m, JStr b1, JStr b2, JStr b3) { dialog(t, m, {b1, b2, b3}); }
    static void setRequiredDiskSpace(JLong bytes) { Log::warn(TAG, "setRequiredDiskSpace %lld", (long long)bytes); }
    static JStr getAndroidID() { return jstr(persistentId("android_id", 8)); }
    static JStr getUniqueDeviceID() { return jstr(sha256Hex(persistentId("android_id", 8))); }
    static JStr getIPAddress() { return jstr("192.168.1.2"); }
    static JStr getTelephonyCountryCode() { return jstr("us"); }
    static JStr modifyStringForLocale(JStr op, JStr, JStr s) {
        if(str(op) == "make_upper")
            return jstr(Language::upper(str(s)));
        if(str(op) == "make_lower")
            return jstr(Language::lower(str(s)));
        return jstr("");
    }
    static JStr getLocalDateTime(JStr, JStr ts) { return jstr(formatTimestamp(ts, 0)); }
    static JStr getLocalDate(JStr, JStr ts) { return jstr(formatTimestamp(ts, 1)); }
    static JStr getLocalTime(JStr, JStr ts) { return jstr(formatTimestamp(ts, 2)); }
    static JStr getGMTTime() { return jstr(formatTimestamp(nullptr, 0, true)); }
    static JStr getUUID() { return jstr(randomUUID()); }
    static JStr getSharedPreference(JStr k) { return jstr(Prefs::app().getString(str(k), "")); }
    static void removeSharedPreference(JStr k) { Prefs::app().remove(str(k)); }
    static void setSharedPreference(JStr k, JStr v) { Prefs::app().putString(str(k), str(v)); }
    static JStr getDateClientWasInstalled() { return jstr(installDate()); }
    static JStr getDateClientWasUpdated() { return jstr(installDate()); }
    static JStr CreateNewStringUTFSafe(std::shared_ptr<JByteArray> bytes) {
        if(!bytes)
            return jstr("");
        return jstr(std::string((const char*)bytes->getArray(), (size_t)bytes->getSize()));
    }

    static bool throttle;

private:
    static void dialog(JStr t, JStr m, std::vector<JStr> buttons) {
        GameJava::Dialog d;
        d.title = str(t);
        d.message = str(m);
        for(auto& b : buttons)
            d.buttons.push_back(str(b));
        Log::warn(TAG, "Dialog: [%s] %s (%zu buttons)", d.title.c_str(), d.message.c_str(), d.buttons.size());
        std::lock_guard<std::mutex> lock(g_dialogMutex);
        g_dialogs.push_back(std::move(d));
    }
    static std::string installDate() {
        auto& p = Prefs::get(kInstallPrefs);
        std::string v = p.getString("install_date");
        if(v.empty()) {
            time_t now = time(nullptr);
            struct tm t;
            gmtime_r(&now, &t);
            char b[32];
            strftime(b, sizeof(b), "%Y-%m-%d-%H:%M:%S", &t);
            v = b;
            p.putString("install_date", v);
        }
        return v;
    }
};
bool ScorpioJavaUtils::throttle = false;
BEGIN_NATIVE_DESCRIPTOR(ScorpioJavaUtils){Function<&ScorpioJavaUtils::saveLogToDisk>{}, "saveLogToDisk"},
    {Function<&ScorpioJavaUtils::isOtherMusicPlaying>{}, "isOtherMusicPlaying"},
    {Function<&ScorpioJavaUtils::getAudioFocus>{}, "getAudioFocus"},
    {Function<&ScorpioJavaUtils::IsVideoStoredForResuming>{}, "IsVideoStoredForResuming"},
    {Function<&ScorpioJavaUtils::displayVideo>{}, "displayVideo"},
    {Function<&ScorpioJavaUtils::suspendVideo>{}, "suspendVideo"},
    {Function<&ScorpioJavaUtils::stopVideoIfPlaying>{}, "stopVideoIfPlaying"},
    {Function<&ScorpioJavaUtils::resumeVideo>{}, "resumeVideo"},
    {Function<&ScorpioJavaUtils::resumePreviousVideo>{}, "resumePreviousVideo"},
    {Function<&ScorpioJavaUtils::clearPreviousVideo>{}, "clearPreviousVideo"},
    {Function<&ScorpioJavaUtils::enableDisplayThrottle>{}, "enableDisplayThrottle"},
    {Function<&ScorpioJavaUtils::disableDisplayThrottle>{}, "disableDisplayThrottle"},
    {Function<&ScorpioJavaUtils::SetLocalErrorRedirect>{}, "SetLocalErrorRedirect"},
    {Function<&ScorpioJavaUtils::displayWebviewURIFromLocal>{}, "displayWebviewURIFromLocal"},
    {Function<&ScorpioJavaUtils::displayWebviewURI>{}, "displayWebviewURI"},
    {Function<&ScorpioJavaUtils::displayPostWebviewURI>{}, "displayPostWebviewURI"},
    {Function<&ScorpioJavaUtils::triggerBrowserWithURL>{}, "triggerBrowserWithURL"},
    {Function<&ScorpioJavaUtils::displayWebviewSrc>{}, "displayWebviewSrc"},
    {Function<&ScorpioJavaUtils::setHasLanguageChanged>{}, "setHasLanguageChanged"},
    {Function<&ScorpioJavaUtils::getLanguage>{}, "getLanguage"},
    {Function<&ScorpioJavaUtils::setAppDefaultLevels>{}, "setAppDefaultLevels"},
    {Function<&ScorpioJavaUtils::getBooleanPreference>{}, "getBooleanPreference"},
    {Function<&ScorpioJavaUtils::getFloatPreference>{}, "getFloatPreference"},
    {Function<&ScorpioJavaUtils::getDeviceDPIThreshold>{}, "getDeviceDPIThreshold"},
    {Function<&ScorpioJavaUtils::showDialogNoButton>{}, "showDialogNoButton"},
    {Function<&ScorpioJavaUtils::showDialog>{}, "showDialog"},
    {Function<&ScorpioJavaUtils::showDialogTwoButton>{}, "showDialogTwoButton"},
    {Function<&ScorpioJavaUtils::showDialogThreeButtonCancelable>{}, "showDialogThreeButtonCancelable"},
    {Function<&ScorpioJavaUtils::showNetworkUnavailableError>{}, "showNetworkUnavailableError"},
    {Function<&ScorpioJavaUtils::showMobileDataError>{}, "showMobileDataError"},
    {Function<&ScorpioJavaUtils::setRequiredDiskSpace>{}, "setRequiredDiskSpace"},
    {Function<&ScorpioJavaUtils::getAndroidID>{}, "getAndroidID"},
    {Function<&ScorpioJavaUtils::getUniqueDeviceID>{}, "getUniqueDeviceID"},
    {Function<&ScorpioJavaUtils::getIPAddress>{}, "getIPAddress"},
    {Function<&ScorpioJavaUtils::getTelephonyCountryCode>{}, "getTelephonyCountryCode"},
    {Function<&ScorpioJavaUtils::modifyStringForLocale>{}, "modifyStringForLocale"},
    {Function<&ScorpioJavaUtils::getLocalDateTime>{}, "getLocalDateTime"},
    {Function<&ScorpioJavaUtils::getLocalDate>{}, "getLocalDate"},
    {Function<&ScorpioJavaUtils::getLocalTime>{}, "getLocalTime"},
    {Function<&ScorpioJavaUtils::getGMTTime>{}, "getGMTTime"},
    {Function<&ScorpioJavaUtils::getUUID>{}, "getUUID"},
    {Function<&ScorpioJavaUtils::getSharedPreference>{}, "getSharedPreference"},
    {Function<&ScorpioJavaUtils::removeSharedPreference>{}, "removeSharedPreference"},
    {Function<&ScorpioJavaUtils::setSharedPreference>{}, "setSharedPreference"},
    {Function<&ScorpioJavaUtils::getDateClientWasInstalled>{}, "getDateClientWasInstalled"},
    {Function<&ScorpioJavaUtils::getDateClientWasUpdated>{}, "getDateClientWasUpdated"},
    {Function<&ScorpioJavaUtils::CreateNewStringUTFSafe>{}, "CreateNewStringUTFSafe"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// com.ea.simpsons.ScorpioJNI: Java-side statics the engine calls (its natives are exported by libscorpio).
class ScorpioJNI : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/ScorpioJNI")
    static JStr getCurrentMacHash() { return jstr("02:00:00:00:00:00"); }
    static JLong GetStartTime() { return startTimeMs(); }
    static JInt GetUptime() { return (JInt)(nowMs() - startTimeMs()); }
    static void goToEaStore(JStr) {}
    static void goToStore(JStr) {}
    static void SetSleepEnabled(JBoolean) {}
    static JInt getHorizontalMargin() { return 0; }
    static JFloat getSystemAudioLevel() { return 1.0f; }
    // showKeyboard(maxCharacters, keyboardType, totalKeyboardTypes, title, hint, field, width, height)
    static void showKeyboard(JInt maxChars, JInt type, JInt, JStr title, JStr hint, JStr field, JInt, JInt) {
        GameJava::Dialog d;
        d.kind = GameJava::Dialog::KEYBOARD;
        d.title = str(title);
        d.text = str(field);
        d.hint = str(hint);
        d.maxChars = maxChars;
        d.keyboardType = type;
        Log::info(TAG, "showKeyboard [%s] (max %d, type %d)", d.title.c_str(), (int)maxChars, (int)type);
        std::lock_guard<std::mutex> lock(g_dialogMutex);
        g_dialogs.push_back(std::move(d));
    }
    static void showPicker(JStr title, std::shared_ptr<JArray<JString>> choices, JInt def, JInt, JInt) {
        GameJava::Dialog d;
        d.kind = GameJava::Dialog::PICKER;
        d.title = str(title);
        if(choices)
            for(JInt i = 0; i < choices->getSize(); i++)
                d.choices.push_back(str((*choices)[i]));
        d.selected = def;
        Log::info(TAG, "showPicker [%s] (%zu choices, default %d)", d.title.c_str(), d.choices.size(), (int)def);
        std::lock_guard<std::mutex> lock(g_dialogMutex);
        g_dialogs.push_back(std::move(d));
    }
    static JStr getCurrentEADeviceId() { return jstr(persistentId("ea_device_id", 16)); }
    static JBoolean getIsNimbleSynergyDataAvailable() { return true; }
    static JStr getCurrentSynergyId() { return jstr(Prefs::get(kInstallPrefs).getString("synergy_id")); }
    static JStr getOverrideSynergyId() { return jstr(""); }
    static JStr getCurrentAndroidId() { return jstr(persistentId("android_id", 8)); }
    static JStr getCurrentAdvertisingId() { return jstr(""); }
    static JBoolean getLimitAdTracking() { return true; }
    static JStr getEnvironmentBundleId() { return jstr("com.ea.game.simpsons4_row"); }
    static JStr getSynergyAppName() { return jstr("The Simpsons™: Tapped Out"); }
    static JStr getPackageName() { return jstr("com.ea.game.simpsons4_row"); }
    static JStr getFacebookAttributionId() { return jstr(""); }
    static void updateNimbleSynergyUIDOverride(JStr id) { Log::info(TAG, "updateNimbleSynergyUIDOverride %s", str(id).c_str()); }
    static void sendSynergyTelemetryEvent(JInt, JInt, JStr, JInt, JStr, JInt, JStr, JStr) {}
    static void shareImage(JStr) {}
    static void requestWriteExternalStoragePermission() {}
    static void setNimbleTrackingEnabled(JBoolean) {}
    static void unregisterForRemoteNotifications() {}
    static void registerForRemoteNotifications(JInt) {}

private:
    static long long nowMs() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }
    static long long startTimeMs() {
        static long long start = nowMs();
        return start;
    }
};
BEGIN_NATIVE_DESCRIPTOR(ScorpioJNI){Function<&ScorpioJNI::getCurrentMacHash>{}, "getCurrentMacHash"},
    {Function<&ScorpioJNI::GetStartTime>{}, "GetStartTime"},
    {Function<&ScorpioJNI::GetUptime>{}, "GetUptime"},
    {Function<&ScorpioJNI::goToEaStore>{}, "goToEaStore"},
    {Function<&ScorpioJNI::goToStore>{}, "goToStore"},
    {Function<&ScorpioJNI::SetSleepEnabled>{}, "SetSleepEnabled"},
    {Function<&ScorpioJNI::getHorizontalMargin>{}, "getHorizontalMargin"},
    {Function<&ScorpioJNI::getSystemAudioLevel>{}, "getSystemAudioLevel"},
    {Function<&ScorpioJNI::showKeyboard>{}, "showKeyboard"},
    {Function<&ScorpioJNI::showPicker>{}, "showPicker"},
    {Function<&ScorpioJNI::getCurrentEADeviceId>{}, "getCurrentEADeviceId"},
    {Function<&ScorpioJNI::getIsNimbleSynergyDataAvailable>{}, "getIsNimbleSynergyDataAvailable"},
    {Function<&ScorpioJNI::getCurrentSynergyId>{}, "getCurrentSynergyId"},
    {Function<&ScorpioJNI::getOverrideSynergyId>{}, "getOverrideSynergyId"},
    {Function<&ScorpioJNI::getCurrentAndroidId>{}, "getCurrentAndroidId"},
    {Function<&ScorpioJNI::getCurrentAdvertisingId>{}, "getCurrentAdvertisingId"},
    {Function<&ScorpioJNI::getLimitAdTracking>{}, "getLimitAdTracking"},
    {Function<&ScorpioJNI::getEnvironmentBundleId>{}, "getEnvironmentBundleId"},
    {Function<&ScorpioJNI::getSynergyAppName>{}, "getSynergyAppName"},
    {Function<&ScorpioJNI::getPackageName>{}, "getPackageName"},
    {Function<&ScorpioJNI::getFacebookAttributionId>{}, "getFacebookAttributionId"},
    {Function<&ScorpioJNI::updateNimbleSynergyUIDOverride>{}, "updateNimbleSynergyUIDOverride"},
    {Function<&ScorpioJNI::sendSynergyTelemetryEvent>{}, "sendSynergyTelemetryEvent"},
    {Function<&ScorpioJNI::shareImage>{}, "shareImage"},
    {Function<&ScorpioJNI::requestWriteExternalStoragePermission>{}, "requestWriteExternalStoragePermission"},
    {Function<&ScorpioJNI::setNimbleTrackingEnabled>{}, "setNimbleTrackingEnabled"},
    {Function<&ScorpioJNI::unregisterForRemoteNotifications>{}, "unregisterForRemoteNotifications"},
    {Function<&ScorpioJNI::registerForRemoteNotifications>{}, "registerForRemoteNotifications"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// com.bight.android.jni.JNIInterface
class JNIInterface : public JObject {
public:
    DEFINE_CLASS_NAME("com/bight/android/jni/JNIInterface")
    static void playSound(JStr) {}
    static void stop(JStr) {}
    static void closeApp() {
        Log::info(TAG, "JNIInterface.closeApp");
        g_quit = true;
    }
    static JBoolean mkdir(JStr p) {
        std::string path = BionicExtras::rewritePath(str(p).c_str());
        FileUtil::mkdirRecursive(path);
        return exists(path);
    }
    static JBoolean rmdir(JStr p) {
        std::string path = BionicExtras::rewritePath(str(p).c_str());
        if(path.empty() || path == "/" || path.find(HostPaths::root()) != 0) {
            Log::warn(TAG, "JNIInterface.rmdir refused outside the game folder: %s", path.c_str());
            return false;
        }
        run({"/bin/rm", "-rf", path});
        return !exists(path);
    }
    static void printMem(JStr) {}
};
BEGIN_NATIVE_DESCRIPTOR(JNIInterface){Constructor<JNIInterface>{}},
    {Function<&JNIInterface::playSound>{}, "playSound"},
    {Function<&JNIInterface::stop>{}, "stop"},
    {Function<&JNIInterface::closeApp>{}, "closeApp"},
    {Function<&JNIInterface::mkdir>{}, "mkdir"},
    {Function<&JNIInterface::rmdir>{}, "rmdir"},
    {Function<&JNIInterface::printMem>{}, "printMem"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
// Small services: network status, telemetry, crash reporting, notifications, billing, Facebook (all local)
class NetworkStatus : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/NetworkStatus")
    static JBoolean UsingMobileData() { return false; }
    static JStr getConnectionType() { return jstr("wifi"); }
    static JBoolean HasInternetAccess() { return true; }
};
BEGIN_NATIVE_DESCRIPTOR(NetworkStatus){Function<&NetworkStatus::UsingMobileData>{}, "UsingMobileData"},
    {Function<&NetworkStatus::getConnectionType>{}, "getConnectionType"},
    {Function<&NetworkStatus::HasInternetAccess>{}, "HasInternetAccess"},
END_NATIVE_DESCRIPTOR

class Telemetry : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/Telemetry")
    static void log3(JStr, JStr, JStr) {}
    static void log4(JStr, JStr, JStr, JStr) {}
    static void logEvent1(JStr) {}
    static void logEvent2(JStr, JStr) {}
    static void logEvent3(JStr, JStr, JStr) {}
    static void logEvent4(JStr, JStr, JStr, JStr) {}
    static void logEvent5(JStr, JStr, JStr, JStr, JStr) {}
    static void logEvent6(JStr, JStr, JStr, JStr, JStr, JStr) {}
};
BEGIN_NATIVE_DESCRIPTOR(Telemetry){Function<&Telemetry::log3>{}, "log"},
    {Function<&Telemetry::log4>{}, "log"},
    {Function<&Telemetry::logEvent1>{}, "logEvent"},
    {Function<&Telemetry::logEvent2>{}, "logEvent"},
    {Function<&Telemetry::logEvent3>{}, "logEvent"},
    {Function<&Telemetry::logEvent4>{}, "logEvent"},
    {Function<&Telemetry::logEvent5>{}, "logEvent"},
    {Function<&Telemetry::logEvent6>{}, "logEvent"},
END_NATIVE_DESCRIPTOR

class AppCenterJava : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/AppCenterJava")
    static void SetUserID(JStr) {}
    static JBoolean Initialize(JStr) { return true; }
    static void CrashTest() {}
    static void Log_(JStr) {}
    static void SetKeyS(JStr, JStr) {}
    static void SetKeyI(JStr, JInt) {}
    static void SetKeyZ(JStr, JBoolean) {}
    static void SetKeyF(JStr, JFloat) {}
};
BEGIN_NATIVE_DESCRIPTOR(AppCenterJava){Function<&AppCenterJava::SetUserID>{}, "SetUserID"},
    {Function<&AppCenterJava::Initialize>{}, "Initialize"},
    {Function<&AppCenterJava::CrashTest>{}, "CrashTest"},
    {Function<&AppCenterJava::Log_>{}, "Log"},
    {Function<&AppCenterJava::SetKeyS>{}, "SetKey"},
    {Function<&AppCenterJava::SetKeyI>{}, "SetKey"},
    {Function<&AppCenterJava::SetKeyZ>{}, "SetKey"},
    {Function<&AppCenterJava::SetKeyF>{}, "SetKey"},
END_NATIVE_DESCRIPTOR

class LocalNotificationsCenter : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/LocalNotificationsCenter")
    static void cancelNotification(JInt, JStr) {}
    static void cancelAllNotifications() {}
    static void showNotification(JInt, JStr, JStr, JInt, JStr, JStr, JInt, JStr, JStr) {}
    static void scheduleNotification(JInt, JStr, JStr, JInt, JStr, JStr, JInt, JStr, JStr) {}
};
BEGIN_NATIVE_DESCRIPTOR(LocalNotificationsCenter){Function<&LocalNotificationsCenter::cancelNotification>{}, "cancelNotification"},
    {Function<&LocalNotificationsCenter::cancelAllNotifications>{}, "cancelAllNotifications"},
    {Function<&LocalNotificationsCenter::showNotification>{}, "showNotification"},
    {Function<&LocalNotificationsCenter::scheduleNotification>{}, "scheduleNotification"},
END_NATIVE_DESCRIPTOR

// No real-money purchases: the store reports nothing purchasable.
class InAppBillingWrapper : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/mtx/InAppBillingWrapper")
    static void confirmReceiptChecked(JStr) {}
    static JInt getBillingVersion() { return 3; }
    static JBoolean isAvailableForPurchase(JStr, JStr) { return false; }
    static void onBillingServiceChanged(JStr) {}
    static JBoolean makePurchase(JStr, JStr, JStr) { return false; }
    static JBoolean restorePurchases0() { return false; }
    static void restorePurchases1(JStr) {}
    static void processUnsentJavaReceipts() {}
    static JBoolean retrieveSkuInformation(std::shared_ptr<JArray<JString>>) { return false; }
    static void confirmNotificationIdsChecked1(JStr) {}
    static void confirmNotificationIdsChecked2(JStr, JStr) {}
    static void forceConsumeForPurchases() {}
    static void logMTXItemPurchase(JStr, JStr, JStr) {}
};
BEGIN_NATIVE_DESCRIPTOR(InAppBillingWrapper){Function<&InAppBillingWrapper::confirmReceiptChecked>{}, "confirmReceiptChecked"},
    {Function<&InAppBillingWrapper::getBillingVersion>{}, "getBillingVersion"},
    {Function<&InAppBillingWrapper::isAvailableForPurchase>{}, "isAvailableForPurchase"},
    {Function<&InAppBillingWrapper::onBillingServiceChanged>{}, "onBillingServiceChanged"},
    {Function<&InAppBillingWrapper::makePurchase>{}, "makePurchase"},
    {Function<&InAppBillingWrapper::restorePurchases0>{}, "restorePurchases"},
    {Function<&InAppBillingWrapper::restorePurchases1>{}, "restorePurchases"},
    {Function<&InAppBillingWrapper::processUnsentJavaReceipts>{}, "processUnsentJavaReceipts"},
    {Function<&InAppBillingWrapper::retrieveSkuInformation>{}, "retrieveSkuInformation"},
    {Function<&InAppBillingWrapper::confirmNotificationIdsChecked1>{}, "confirmNotificationIdsChecked"},
    {Function<&InAppBillingWrapper::confirmNotificationIdsChecked2>{}, "confirmNotificationIdsChecked"},
    {Function<&InAppBillingWrapper::forceConsumeForPurchases>{}, "forceConsumeForPurchases"},
    {Function<&InAppBillingWrapper::logMTXItemPurchase>{}, "logMTXItemPurchase"},
END_NATIVE_DESCRIPTOR

class AndroidFacebookManager : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/facebook/AndroidFacebookManager")
    static JBoolean iIsLoggedIn() { return false; }
    static void iLogin() {}
    static void iLogout() {}
    static JBoolean iIsTokenValid() { return false; }
    static JBoolean iIsDataAccessExpired() { return true; }
    static void iReauthorizeDataAccess() {}
    static JStr iGetAccessToken() { return jstr(""); }
    static void iSendRequest(JStr, JStr, JStr) {}
    static void iPopulateUserDetails() {}
    static void iPopulateFriendDetails() {}
};
BEGIN_NATIVE_DESCRIPTOR(AndroidFacebookManager){Function<&AndroidFacebookManager::iIsLoggedIn>{}, "iIsLoggedIn"},
    {Function<&AndroidFacebookManager::iLogin>{}, "iLogin"},
    {Function<&AndroidFacebookManager::iLogout>{}, "iLogout"},
    {Function<&AndroidFacebookManager::iIsTokenValid>{}, "iIsTokenValid"},
    {Function<&AndroidFacebookManager::iIsDataAccessExpired>{}, "iIsDataAccessExpired"},
    {Function<&AndroidFacebookManager::iReauthorizeDataAccess>{}, "iReauthorizeDataAccess"},
    {Function<&AndroidFacebookManager::iGetAccessToken>{}, "iGetAccessToken"},
    {Function<&AndroidFacebookManager::iSendRequest>{}, "iSendRequest"},
    {Function<&AndroidFacebookManager::iPopulateUserDetails>{}, "iPopulateUserDetails"},
    {Function<&AndroidFacebookManager::iPopulateFriendDetails>{}, "iPopulateFriendDetails"},
END_NATIVE_DESCRIPTOR

// Background DLC downloads (Android DownloadManager). Logged for now; the engine's own downloader is native.
class BackgroundDownloaderJava : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/simpsons/BackgroundDownloaderJava")
    static JBoolean Initialize(JStr cache) {
        Log::info(TAG, "BackgroundDownloaderJava.Initialize %s", str(cache).c_str());
        return false;  // not available: the engine falls back to its in-game downloader
    }
    static void Shutdown() {}
    static void DownloadFile(JStr url, JStr, JStr key, JStr) {
        Log::warn(TAG, "BackgroundDownloaderJava.DownloadFile %s (%s) ignored", str(url).c_str(), str(key).c_str());
    }
};
BEGIN_NATIVE_DESCRIPTOR(BackgroundDownloaderJava){Function<&BackgroundDownloaderJava::Initialize>{}, "Initialize"},
    {Function<&BackgroundDownloaderJava::Shutdown>{}, "Shutdown"},
    {Function<&BackgroundDownloaderJava::DownloadFile>{}, "DownloadFile"},
END_NATIVE_DESCRIPTOR

// =============================================================================================================
namespace GameJava {

std::string writablePath() {
    return HostPaths::dataDir() + "files";
}

void prepareCoreAssets() {
    FileUtil::mkdirRecursive(writablePath());
    std::string storage = Prefs::app().getString("STORAGE");
    g_firstRun = storage != "in" && storage != "ex";
    // Android's SimpsonsActivity stores the default sound levels on first run, from its manifest's SliderMusic (0.5)
    // and SliderSFX (1.0). Without them the game reads music and sound effects as switched off. Installs made before
    // the host did this have no levels at all, so they get the defaults too.
    if(g_firstRun || !Prefs::activity().has("play_music"))
        ScorpioJavaUtils::setAppDefaultLevels(0.5f, 1.0f);
    std::string marker = writablePath() + "/.thumbsons-core-" + GAME_VERSION;
    if(exists(marker) || exists(writablePath() + "/.springfield-core-" + GAME_VERSION))  // the second: before the new name
        return;
    Log::info(TAG, "First run: copying the game's bundled core assets");
    if(extractApkAssets("core")) {
        if(FILE* f = fopen(marker.c_str(), "w"))
            fclose(f);
    }
}

std::unordered_map<std::string, void*> jnigraphicsSymbols() {
    return {
        {"AndroidBitmap_getInfo", (void*)&AndroidBitmap_getInfo},
        {"AndroidBitmap_lockPixels", (void*)&AndroidBitmap_lockPixels},
        {"AndroidBitmap_unlockPixels", (void*)&AndroidBitmap_unlockPixels},
    };
}

std::vector<Dialog> takeDialogs() {
    std::lock_guard<std::mutex> lock(g_dialogMutex);
    std::vector<Dialog> r;
    r.swap(g_dialogs);
    return r;
}

bool quitRequested() {
    return g_quit.load();
}

void registerAll(Baron::Jvm& vm) {
    vm.registerClass<ClassLoader>();
    vm.registerClass<Bitmap>();
    vm.registerClass<ImageHelperFunctions>();
    vm.registerClass<SimpsonsActivity>();
    vm.registerClass<ScorpioJavaUtils>();
    vm.registerClass<ScorpioJNI>();
    vm.registerClass<JNIInterface>();
    vm.registerClass<NetworkStatus>();
    vm.registerClass<Telemetry>();
    vm.registerClass<AppCenterJava>();
    vm.registerClass<LocalNotificationsCenter>();
    vm.registerClass<InAppBillingWrapper>();
    vm.registerClass<AndroidFacebookManager>();
    vm.registerClass<BackgroundDownloaderJava>();
}

}  // namespace GameJava

// Shared with the Nimble layer: per-install random IDs (android_id, ea_device_id, ...) kept in the install's prefs (kInstallPrefs).
std::string GameJava::installId(const char* key, int bytes) {
    return persistentId(key, bytes);
}

// The application's ClassLoader (Class.getClassLoader() of any game class).
std::shared_ptr<FakeJni::JObject> GameJava::classLoader() {
    static auto loader = std::make_shared<ClassLoader>();
    return loader;
}

// One file from the APK's assets/ folder (AssetManager.open).
bool GameJava::readApkAsset(const std::string& name, std::string& out) {
    return readApkEntry("assets/" + name, out);
}

// One file from the APK, read with the system unzip.
bool GameJava::readApkEntry(const std::string& entry, std::string& out) {
    if(entry.empty() || entry[0] == '/' || entry.find("..") != std::string::npos || entry.find_first_of("*?[]\\") != std::string::npos)
        return false;
    std::string apk = HostPaths::apkPath();
    std::string dir = HostPaths::dataDir() + "cache/";
    FileUtil::mkdirRecursive(dir);
    std::string tmp = dir + "asset-" + randomHex(8);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    const char* argv[] = {"/usr/bin/unzip", "-p", apk.c_str(), entry.c_str(), nullptr};
    pid_t pid;
    int status = -1;
    if(posix_spawn(&pid, argv[0], &fa, nullptr, const_cast<char* const*>(argv), environ) == 0)
        waitpid(pid, &status, 0);
    posix_spawn_file_actions_destroy(&fa);
    bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if(ok) {
        std::ifstream f(tmp, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        out = ss.str();
    }
    ::unlink(tmp.c_str());
    return ok;
}

bool GameJava::readRawResource(const std::string& name, const std::string& locale, std::string& out) {
    static std::mutex m;
    static std::unique_ptr<Apk::ResourceTable> table;
    {
        std::lock_guard<std::mutex> lock(m);
        if(!table) {
            std::string bytes;
            if(!readApkEntry("resources.arsc", bytes)) {
                Log::error(TAG, "Can't read the APK's resource table");
                return false;
            }
            table = std::make_unique<Apk::ResourceTable>(std::move(bytes));
        }
    }
    auto files = table->rawFiles(name);
    // "pt_PT", "pt-PT", "en": language, then optional country. Android: the closest match, else the default.
    std::string lang = locale.substr(0, 2), country;
    for(auto& c : lang)
        c = (char)tolower((unsigned char)c);
    if(locale.size() >= 5 && (locale[2] == '_' || locale[2] == '-'))
        country = locale.substr(3, 2);
    for(auto& c : country)
        c = (char)toupper((unsigned char)c);
    const Apk::RawFile* best = nullptr;
    int bestScore = -1;
    for(auto& f : files) {
        int score = f.lang.empty() ? 0 : f.lang != lang ? -1 : f.country.empty() ? 2 : f.country == country ? 3 : -1;
        if(score > bestScore) {
            best = &f;
            bestScore = score;
        }
    }
    if(!best) {
        Log::warn(TAG, "No raw resource %s in the APK", name.c_str());
        return false;
    }
    return readApkEntry(best->entry, out);
}

bool GameJava::takeLeaveRequest() {
    return g_leave.exchange(false);
}

void GameJava::queueVideo(const std::string& file, int flags) {
    GameJava::Dialog d;
    d.kind = GameJava::Dialog::VIDEO;
    d.message = file;
    d.flags = flags;
    std::lock_guard<std::mutex> lock(g_dialogMutex);
    g_dialogs.push_back(std::move(d));
}

int GameJava::takeVideoStopRequest() {
    return g_videoStop.exchange(-1);
}

int GameJava::takeVideoPauseRequest() {
    return g_videoPause.exchange(-1);
}

// ScorpioJavaUtils.mbDisplayThrottle (enableDisplayThrottle/disableDisplayThrottle from the engine).
bool GameJava::displayThrottle() {
    return ScorpioJavaUtils::throttle;
}
