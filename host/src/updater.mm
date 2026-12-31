#import <AppKit/AppKit.h>
#import <Security/Security.h>
#include "updater.h"
#include "backend.h"
#include "host_paths.h"
#include "manage.h"
#include "saves.h"
#include "settings.h"
#include <CommonCrypto/CommonDigest.h>
#include <log.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

extern char** environ;

namespace fs = std::filesystem;

namespace {

const char* TAG = "Update";
const size_t kMaxFeed = 64 * 1024;
const long long kMaxImage = 1024LL * 1024 * 1024;

NSString* ns(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}
std::string str(id v) {
    return [v isKindOfClass:[NSString class]] ? std::string([(NSString*)v UTF8String] ?: "") : "";
}
std::string info(NSString* key) {
    return str([NSBundle.mainBundle objectForInfoDictionaryKey:key]);
}

// This app's place, as it was when it started (macOS follows a bundle that's moved while it runs).
const std::string& appPath() {
    static const std::string path = [] {
        std::string exe = HostPaths::exeDir();
        const std::string inApp = ".app/Contents/MacOS/";
        if(exe.size() <= inApp.size() || exe.compare(exe.size() - inApp.size(), inApp.size(), inApp) != 0)
            return std::string();
        return exe.substr(0, exe.size() - inApp.size() + 4);
    }();
    return path;
}
long long build() {
    static const long long n = atoll(info(@"CFBundleVersion").c_str());
    return n;
}
std::string feed() {
    return info(@"ThumbsonsUpdateFeed");
}
// A test's app asks a page on this Mac (host/tests/update.sh makes such copies). Only those take plain http, and stop
// where a test says.
bool testing() {
    return feed().rfind("http://127.0.0.1:", 0) == 0;
}
void stopHere(const char* where) {
    const char* at = testing() ? getenv("THUMBSONS_TEST_UPDATE_STOP") : nullptr;
    if(at && strcmp(at, where) == 0) {
        Log::warn(TAG, "Test: killed at %s", where);
        kill(getpid(), SIGKILL);
    }
}

fs::path folder() {
    return fs::path(HostPaths::root()) / "updates";
}
fs::path stagingFor(const std::string& app) {
    return fs::path(app).parent_path() / ("." + fs::path(app).stem().string() + " update");
}

std::string readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
void keep(const fs::path& p) {
    int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd < 0)
        return;
    if(fcntl(fd, F_FULLFSYNC) != 0)
        fsync(fd);
    close(fd);
}
bool writeWhole(const fs::path& p, const std::string& text) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << text;
        f.close();
        if(!f)
            return false;
    }
    keep(tmp);
    if(rename(tmp.c_str(), p.c_str()) != 0)
        return false;
    keep(p.parent_path());
    return true;
}
// A field of what one of those files says, or `fallback`: also when there's no file, or it's damaged. Never throws.
template <class T>
T field(const nlohmann::json& j, const char* name, T fallback) {
    if(!j.is_object())
        return fallback;
    auto it = j.find(name);
    if(it == j.end())
        return fallback;
    try {
        return it->template get<T>();
    } catch(const nlohmann::json::exception&) {
        return fallback;
    }
}

nlohmann::json readJson(const fs::path& p) {
    nlohmann::json j = nlohmann::json::parse(readAll(p), nullptr, false);
    return j.is_object() ? j : nlohmann::json();
}
fs::path statePath() {
    return folder() / "state.json";
}

bool alive(pid_t pid) {
    return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM);
}

// Runs a program without a shell; `out` gets what it prints. Its environment has none of our own settings, so an app
// tried out uses its own files. False if it couldn't run, failed, or took longer than `seconds`.
bool run(const std::vector<std::string>& argv, int seconds, std::string& out) {
    out.clear();
    int fds[2];
    if(pipe(fds) != 0)
        return false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    std::vector<char*> argp, envp;
    for(auto& a : argv)
        argp.push_back((char*)a.c_str());
    argp.push_back(nullptr);
    for(char** e = environ; *e; e++)
        if(strncmp(*e, "THUMBSONS_", 10) != 0)
            envp.push_back(*e);
    envp.push_back(nullptr);
    pid_t pid = -1;
    int rc = posix_spawn(&pid, argv[0].c_str(), &fa, &attr, argp.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    close(fds[1]);
    if(rc != 0) {
        close(fds[0]);
        return false;
    }
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    auto drain = [&] {
        char buf[8192];
        ssize_t n;
        while((n = read(fds[0], buf, sizeof(buf))) > 0)
            if(out.size() < 1 << 20)
                out.append(buf, (size_t)n);
    };
    int status = 0;
    bool exited = false;
    for(auto end = CFAbsoluteTimeGetCurrent() + seconds; !exited && CFAbsoluteTimeGetCurrent() < end;) {
        drain();
        exited = waitpid(pid, &status, WNOHANG) == pid;
        if(!exited)
            usleep(20000);
    }
    drain();
    close(fds[0]);
    if(!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::atomic<bool> g_cancel{false}, g_busy{false}, g_swapped{false}, g_tidying{false}, g_checking{false};

}  // namespace

// One request: into memory (`file` nil) or a file, hashed on the way, and stopped if it's bigger than `limit`.
@interface ThumbsonsFetch : NSObject <NSURLSessionDataDelegate>
@property(nonatomic) long long limit;
@property(nonatomic) FILE* file;
@property(nonatomic, strong) NSMutableData* data;
@property(nonatomic, copy) void (^progress)(long long got);
@property(nonatomic) long long got;
@property(nonatomic) NSInteger status;
@property(nonatomic, copy) NSString* problem;
@property(nonatomic, strong) dispatch_semaphore_t finished;
- (BOOL)get:(NSURL*)url idle:(double)idle total:(double)total;
- (std::string)sha256;
@end

@implementation ThumbsonsFetch {
    CC_SHA256_CTX _sha;
}
- (BOOL)get:(NSURL*)url idle:(double)idle total:(double)total {
    CC_SHA256_Init(&_sha);
    self.finished = dispatch_semaphore_create(0);
    if(!self.file)
        self.data = [NSMutableData data];
    NSURLSessionConfiguration* cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    cfg.HTTPCookieStorage = nil;
    cfg.URLCache = nil;
    cfg.URLCredentialStorage = nil;
    cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    cfg.timeoutIntervalForRequest = idle;
    cfg.timeoutIntervalForResource = total;
    // The same for everyone: not this Mac's languages, system or versions.
    cfg.HTTPAdditionalHeaders = @{@"User-Agent" : @"The Thumbsons", @"Accept-Language" : @"en", @"Accept" : @"*/*"};
    NSURLSession* session = [NSURLSession sessionWithConfiguration:cfg delegate:self delegateQueue:nil];
    NSURLSessionDataTask* task = [session dataTaskWithURL:url];
    [task resume];
    while(dispatch_semaphore_wait(self.finished, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) != 0)
        if(self.file && g_cancel)
            [task cancel];
    [session invalidateAndCancel];
    if(!self.problem && self.status != 200)
        self.problem = [NSString stringWithFormat:@"the page answered %ld", (long)self.status];
    return self.problem == nil;
}
- (std::string)sha256 {
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_CTX copy = _sha;
    CC_SHA256_Final(d, &copy);
    char hex[2 * sizeof(d) + 1];
    for(size_t i = 0; i < sizeof(d); i++)
        snprintf(hex + 2 * i, 3, "%02x", d[i]);
    return hex;
}
- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))go {
    // The release page sends downloads on to its file server: over https only.
    go([request.URL.scheme.lowercaseString isEqualToString:@"https"] || testing() ? request : nil);
}
- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))go {
    self.status = [response isKindOfClass:[NSHTTPURLResponse class]] ? ((NSHTTPURLResponse*)response).statusCode : 0;
    if(self.status == 200 && response.expectedContentLength > self.limit)
        self.problem = @"it's bigger than it should be";
    go(self.status == 200 && !self.problem ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}
- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveData:(NSData*)data {
    if(self.problem)
        return;
    self.got += (long long)data.length;
    if(self.got > self.limit) {
        self.problem = @"it's bigger than it should be";
        [task cancel];
        return;
    }
    __block BOOL wrote = YES;
    [data enumerateByteRangesUsingBlock:^(const void* bytes, NSRange r, BOOL* stop) {
      CC_SHA256_Update(&self->_sha, bytes, (CC_LONG)r.length);
      if(self.file)
          wrote = wrote && fwrite(bytes, 1, r.length, self.file) == r.length;
      else
          [self.data appendBytes:bytes length:r.length];
    }];
    if(!wrote) {
        self.problem = [NSString stringWithFormat:@"it can't be written to this Mac's disk (%s)", strerror(errno)];
        [task cancel];
        return;
    }
    if(self.progress)
        self.progress(self.got);
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
    if(error && !self.problem && (self.status == 200 || self.status == 0))
        self.problem = error.code == NSURLErrorNotConnectedToInternet ? @"this Mac isn't online"
                       : error.code == NSURLErrorTimedOut             ? @"the page took too long to answer"
                                                                      : (error.localizedDescription ?: @"the connection failed");
    dispatch_semaphore_signal(self.finished);
}
@end

namespace {

// Whether `text` was signed with the private half of the key in this app.
bool signedByUs(const std::string& text, const std::string& signature) {
    NSData* key = [[NSData alloc] initWithBase64EncodedString:ns(info(@"ThumbsonsUpdateKey")) options:0];
    NSData* sig = [[NSData alloc] initWithBase64EncodedString:ns(signature) options:0];
    if(key.length != 65 || !sig.length)
        return false;
    NSDictionary* attrs = @{
        (id)kSecAttrKeyType : (id)kSecAttrKeyTypeECSECPrimeRandom,
        (id)kSecAttrKeyClass : (id)kSecAttrKeyClassPublic,
        (id)kSecAttrKeySizeInBits : @256
    };
    SecKeyRef k = SecKeyCreateWithData((__bridge CFDataRef)key, (__bridge CFDictionaryRef)attrs, nullptr);
    if(!k)
        return false;
    NSData* message = [NSData dataWithBytes:text.data() length:text.size()];
    bool ok = SecKeyVerifySignature(k, kSecKeyAlgorithmECDSASignatureMessageX962SHA256, (__bridge CFDataRef)message, (__bridge CFDataRef)sig, nullptr);
    CFRelease(k);
    return ok;
}

bool fromThePage(const std::string& url) {
    return url.rfind("https://", 0) == 0 || (testing() && url.rfind("http://127.0.0.1:", 0) == 0);
}

// update.json: {"update": the text that's signed (JSON itself), "signature": base64}.
bool parseFeed(const std::string& text, Updater::Release& r, std::string& why) {
    nlohmann::json outer = nlohmann::json::parse(text, nullptr, false);
    if(!outer.is_object() || !outer["update"].is_string() || !outer["signature"].is_string()) {
        why = "the page didn't answer with an update";
        return false;
    }
    std::string signedText = outer["update"];
    if(!signedByUs(signedText, outer["signature"])) {
        why = "what the page says isn't signed by The Thumbsons";
        return false;
    }
    nlohmann::json j = nlohmann::json::parse(signedText, nullptr, false);
    try {
        r.version = j.at("version");
        r.build = j.at("build");
        r.minMacOS = j.at("minMacOS");
        r.url = j.at("url");
        r.size = j.at("size");
        r.sha256 = j.at("sha256");
        for(auto& n : j.at("notes"))
            if(r.notes.size() < 6)
                r.notes.push_back(n);
    } catch(const std::exception&) {
        why = "the page's update has something missing";
        return false;
    }
    if(r.version.empty() || r.version.size() > 20 || r.version.find_first_not_of("0123456789.") != std::string::npos ||
       r.build <= 0 || r.size <= 0 || r.size > kMaxImage || r.sha256.size() != 64 || !fromThePage(r.url)) {
        why = "the page's update doesn't make sense";
        return false;
    }
    return true;
}

bool runsHere(const std::string& minMacOS) {
    NSOperatingSystemVersion v = {0, 0, 0};
    long a = 0, b = 0, c = 0;
    sscanf(minMacOS.c_str(), "%ld.%ld.%ld", &a, &b, &c);
    v.majorVersion = a, v.minorVersion = b, v.patchVersion = c;
    return [NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:v];
}

Updater::Check ask(bool byHand) {
    Updater::Check c;
    NSURL* url = [NSURL URLWithString:ns(feed())];
    ThumbsonsFetch* f = [[ThumbsonsFetch alloc] init];
    f.limit = kMaxFeed;
    if(!url || !fromThePage(feed())) {
        c.why = "this copy has no page to ask";
        return c;
    }
    if(![f get:url idle:10 total:20]) {
        c.why = str(f.problem);
        return c;
    }
    if(!parseFeed(std::string((const char*)f.data.bytes, f.data.length), c.release, c.why))
        return c;
    c.ok = true;
    c.newer = c.release.build > build();
    c.fits = runsHere(c.release.minMacOS);
    if(c.newer && !byHand && field(readJson(folder() / "didnt-start.json"), "build", 0LL) >= c.release.build) {
        Log::info(TAG, "%s didn't start on this Mac: not offering it by itself", c.release.version.c_str());
        c.newer = false;  // only a later one is
    }
    return c;
}

// Why this copy can't be replaced where it is ("" if it can).
std::string stuck() {
    const std::string& app = appPath();
    std::string where = fs::path(app).parent_path().string();
    struct statfs s;
    if(app.find("/AppTranslocation/") != std::string::npos)
        return "macOS is running The Thumbsons from a temporary place, because it was never moved after it was downloaded. "
               "Quit, drag The Thumbsons to your Applications folder in Finder, and open it from there.";
    if(statfs(app.c_str(), &s) != 0)
        return "The Thumbsons isn't where it was when it opened. Open it again.";
    if(s.f_flags & MNT_RDONLY)
        return "The Thumbsons is running from its disk image. Quit, drag it to your Applications folder, and open it from there.";
    struct stat st;
    if(access(where.c_str(), W_OK) != 0 || access(app.c_str(), W_OK) != 0 || stat(app.c_str(), &st) != 0 || st.st_uid != getuid())
        return "This account can't change apps in " + where + ". Update from the account that put The Thumbsons there, or "
               "put the new version there by hand.";
    struct {
        u_int32_t length;
        vol_capabilities_attr_t caps;
    } __attribute__((aligned(4), packed)) v{};
    attrlist want{};
    want.bitmapcount = ATTR_BIT_MAP_COUNT;
    want.volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES;
    if(getattrlist(s.f_mntonname, &want, &v, sizeof(v), 0) != 0 ||
       !(v.caps.capabilities[VOL_CAPABILITIES_INTERFACES] & v.caps.valid[VOL_CAPABILITIES_INTERFACES] & VOL_CAP_INT_RENAME_SWAP))
        return "The disk The Thumbsons is on can't swap two apps in one step, so it isn't safe to update it there. Put the "
               "new version there by hand.";
    return "";
}

// Who else is using the town or this app ("" if no one).
std::string inUse() {
    std::string who;
    if(Backend::portState(who) != Backend::PortState::Free)
        return "The game is still running, or another program is using its save server's place" +
               (who.empty() ? std::string() : " (" + who + ")") + ". Quit it, then try again.";
    for(NSRunningApplication* a in [NSRunningApplication runningApplicationsWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier ?: @"-"])
        if(a.processIdentifier != getpid() && !a.terminated)
            return "Another copy of The Thumbsons is open. Quit it, then try again.";
    return "";
}

bool enoughSpace(const fs::path& where, long long need) {
    NSNumber* n = nil;
    NSURL* url = [NSURL fileURLWithPath:ns(where.string()) isDirectory:YES];
    [url getResourceValue:&n forKey:NSURLVolumeAvailableCapacityForImportantUsageKey error:nil];
    long long room = n.longLongValue;
    struct statfs s;
    if(room <= 0 && statfs(where.c_str(), &s) == 0)  // disks that don't say: what's free
        room = (long long)s.f_bavail * s.f_bsize;
    return room >= need;
}

// The app at `path` is whole, ours, and the version it should be.
bool rightApp(const fs::path& path, const std::string& version, long long build, bool needKey, std::string& why) {
    SecStaticCodeRef code = nullptr;
    NSURL* url = [NSURL fileURLWithPath:ns(path.string()) isDirectory:YES];
    if(SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &code) != errSecSuccess) {
        why = "the app in it can't be read";
        return false;
    }
    OSStatus rc = SecStaticCodeCheckValidity(code, kSecCSCheckAllArchitectures | kSecCSStrictValidate | kSecCSCheckNestedCode, nullptr);
    CFRelease(code);
    if(rc != errSecSuccess) {
        why = "the app in it is damaged (" + std::to_string(rc) + ")";
        return false;
    }
    NSDictionary* p = [NSDictionary dictionaryWithContentsOfURL:[url URLByAppendingPathComponent:@"Contents/Info.plist"] error:nil];
    if(str(p[@"CFBundleIdentifier"]) != str(NSBundle.mainBundle.bundleIdentifier) || str(p[@"CFBundleIdentifier"]).empty()) {
        why = "the app in it isn't The Thumbsons";
        return false;
    }
    if(str(p[@"CFBundleShortVersionString"]) != version || atoll(str(p[@"CFBundleVersion"]).c_str()) != build) {
        why = "the app in it isn't " + version;
        return false;
    }
    if(needKey && str(p[@"ThumbsonsUpdateKey"]).empty()) {
        why = "the app in it couldn't update itself again";
        return false;
    }
    if(!runsHere(str(p[@"LSMinimumSystemVersion"]))) {
        why = version + " needs macOS " + str(p[@"LSMinimumSystemVersion"]);
        return false;
    }
    return true;
}

struct Problem {
    std::string why;
    bool byHand = false;
};

// The town as an app sees it, from a copy: --can-open's answer.
nlohmann::json seenBy(const fs::path& app, const fs::path& data) {
    std::string out;
    run({(app / "Contents/MacOS/Thumbsons").string(), "--data-dir", data.string(), "--can-open"}, 90, out);
    while(!out.empty() && (out.back() == '\n' || out.back() == '\r'))
        out.pop_back();
    size_t nl = out.rfind('\n');
    nlohmann::json j = nlohmann::json::parse(nl == std::string::npos ? out : out.substr(nl + 1), nullptr, false);
    return j.is_object() ? j : nlohmann::json();
}

// Step 5: `next` opens a copy of the town (the backup's), and sees what this version sees.
bool opensTheTown(const fs::path& next, const std::string& version, const std::string& backup, std::string& why) {
    fs::path trial = folder() / "trial";
    std::error_code ec;
    fs::remove_all(trial, ec);
    fs::create_directories(trial / "saves", ec);
    fs::create_directories(trial / "data/files", ec);
    if(!ec && !backup.empty()) {
        fs::path from = fs::path(HostPaths::root()) / "update-backups" / backup;
        fs::copy(from, trial / "saves", fs::copy_options::recursive, ec);
        std::error_code e2;
        if(!ec && fs::exists(trial / "saves/game-save", e2))
            fs::rename(trial / "saves/game-save", trial / "data/files/save", ec);
    }
    if(ec) {
        why = "Your town couldn't be copied to try " + version + " on it: " + ec.message() + ".";
        fs::remove_all(trial, ec);
        return false;
    }
    nlohmann::json ours = seenBy(appPath(), trial), theirs = seenBy(next, trial);
    fs::remove_all(trial, ec);
    if(!field(ours, "ok", false)) {
        why = "This version couldn't read a copy of your town, so there was nothing to compare " + version + " with.";
        Log::warn(TAG, "Trial: this version says %s", ours.dump().c_str());
        return false;
    }
    if(!field(theirs, "ok", false)) {
        std::string said = field(theirs, "why", std::string());
        why = version + " couldn't open a copy of your town" + (said.empty() ? "" : " (" + said + ")") + ".";
        Log::warn(TAG, "Trial: %s says %s", version.c_str(), theirs.dump().c_str());
        return false;
    }
    for(auto& p : ours["players"]) {
        const nlohmann::json* same = nullptr;
        for(auto& q : theirs["players"])
            if(q.is_object() && q["id"] == p["id"])
                same = &q;
        for(const char* k : {"level", "xp", "money", "donuts", "buildings"})
            if(!same || !same->contains(k) || (*same)[k] != p[k]) {
                why = version + " didn't read a copy of your town the way this version does.";
                Log::warn(TAG, "Trial: a town's %s differs", k);
                return false;
            }
    }
    Log::info(TAG, "Trial: %s opened a copy of the town and sees the same (%zu)", version.c_str(), ours["players"].size());
    return true;
}

void detach(const fs::path& mount) {
    std::string out;
    struct statfs s;
    for(int i = 0; i < 5; i++) {
        if(statfs(mount.c_str(), &s) != 0 || mount != fs::path(s.f_mntonname))
            return;
        if(!run({"/usr/bin/hdiutil", "detach", mount.string(), "-quiet"}, 30, out))
            run({"/usr/bin/hdiutil", "detach", mount.string(), "-force", "-quiet"}, 30, out);
        usleep(200000);
    }
}

fs::path realFolder(const fs::path& p) {
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) ? fs::path(buf) : p;
}

// Downloads the disk image into updates/. `image`: where it is.
bool download(const Updater::Release& r, const Updater::Progress& say, fs::path& image, std::string& why) {
    image = folder() / ("The-Thumbsons-" + r.version + ".dmg");
    fs::path part = image;
    part += ".part";
    ThumbsonsFetch* f = [[ThumbsonsFetch alloc] init];
    f.limit = r.size;
    f.file = fopen(part.c_str(), "wb");
    if(!f.file) {
        why = std::string("The new version can't be written to this Mac's disk (") + strerror(errno) + ").";
        return false;
    }
    __block double last = 0;
    f.progress = ^(long long got) {
      double now = CFAbsoluteTimeGetCurrent();
      if(now - last > 0.1 || got == r.size) {
          last = now;
          say("Downloading " + r.version, (double)got / (double)r.size, true);
      }
    };
    bool ok = [f get:[NSURL URLWithString:ns(r.url)] idle:30 total:3600];
    ok = fclose(f.file) == 0 && ok;
    f.file = nullptr;
    std::error_code ec;
    if(g_cancel) {
        fs::remove(part, ec);
        return false;
    }
    if(!ok)
        why = "The download didn't finish: " + (f.problem ? str(f.problem) : std::string("the disk is full")) + ".";
    else if(f.got != r.size)
        why = "The download was cut short.";
    else if([f sha256] != r.sha256)
        why = "The download isn't the file it should be.";
    if(why.empty()) {
        keep(part);
        fs::rename(part, image, ec);
        if(ec)
            why = "The new version can't be put in the data folder: " + ec.message() + ".";
    }
    if(!why.empty())
        fs::remove(part, ec);
    return why.empty();
}

// Copies the app out of the disk image to `staged`.
bool unpack(const fs::path& image, const fs::path& staged, Problem& p) {
    fs::path mount = realFolder(folder()) / "mount";
    std::error_code ec;
    detach(mount);
    fs::create_directories(mount, ec);
    std::string out;
    if(!run({"/usr/bin/hdiutil", "attach", image.string(), "-readonly", "-nobrowse", "-noautoopen", "-mountpoint", mount.string(), "-quiet"}, 120, out)) {
        p.why = "macOS couldn't open the new version's disk image.";
        return false;
    }
    fs::path app;
    for(auto& e : fs::directory_iterator(mount, ec))
        if(e.path().extension() == ".app" && !e.is_symlink())
            app = e.path();
    bool ok = !app.empty() && run({"/usr/bin/ditto", app.string(), staged.string()}, 300, out);
    detach(mount);
    fs::remove(mount, ec);
    if(!ok) {
        p.why = app.empty() ? "There's no app in the new version's disk image." : "The new version couldn't be copied beside this one.";
        p.byHand = !app.empty();
    }
    return ok;
}

// The whole of it, on a background thread. `next`: what goes in (its url is empty when going back).
bool perform(const Updater::Release& next, bool back, bool onlyTry, const Updater::Progress& say, Problem& p) {
    const std::string& app = appPath();
    fs::path staging = stagingFor(app), staged = staging / fs::path(app).filename(), image;
    std::error_code ec;
    auto stop = [&](const std::string& why) {
        if(!why.empty())
            p.why = why;
        return false;
    };
    // 1
    if(!onlyTry) {
        if(std::string why = stuck(); !why.empty())
            return stop(why);
        if(std::string why = inUse(); !why.empty())
            return stop(why);
    }
    fs::create_directories(folder(), ec);
    if(ec)
        return stop("The data folder can't be written to: " + ec.message() + ".");
    long long need = (back ? 0 : next.size * 5) + 100LL * 1024 * 1024;
    if(!enoughSpace(folder(), need) || !enoughSpace(staging.parent_path(), need))
        return stop("There isn't enough free space on this Mac: it takes about " + std::to_string(need / 1000000) + " MB.");
    // 2
    say("Backing up your town", -1, true);
    std::string backup, problem;
    if(!Saves::backupForUpdate(Updater::version(), next.version, backup, problem))
        return stop("Your town couldn't be backed up (" + problem + "), so the update didn't start.");
    std::string town = Saves::signature();
    if(!backup.empty())
        for(auto& e : fs::directory_iterator(fs::path(HostPaths::root()) / "update-backups" / backup, ec)) {
            std::string id = e.path().filename().string();
            fs::path land = e.path() / (id + ".land");
            Backend::TownCheck c;
            if(fs::is_regular_file(land, ec) && (!Backend::checkTown(land.string(), c, problem) || !c.ok))
                return stop("The backup of your town couldn't be opened (" + (problem.empty() ? c.problem : problem) +
                            "), so the update didn't start.");
        }
    stopHere("backed-up");
    if(g_cancel)
        return false;
    if(!onlyTry)
        fs::remove_all(staging, ec);
    else
        staging = folder() / "try", staged = staging / fs::path(app).filename(), fs::remove_all(staging, ec);
    if(!back) {
        // 3
        say("Downloading " + next.version, 0, true);
        if(!download(next, say, image, problem = ""))
            return stop(problem);
        stopHere("downloaded");
    }
    struct Clean {
        fs::path a, b;
        bool on = true;
        ~Clean() {
            std::error_code e;
            if(on && !a.empty())
                fs::remove_all(a, e);
            if(on && !b.empty())
                fs::remove(b, e);
        }
    } clean{staging, image};
    // 4
    say("Checking " + next.version, -1, true);
    if(mkdir(staging.c_str(), 0700) != 0) {
        p.byHand = !back && (errno == EPERM || errno == EACCES);
        clean.b = p.byHand ? fs::path() : image;
        return stop(std::string("The new version can't be put beside this one (") + strerror(errno) + ").");
    }
    fs::path source = back ? fs::path(field(readJson(folder() / "previous.json"), "path", std::string())) : fs::path();
    if(back) {
        std::string out;
        if(!run({"/usr/bin/ditto", source.string(), staged.string()}, 300, out))
            return stop(next.version + " couldn't be copied beside this version.");
    } else if(!unpack(image, staged, p)) {
        if(p.byHand)
            clean.b.clear();
        return false;
    }
    stopHere("unpacked");
    if(!rightApp(staged, next.version, next.build, true, problem = ""))
        return stop(back ? next.version + " can't be used any more: " + problem + "." : "The new version wasn't installed: " + problem + ".");
    if(g_cancel)
        return false;
    // 5
    say("Trying " + next.version + " on a copy of your town", -1, true);
    if(!opensTheTown(staged, next.version, backup, problem = ""))
        return stop(problem);
    stopHere("tried");
    if(g_cancel)
        return false;
    if(onlyTry)
        return true;
    // 6. From here to the swap nothing may have changed since the backup.
    say("Installing " + next.version, -1, false);
    if(std::string why = inUse(); !why.empty())
        return stop(why);
    if(Saves::signature() != town)
        return stop("Your town changed during the update, so something else is using it. Quit it, then try again.");
    fs::remove(folder() / "started", ec);
    fs::remove(folder() / "opened", ec);
    nlohmann::json state = {{"stage", "swapping"}, {"back", back}, {"from", Updater::version()}, {"fromBuild", build()}, {"to", next.version},
                            {"toBuild", next.build}, {"app", app}, {"staged", staged.string()}, {"backup", backup},
                            {"town", town}, {"watcher", (long long)getpid()}};
    if(!writeWhole(statePath(), state.dump(2)))
        return stop("The data folder can't be written to.");
    keep(staged);
    stopHere("before-swap");
    if(renamex_np(staged.c_str(), app.c_str(), RENAME_SWAP) != 0) {
        int e = errno;
        fs::remove(statePath(), ec);
        p.byHand = !back && (e == EPERM || e == EACCES);
        if(p.byHand)
            clean.b.clear();
        return stop(std::string("macOS didn't let The Thumbsons be replaced (") + strerror(e) + ").");
    }
    stopHere("swapped");
    clean.a.clear();  // this version is there now, still running
    keep(fs::path(app).parent_path());
    keep(staging);
    state["stage"] = "swapped";
    writeWhole(statePath(), state.dump(2));
    g_swapped = true;
    Log::info(TAG, "%s is in place of %s; the town's backup is update-backups/%s", next.version.c_str(), Updater::version().c_str(), backup.c_str());
    return true;
}

// The version before this one, as `previous.json` has it.
bool previousRelease(Updater::Release& r) {
    nlohmann::json j = readJson(folder() / "previous.json");
    std::error_code ec;
    if(!j.is_object() || !fs::is_directory(field(j, "path", std::string("-")), ec))
        return false;
    r.version = field(j, "version", std::string());
    r.build = field(j, "build", 0LL);
    return !r.version.empty() && r.build > 0;
}

Updater::Outcome outcomeOf(bool ok, Problem p, const Updater::Release& r) {
    Updater::Outcome o;
    o.ok = ok;
    o.cancelled = !ok && g_cancel && p.why.empty();
    o.why = p.why;
    if(!ok && p.byHand) {
        // macOS said no: the checked disk image, for the player to put in place by hand. The town is backed up already.
        fs::path image = folder() / ("The-Thumbsons-" + r.version + ".dmg");
        std::string out;
        std::error_code ec;
        o.opened = fs::exists(image, ec) && run({"/usr/bin/open", image.string()}, 20, out);
    }
    if(ok)
        Log::info(TAG, "Ready to open %s", r.version.c_str());
    else if(o.cancelled)
        Log::info(TAG, "Cancelled: nothing was changed");
    else
        Log::warn(TAG, "Not installed: %s", o.why.c_str());
    return o;
}

void start(const Updater::Release& r, bool back, Updater::Progress progress, std::function<void(const Updater::Outcome&)> done) {
    if(g_busy.exchange(true))
        return;  // a second click
    g_cancel = false;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      @autoreleasepool {
          Problem p;
          Updater::Progress say = [progress](const std::string& step, double fraction, bool canCancel) {
              std::string s = step;
              dispatch_async(dispatch_get_main_queue(), ^{
                progress(s, fraction, canCancel);
              });
          };
          bool ok = perform(r, back, false, say, p);
          Updater::Outcome o = outcomeOf(ok, p, r);
          dispatch_async(dispatch_get_main_queue(), ^{
            g_busy = false;
            done(o);
          });
      }
    });
}

// Moves the version before to updates/previous, once its process is gone, and clears away what the update left.
void tidy(nlohmann::json state) {
    pid_t watcher = (pid_t)field(state, "watcher", 0LL);
    for(int i = 0; i < 200 && alive(watcher); i++)
        usleep(100000);
    std::error_code ec;
    fs::path staged = field(state, "staged", std::string("-")), dir = folder() / "previous";
    fs::path to = dir / field(state, "from", std::string("-")) / staged.filename();
    if(fs::is_directory(staged, ec) && !alive(watcher)) {
        fs::remove(folder() / "previous.json", ec);
        fs::remove_all(dir, ec);
        fs::create_directories(to.parent_path(), ec);
        fs::rename(staged, to, ec);
        if(!ec)
            writeWhole(folder() / "previous.json",
                       nlohmann::json({{"version", state["from"]}, {"build", state["fromBuild"]}, {"path", to.string()}}).dump(2));
        else  // the app is on another disk: the version before isn't kept
            Log::info(TAG, "The version before isn't kept: %s", ec.message().c_str());
        fs::remove_all(staged.parent_path(), ec);
    }
    fs::remove(folder() / ("The-Thumbsons-" + field(state, "to", std::string()) + ".dmg"), ec);
    fs::remove(folder() / "started", ec);
    fs::remove(folder() / "opened", ec);
    fs::remove(statePath(), ec);
    Log::info(TAG, "The update to %s is finished", field(state, "to", std::string()).c_str());
}

nlohmann::json g_state;  // the update this start came after, if one did
std::string g_tell;

}  // namespace

namespace Updater {

std::string version() {
    static const std::string v = appPath().empty() ? "" : info(@"CFBundleShortVersionString");
    return v;
}
bool available() {
    return !appPath().empty() && !feed().empty() && !info(@"ThumbsonsUpdateKey").empty() && build() > 0;
}
std::string page() {
    return available() ? info(@"ThumbsonsReleasePage") : "";
}

void check(bool byHand, std::function<void(const Check&)> done) {
    g_checking = true;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      @autoreleasepool {
          Check c = ask(byHand);
          if(!c.ok)
              Log::info(TAG, "Couldn't check for a new version: %s", c.why.c_str());
          else
              Log::info(TAG, c.newer ? "%s is out (this is %s)" : "The latest is %s; this is %s", c.release.version.c_str(), version().c_str());
          dispatch_async(dispatch_get_main_queue(), ^{
            done(c);
            g_checking = false;
          });
      }
    });
}

void install(const Release& release, Progress progress, std::function<void(const Outcome&)> done) {
    start(release, false, progress, done);
}

std::string previousVersion() {
    Release r;
    return available() && previousRelease(r) ? r.version : "";
}
void goBack(Progress progress, std::function<void(const Outcome&)> done) {
    Release r;
    if(!previousRelease(r)) {
        Outcome o;
        o.why = "The version before isn't here any more.";
        done(o);
        return;
    }
    start(r, true, progress, done);
}

bool tidying() {
    return g_tidying || g_checking;
}
void cancel() {
    g_cancel = true;
}
bool swapped() {
    return g_swapped;
}

void reopenAndWatch(const std::vector<std::string>& more) {
    nlohmann::json state = readJson(statePath());
    if(!g_swapped || !state.is_object())
        return;
    HostPaths::unlockData();  // the app that opens takes it
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];  // out of the Dock: the new one is there
    std::string app = state["app"], staged = state["staged"], out;
    std::vector<std::string> opening = {"/usr/bin/open", "-n", app, "--args"};
    if(const char* data = getenv("THUMBSONS_DATA"); data && *data)
        opening.insert(opening.end(), {"--data-dir", data});
    opening.insert(opening.end(), more.begin(), more.end());
    auto wait = [](double seconds) {
        @autoreleasepool {
            [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
        }
    };
    bool asked = run(opening, 60, out);
    Log::info(TAG, "Opening %s: %s", field(state, "to", std::string()).c_str(), asked ? "asked macOS to" : "macOS couldn't");
    double began = CFAbsoluteTimeGetCurrent();
    // A test can shorten the waits; a player's Mac may take its time over a new app's first start.
    const char* quick = testing() ? getenv("THUMBSONS_TEST_UPDATE_WAIT") : nullptr;
    const double toStart = quick ? atof(quick) : 60, toOpen = quick ? atof(quick) * 10 : 900;
    auto running = [] {
        for(NSRunningApplication* a in [NSRunningApplication runningApplicationsWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier ?: @"-"])
            if(a.processIdentifier != getpid() && !a.terminated)
                return true;
        return false;
    };
    std::string failed;
    while(true) {
        std::error_code ec;
        if(fs::exists(folder() / "opened", ec))
            return;  // its launcher is up
        pid_t pid = (pid_t)atoi(readAll(folder() / "started").c_str());
        double waited = CFAbsoluteTimeGetCurrent() - began;
        if(pid > 0 && !alive(pid)) {
            if(!fs::exists(folder() / "opened", ec))
                failed = "stopped before its launcher was up";
            break;
        }
        if(pid <= 0 && (!asked || waited > toStart) && !running()) {
            failed = "never started";
            break;
        }
        if(waited > toOpen) {
            // It's running, only slow, or stuck: never taken from under it. (One the player quits before this is put
            // back, above.)
            Log::warn(TAG, "%s is running, but its launcher isn't up after %.0f s: leaving it", field(state, "to", std::string()).c_str(), waited);
            return;
        }
        wait(0.1);
    }
    if(failed.empty())
        return;
    Log::error(TAG, "%s %s: putting %s back", field(state, "to", std::string()).c_str(), failed.c_str(), field(state, "from", std::string()).c_str());
    if(std::string who = inUse(); !who.empty()) {
        Log::error(TAG, "Not putting it back: %s", who.c_str());
        return;
    }
    if(renamex_np(staged.c_str(), app.c_str(), RENAME_SWAP) != 0) {
        Log::error(TAG, "It couldn't be put back: %s", strerror(errno));
        return;
    }
    keep(fs::path(app).parent_path());
    state["stage"] = "put back";
    writeWhole(statePath(), state.dump(2));
    if(!field(state, "back", false))
        writeWhole(folder() / "didnt-start.json", nlohmann::json({{"build", state["toBuild"]}, {"version", state["to"]}}).dump(2));
    run(opening, 60, out);
}

void starting() {
    if(appPath().empty())
        return;
    nlohmann::json state = readJson(statePath());
    if(!state.is_object() || field(state, "app", std::string()) != appPath())
        return;  // no update, or another copy's
    std::error_code ec;
    if(build() == field(state, "toBuild", -1LL)) {
        writeWhole(folder() / "started", std::to_string(getpid()));
        bool same = Saves::signature() == field(state, "town", std::string());
        g_state = state;
        g_tell = nlohmann::json({{"kind", field(state, "back", false) ? "back" : "updated"}, {"version", state["to"]},
                                 {"from", state["from"]}, {"same", same}}).dump();
        Log::info(TAG, "First start of %s after %s; the town is %s", version().c_str(), field(state, "from", std::string()).c_str(),
                  same ? "as it was left" : "not as it was left");
    } else if(build() == field(state, "fromBuild", -1LL)) {
        // It was stopped before the apps changed places, or they changed back: this version stays.
        if(field(state, "stage", std::string()) == "put back")
            g_tell = nlohmann::json({{"kind", "failed"}, {"version", state["to"]}, {"from", state["from"]},
                                     {"same", Saves::signature() == field(state, "town", std::string())}}).dump();
        Log::info(TAG, "%s didn't go in (%s): clearing up", field(state, "to", std::string()).c_str(), field(state, "stage", std::string()).c_str());
        fs::path staging = fs::path(field(state, "staged", std::string("-"))).parent_path();
        pid_t watcher = (pid_t)field(state, "watcher", 0LL);
        for(int i = 0; i < 50 && alive(watcher); i++)
            usleep(100000);
        if(staging == stagingFor(appPath()))
            fs::remove_all(staging, ec);
        fs::remove(statePath(), ec);
    }
}

std::string launcherUp() {
    if(appPath().empty())
        return "";
    if(g_state.is_object()) {
        writeWhole(folder() / "opened", std::to_string(build()));
        nlohmann::json state = g_state;
        g_state = nlohmann::json();
        g_tidying = true;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
          tidy(state);
          g_tidying = false;
        });
    } else if(!g_busy && !readJson(statePath()).is_object()) {
        // What an update that was stopped part way left (a crash, a power cut): nothing of it was in use.
        std::error_code ec;
        detach(realFolder(folder()) / "mount");
        for(const char* x : {"mount", "trial", "try", "started", "opened"})
            fs::remove_all(folder() / x, ec);
        for(auto& e : fs::directory_iterator(folder(), ec))
            if(e.path().extension() == ".part" || e.path().extension() == ".dmg")
                fs::remove(e.path(), ec);
        fs::path staging = stagingFor(appPath());
        if(available() && fs::is_directory(staging, ec))
            fs::remove_all(staging, ec);
    }
    std::string t = g_tell;
    g_tell.clear();
    return t;
}

std::string canOpen(bool& ok) {
    nlohmann::json out = {{"ok", false}, {"version", version()}, {"build", build()}, {"format", Manage::kTownFormat}};
    std::string text, error;
    ok = false;
    if(Manage::townFormat() > Manage::kTownFormat) {
        out["why"] = "a newer version saved it";
        return out.dump();
    }
    if(!dlopen((HostPaths::angleDir() + "/libGLESv2.dylib").c_str(), RTLD_NOW | RTLD_LOCAL)) {
        out["why"] = "its graphics library doesn't load";
        return out.dump();
    }
    if(!Manage::readMods(text, error)) {
        out["why"] = error;
        return out.dump();
    }
    nlohmann::json r = nlohmann::json::parse(text, nullptr, false), players = nlohmann::json::array();
    for(auto& p : r["players"]) {
        std::string id = field(p, "id", std::string());
        Backend::TownCheck c;
        if(!Backend::checkTown(HostPaths::root() + "saves/" + id + "/" + id + ".land", c, error) || !c.ok) {
            out["why"] = error.empty() ? c.problem : error;
            return out.dump();
        }
        players.push_back({{"id", id}, {"level", p["level"]}, {"xp", p["xp"]}, {"money", p["money"]}, {"donuts", p["donuts"]},
                           {"buildings", c.buildings}});
    }
    out["players"] = players;
    out["ok"] = ok = true;
    return out.dump();
}

bool tryUpdate(std::string& said) {
    Check c = ask(true);
    if(!c.ok) {
        said = "Couldn't check: " + c.why + ".";
        return false;
    }
    if(c.release.build < build()) {
        said = "The page offers " + c.release.version + ", older than this one.";
        return false;
    }
    Problem p;
    if(!perform(c.release, false, true, [](const std::string&, double, bool) {}, p)) {
        said = p.why;
        return false;
    }
    said = c.release.version + " (build " + std::to_string(c.release.build) + ") is signed, downloads whole, and opens a copy of the town.";
    return true;
}

bool runNow(bool back, std::string& said) {
    Release r;
    if(back) {
        if(!previousRelease(r)) {
            said = "The version before isn't here.";
            return false;
        }
    } else {
        Check c = ask(false);
        if(!c.ok || !c.newer || !c.fits) {
            said = !c.ok ? "Couldn't check: " + c.why + "." : !c.newer ? "This is the latest version." : c.release.version + " needs macOS " + c.release.minMacOS + ".";
            return false;
        }
        r = c.release;
    }
    Problem p;
    std::string last;
    bool ok = perform(r, back, false, [&last](const std::string& step, double, bool) {
        if(step != last)
            printf("%s\n", step.c_str()), fflush(stdout);
        last = step;
    }, p);
    said = ok ? r.version + " is in place." : p.why;
    return ok;
}

}  // namespace Updater
