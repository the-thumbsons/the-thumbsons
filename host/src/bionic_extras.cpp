#include "bionic_extras.h"

#include <libc_shim.h>
#include <log.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <arpa/inet.h>
#include <fts.h>
#include <netdb.h>
#include <set>
#include <string>
#include <mutex>
#include <regex.h>
#include <setjmp.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>
#include <zlib.h>

extern "C" void _tlv_atexit(void (*termfunc)(void* objAddr), void* objAddr);

namespace {

const char* TAG = "bionic";

}  // namespace

// Paths: the game uses Android paths; apply the same prefix rewrite libc-shim applies to every file call.
std::string BionicExtras::rewritePath(const char* path) {
    if(!path)
        return {};
    size_t len = strlen(path);
    for(auto&& kv : shim::rewrite_filesystem_access) {
        if(len >= kv.first.size() && !memcmp(path, kv.first.data(), kv.first.size()) && kv.second.rfind(kv.first, 0) != 0)
            return kv.second + std::string(path + kv.first.size());
    }
    return path;
}

namespace {
using BionicExtras::rewritePath;

// ---------------------------------------------------------------------------------------------------------
// bionic (Android arm64) struct layouts. Same alignment rules as the host's arm64 ABI.
struct bionic_stat {
    unsigned long st_dev;
    unsigned long st_ino;
    unsigned int st_mode;
    unsigned int st_nlink;
    unsigned int st_uid;
    unsigned int st_gid;
    unsigned long st_rdev;
    unsigned long __pad0;
    long st_size;
    int st_blksize;
    int __pad1;
    long st_blocks;
    timespec st_atim;
    timespec st_mtim;
    timespec st_ctim;
    unsigned int __pad2;
    unsigned int __pad3;
};
static_assert(sizeof(bionic_stat) == 128, "bionic arm64 struct stat is 128 bytes");

struct bionic_ftsent {
    bionic_ftsent* fts_cycle;
    bionic_ftsent* fts_parent;
    bionic_ftsent* fts_link;
    long fts_number;
    void* fts_pointer;
    char* fts_accpath;
    char* fts_path;
    int fts_errno;
    int fts_symfd;
    size_t fts_pathlen;
    size_t fts_namelen;
    uint64_t fts_ino;
    uint64_t fts_dev;
    uint32_t fts_nlink;
    short fts_level;
    unsigned short fts_info;
    unsigned short fts_flags;
    unsigned short fts_instr;
    bionic_stat* fts_statp;
    char fts_name[1];
};
static_assert(offsetof(bionic_ftsent, fts_level) == 100, "bionic FTSENT layout");
static_assert(offsetof(bionic_ftsent, fts_statp) == 112, "bionic FTSENT layout");
static_assert(offsetof(bionic_ftsent, fts_name) == 120, "bionic FTSENT layout");

struct bionic_fts {
    bionic_ftsent* fts_cur;
    bionic_ftsent* fts_child;
    bionic_ftsent** fts_array;
    uint64_t fts_dev;
    char* fts_path;
    int fts_rfd;
    size_t fts_pathlen;
    int fts_nitems;
    int (*fts_compar)();
    int fts_options;
};

void toBionicStat(const struct stat& h, bionic_stat& b) {
    memset(&b, 0, sizeof(b));
    b.st_dev = (unsigned long)h.st_dev;
    b.st_ino = (unsigned long)h.st_ino;
    b.st_mode = h.st_mode;
    b.st_nlink = h.st_nlink;
    b.st_uid = h.st_uid;
    b.st_gid = h.st_gid;
    b.st_rdev = (unsigned long)h.st_rdev;
    b.st_size = h.st_size;
    b.st_blksize = h.st_blksize;
    b.st_blocks = h.st_blocks;
    b.st_atim = h.st_atimespec;
    b.st_mtim = h.st_mtimespec;
    b.st_ctim = h.st_ctimespec;
}

// ---------------------------------------------------------------------------------------------------------
// fts: wrap the host's fts, mirroring each returned entry into bionic's FTSENT layout. Paths handed back
// to the game use the Android prefix it passed in, so its own prefix arithmetic keeps working.
struct FtsWrap {
    bionic_fts pub{};  // first member: the game only sees this
    FTS* host = nullptr;
    std::vector<std::pair<std::string, std::string>> roots;  // host prefix -> game prefix
    std::unordered_map<FTSENT*, bionic_ftsent*> latest;
    std::vector<bionic_ftsent*> owned;
};

std::string toGamePath(FtsWrap* w, const char* hostPath) {
    std::string p = hostPath ? hostPath : "";
    for(auto&& r : w->roots) {
        if(p.compare(0, r.first.size(), r.first) == 0)
            return r.second + p.substr(r.first.size());
    }
    return p;
}

bionic_ftsent* mirror(FtsWrap* w, FTSENT* h) {
    if(!h)
        return nullptr;
    std::string path = toGamePath(w, h->fts_path);
    size_t namelen = h->fts_namelen;
    size_t size = sizeof(bionic_ftsent) + namelen + 1 + path.size() + 1 + sizeof(bionic_stat) + 16;
    auto* m = (bionic_ftsent*)calloc(1, size);
    char* extra = m->fts_name + namelen + 1;
    memcpy(m->fts_name, h->fts_name, namelen);
    m->fts_name[namelen] = 0;
    m->fts_path = extra;
    memcpy(m->fts_path, path.c_str(), path.size() + 1);
    m->fts_accpath = m->fts_path;  // we walk with FTS_NOCHDIR, so the access path is the full path
    m->fts_pathlen = path.size();
    m->fts_namelen = namelen;
    m->fts_errno = h->fts_errno;
    m->fts_symfd = -1;
    m->fts_ino = h->fts_ino;
    m->fts_dev = (uint64_t)h->fts_dev;
    m->fts_nlink = h->fts_nlink;
    m->fts_level = h->fts_level;
    m->fts_info = h->fts_info;
    uintptr_t st = ((uintptr_t)(extra + path.size() + 1) + 15) & ~(uintptr_t)15;
    m->fts_statp = (bionic_stat*)st;
    if(h->fts_statp && h->fts_info != FTS_NS && h->fts_info != FTS_NSOK)
        toBionicStat(*h->fts_statp, *m->fts_statp);
    auto prev = w->latest.find(h);
    if(prev != w->latest.end()) {  // keep the game's own per-entry fields across pre/post-order visits
        m->fts_number = prev->second->fts_number;
        m->fts_pointer = prev->second->fts_pointer;
    }
    w->latest[h] = m;
    w->owned.push_back(m);
    if(h->fts_parent && h->fts_parent != h && h->fts_level > FTS_ROOTPARENTLEVEL) {
        auto p = w->latest.find(h->fts_parent);
        m->fts_parent = p != w->latest.end() ? p->second : nullptr;
    }
    return m;
}

void* bionic_fts_open(char* const* paths, int options, int (*compar)(const void**, const void**)) {
    auto* w = new FtsWrap();
    std::vector<std::string> hostPaths;
    for(auto p = paths; p && *p; p++) {
        hostPaths.push_back(rewritePath(*p));
        w->roots.emplace_back(hostPaths.back(), *p);
    }
    std::vector<char*> argv;
    for(auto& s : hostPaths)
        argv.push_back(s.data());
    argv.push_back(nullptr);
    if(compar)
        Log::warn(TAG, "fts_open with a sort function: walking unsorted");
    int hostOptions = (options & 0xff) | FTS_NOCHDIR;
    w->host = fts_open(argv.data(), hostOptions, nullptr);
    if(!w->host) {
        delete w;
        return nullptr;  // errno set by the host
    }
    w->pub.fts_options = options;
    w->pub.fts_rfd = -1;
    return w;
}

void* bionic_fts_read(void* f) {
    auto* w = (FtsWrap*)f;
    FTSENT* e = fts_read(w->host);
    if(!e) {
        w->pub.fts_cur = nullptr;
        return nullptr;
    }
    // make sure the parent chain exists as mirrors
    if(e->fts_parent && w->latest.find(e->fts_parent) == w->latest.end() && e->fts_parent->fts_level >= 0)
        mirror(w, e->fts_parent);
    w->pub.fts_cur = mirror(w, e);
    return w->pub.fts_cur;
}

int bionic_fts_close(void* f) {
    auto* w = (FtsWrap*)f;
    int r = fts_close(w->host);
    for(auto* m : w->owned)
        free(m);
    delete w;
    return r;
}

// ---------------------------------------------------------------------------------------------------------
void* bionic_memrchr(const void* s, int c, size_t n) {
    auto* p = (const unsigned char*)s + n;
    while(n--) {
        if(*--p == (unsigned char)c)
            return (void*)p;
    }
    return nullptr;
}

int bionic_cxa_thread_atexit_impl(void (*dtor)(void*), void* obj, void* /*dso*/) {
    _tlv_atexit(dtor, obj);
    return 0;
}

int bionic_pthread_attr_setschedpolicy(void*, int policy) {
    // Thread scheduling policy is a hint; libc-shim creates threads with the default macOS policy.
    return (policy >= 0 && policy <= 2) ? 0 : EINVAL;
}

int bionic_getentropy(void* buf, size_t len) {
    return getentropy(buf, len);
}

}  // namespace

// ---- Network guard ---------------------------------------------------------------------------------------
// The engine links its own libcurl, and the server directory still lists EA hosts. The app talks only to
// its built-in server, so name lookups and connections to anything but loopback fail as if offline.
namespace shim {
namespace bionic {
void set_errno(int err);  // bionic errno value
}
}  // namespace shim

namespace {

using GetaddrinfoFn = int (*)(const char*, const char*, const void*, void**);
using GethostbynameFn = void* (*)(const char*);
using Gethostbyname2Fn = void* (*)(const char*, int);
using ConnectFn = int (*)(int, const void*, unsigned int);
using SendtoFn = long (*)(int, const void*, size_t, int, const void*, unsigned int);
GetaddrinfoFn g_getaddrinfo;
GethostbynameFn g_gethostbyname;
Gethostbyname2Fn g_gethostbyname2;
ConnectFn g_connect;
SendtoFn g_sendto;

constexpr int BIONIC_AF_INET = 2, BIONIC_AF_INET6 = 10;
constexpr int BIONIC_ENETUNREACH = 101;
constexpr int BIONIC_EAI_NONAME = 8;

void noteBlocked(const std::string& what) {
    static std::mutex m;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> l(m);
    if(seen.insert(what).second)
        Log::info("Network", "Not contacting %s: the app only talks to its built-in server", what.c_str());
}

bool loopbackName(const char* node) {
    if(!node)
        return true;  // passive/loopback lookups (no host name)
    std::string h = node;
    for(auto& c : h)
        c = (char)tolower((unsigned char)c);
    if(h == "localhost" || h == "localhost.")
        return true;
    in_addr a4;
    if(inet_pton(AF_INET, node, &a4) == 1)
        return (ntohl(a4.s_addr) >> 24) == 127;
    in6_addr a6;
    if(inet_pton(AF_INET6, node, &a6) == 1)
        return IN6_IS_ADDR_LOOPBACK(&a6) || (IN6_IS_ADDR_V4MAPPED(&a6) && a6.s6_addr[12] == 127);
    return false;
}

// bionic sockaddr: sa_family is a 16-bit value at offset 0; IPv4 address at 4, IPv6 address at 8.
bool loopbackAddr(const void* addr, unsigned int len, std::string& text) {
    if(!addr || len < 2)
        return true;
    uint16_t fam;
    memcpy(&fam, addr, 2);
    const unsigned char* p = (const unsigned char*)addr;
    char buf[INET6_ADDRSTRLEN] = {0};
    if(fam == BIONIC_AF_INET && len >= 8) {
        in_addr a;
        memcpy(&a, p + 4, 4);
        inet_ntop(AF_INET, &a, buf, sizeof(buf));
        text = buf;
        return (ntohl(a.s_addr) >> 24) == 127;
    }
    if(fam == BIONIC_AF_INET6 && len >= 24) {
        in6_addr a;
        memcpy(&a, p + 8, 16);
        inet_ntop(AF_INET6, &a, buf, sizeof(buf));
        text = buf;
        return IN6_IS_ADDR_LOOPBACK(&a) || (IN6_IS_ADDR_V4MAPPED(&a) && a.s6_addr[12] == 127);
    }
    return true;  // AF_UNIX and other local families
}

int guarded_getaddrinfo(const char* node, const char* service, const void* hints, void** res) {
    if(!loopbackName(node)) {
        noteBlocked(node);
        return BIONIC_EAI_NONAME;
    }
    return g_getaddrinfo(node, service, hints, res);
}
void* guarded_gethostbyname(const char* name) {
    if(!loopbackName(name)) {
        noteBlocked(name);
        h_errno = HOST_NOT_FOUND;
        return nullptr;
    }
    return g_gethostbyname(name);
}
void* guarded_gethostbyname2(const char* name, int af) {
    if(!loopbackName(name)) {
        noteBlocked(name);
        h_errno = HOST_NOT_FOUND;
        return nullptr;
    }
    return g_gethostbyname2(name, af);
}
int guarded_connect(int fd, const void* addr, unsigned int len) {
    std::string text;
    if(!loopbackAddr(addr, len, text)) {
        noteBlocked(text);
        shim::bionic::set_errno(BIONIC_ENETUNREACH);
        return -1;
    }
    uint16_t family = 0;
    if(addr && len >= 4)
        memcpy(&family, addr, 2);
    if(family == BIONIC_AF_INET || family == BIONIC_AF_INET6) {
        // Loopback, but not the built-in server's port: worth a note (once per port) when chasing failures.
        unsigned port = ((const unsigned char*)addr)[2] << 8 | ((const unsigned char*)addr)[3];
        static std::mutex m;
        static std::set<unsigned> seen;
        std::lock_guard<std::mutex> l(m);
        if(port != 4242 && seen.insert(port).second)
            Log::info("Network", "Connecting to %s port %u (not the built-in server's port)", text.c_str(), port);
    }
    return g_connect(fd, addr, len);
}
long guarded_sendto(int fd, const void* buf, size_t n, int flags, const void* addr, unsigned int len) {
    std::string text;
    if(addr && !loopbackAddr(addr, len, text)) {
        noteBlocked(text);
        shim::bionic::set_errno(BIONIC_ENETUNREACH);
        return -1;
    }
    return g_sendto(fd, buf, n, flags, addr, len);
}

}  // namespace

void BionicExtras::addTo(std::unordered_map<std::string, void*>& libc) {
    // Replace libc-shim's network entry points with loopback-only wrappers around them.
    auto wrap = [&](const char* name, void* guard, auto& original) {
        auto it = libc.find(name);
        if(it == libc.end() || !it->second) {
            Log::warn(TAG, "network guard: %s is not in the libc table", name);
            return;
        }
        original = (std::remove_reference_t<decltype(original)>)it->second;
        it->second = guard;
    };
    wrap("getaddrinfo", (void*)&guarded_getaddrinfo, g_getaddrinfo);
    wrap("gethostbyname", (void*)&guarded_gethostbyname, g_gethostbyname);
    wrap("gethostbyname2", (void*)&guarded_gethostbyname2, g_gethostbyname2);
    wrap("connect", (void*)&guarded_connect, g_connect);
    wrap("sendto", (void*)&guarded_sendto, g_sendto);

    auto add = [&](const char* name, void* fn) {
        if(!libc.count(name))
            libc[name] = fn;
    };
    // POSIX regex: bionic arm64 regex_t (32 bytes) / regmatch_t (2 x off_t) and flag values match macOS.
    add("regcomp", (void*)&::regcomp);
    add("regexec", (void*)&::regexec);
    add("regerror", (void*)&::regerror);
    add("regfree", (void*)&::regfree);
    // zlib: same API/ABI; provide everything the engine imports so nothing depends on libz.so's list.
    add("zlibVersion", (void*)&::zlibVersion);
    add("deflateReset", (void*)&::deflateReset);
    add("inflateReset", (void*)&::inflateReset);
    add("crc32", (void*)&::crc32);
    add("deflate", (void*)&::deflate);
    add("deflateEnd", (void*)&::deflateEnd);
    add("deflateInit_", (void*)&::deflateInit_);
    add("deflateInit2_", (void*)&::deflateInit2_);
    add("inflate", (void*)&::inflate);
    add("inflateEnd", (void*)&::inflateEnd);
    add("inflateInit_", (void*)&::inflateInit_);
    add("inflateInit2_", (void*)&::inflateInit2_);
    // fts directory walking (struct layouts differ: mirrored)
    add("fts_open", (void*)&bionic_fts_open);
    add("fts_read", (void*)&bionic_fts_read);
    add("fts_close", (void*)&bionic_fts_close);
    // misc
    add("memrchr", (void*)&bionic_memrchr);
    add("getentropy", (void*)&bionic_getentropy);
    add("__cxa_thread_atexit_impl", (void*)&bionic_cxa_thread_atexit_impl);
    add("pthread_attr_setschedpolicy", (void*)&bionic_pthread_attr_setschedpolicy);
    // libc-shim maps setjmp to the host's _setjmp (no signal mask), so pair siglongjmp with _longjmp.
    add("siglongjmp", (void*)&::_longjmp);
}
