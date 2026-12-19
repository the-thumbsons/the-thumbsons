#include "setup.h"

#include "../apk/arsc.h"
#include "../apk/axml.h"
#include "../apk/signing.h"
#include "../apk/zip.h"
#include "../host_paths.h"

#include <nlohmann/json.hpp>

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

// The build the app was made and tested with (deps/versions.env, passed in by CMake).
#ifndef THUMBSONS_APK_PACKAGE
#error "deps/versions.env values missing: build through host/CMakeLists.txt"
#endif

namespace fs = std::filesystem;

namespace Setup {

namespace {

const char* kServer = "http://127.0.0.1:4242";  // the built-in server (backend.cpp)

bool exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

std::string fileName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string lower(std::string s) {
    for(auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

// An APK found among the inputs: a file of its own, or an entry inside a bundle.
struct Candidate {
    std::string label;      // for messages: "base.apk" or "game.xapk > config.arm64_v8a.apk"
    std::string source;     // the input it came from
    bool wholeFile = false; // the input itself (not inside a bundle)
    std::unique_ptr<Apk::Zip> zip;
};

const char* kEngine = "lib/arm64-v8a/libscorpio.so";

bool isBase(const Apk::Zip& z) {
    return z.has("AndroidManifest.xml") && z.has("resources.arsc") && z.has("classes.dex");
}

bool collect(const std::vector<std::string>& inputs, std::vector<Candidate>& out, std::string& kind, std::string& error) {
    bool bundle = false, separate = false;
    std::vector<std::string> files;
    for(const auto& in : inputs) {
        struct stat st;
        if(stat(in.c_str(), &st) != 0) {
            error = "Can't find " + in;
            return false;
        }
        if(S_ISDIR(st.st_mode)) {
            // A folder of split APKs, as copied off a phone.
            std::vector<std::string> apks;
            if(DIR* d = opendir(in.c_str())) {
                while(dirent* e = readdir(d)) {
                    std::string n = e->d_name;
                    if(n.size() > 4 && lower(n.substr(n.size() - 4)) == ".apk" && n[0] != '.')
                        apks.push_back(in + "/" + n);
                }
                closedir(d);
            }
            if(apks.empty()) {
                error = "The folder " + fileName(in) + " has no APK files in it";
                return false;
            }
            std::sort(apks.begin(), apks.end());
            files.insert(files.end(), apks.begin(), apks.end());
            separate = separate || apks.size() > 1;
        } else {
            files.push_back(in);
        }
    }
    separate = separate || files.size() > 1;
    for(const auto& f : files) {
        std::string err;
        auto z = Apk::Zip::openFile(f, err);
        if(!z) {
            error = fileName(f) + " can't be read as an Android game file (" + err + ")";
            return false;
        }
        if(z->has("AndroidManifest.xml")) {
            Candidate c;
            c.label = fileName(f);
            c.source = f;
            c.wholeFile = true;
            c.zip = std::move(z);
            out.push_back(std::move(c));
            continue;
        }
        // A bundle (.apks, .xapk): APKs inside a zip, possibly in a folder.
        bool any = false;
        for(const auto& e : z->entries()) {
            const std::string& n = e.name;
            if(n.size() <= 4 || lower(n.substr(n.size() - 4)) != ".apk")
                continue;
            std::string bytes;
            if(!z->read(e, bytes, err)) {
                error = fileName(f) + ": " + err;
                return false;
            }
            auto inner = Apk::Zip::open(Apk::Bytes::own(std::move(bytes)), err);
            if(!inner || !inner->has("AndroidManifest.xml"))
                continue;
            Candidate c;
            c.label = fileName(f) + " > " + n;
            c.source = f;
            c.zip = std::move(inner);
            out.push_back(std::move(c));
            any = true;
        }
        if(!any) {
            error = fileName(f) + " isn't an Android game file (no AndroidManifest.xml, and no APKs inside)";
            return false;
        }
        bundle = true;
    }
    kind = bundle ? "bundle" : separate ? "split APKs" : "APK";
    return true;
}

bool pick(std::vector<Candidate>& all, Candidate*& base, Candidate*& engine, std::string& error) {
    base = engine = nullptr;
    for(auto& c : all) {
        if(isBase(*c.zip)) {
            if(base) {
                error = "There are two main APKs here (" + base->label + " and " + c.label + "). Add one copy of the game at a time.";
                return false;
            }
            base = &c;
        }
        if(c.zip->has(kEngine) && !engine)
            engine = &c;
    }
    if(!base) {
        error = "The main part of the game is missing: no APK here has the game's code and resources. With split "
                "APKs, add the main one (often base.apk) too.";
        return false;
    }
    if(!engine) {
        bool otherAbi = false;
        for(auto& c : all)
            for(const auto& e : c.zip->entries())
                if(e.name.rfind("lib/", 0) == 0 && e.name.find("/libscorpio.so") != std::string::npos)
                    otherAbi = true;
        error = otherAbi ? "This copy's engine is for other phones (it has no arm64-v8a version). The Thumbsons needs "
                           "the arm64 (64-bit ARM) version of the game."
                         : "The game engine is missing. With split APKs, add the arm64 part too (its name usually "
                           "ends in arm64_v8a.apk).";
        return false;
    }
    return true;
}

std::string floatText(float f) {
    // The way the decoded manifest (jadx) that the settings were first made from shows a float, so the settings
    // stay exactly the ones the game has run with: a whole number as a 32-bit integer (Java's cast, which caps
    // large values: a 12-digit ID stored as a float reads 2147483647), anything else as the shortest text that
    // reads back as the same float.
    char b[64];
    if(!std::isnan(f) && f == std::floor(f)) {
        long long v = f >= 2147483647.0f ? 2147483647LL : f <= -2147483648.0f ? -2147483648LL : (long long)f;
        snprintf(b, sizeof(b), "%lld", v);
        return b;
    }
    for(int p = 1; p <= 9; p++) {
        snprintf(b, sizeof(b), "%.*g", p, (double)f);
        if(strtof(b, nullptr) == f)
            break;
    }
    return b;
}

std::string attrText(const Apk::XmlAttr& a, const Apk::ResourceTable& res) {
    switch(a.type) {
    case Apk::kTypeString:
        return a.str;
    case Apk::kTypeIntBoolean:
        return a.data ? "true" : "false";
    case Apk::kTypeIntDec:
        return std::to_string((int32_t)a.data);
    case Apk::kTypeIntHex: {
        char b[16];
        snprintf(b, sizeof(b), "0x%x", a.data);
        return b;
    }
    case Apk::kTypeFloat: {
        float f;
        memcpy(&f, &a.data, sizeof(f));
        return floatText(f);
    }
    case Apk::kTypeReference: {
        // Strings are filled in; any other resource is named, "@integer/name".
        std::string type, name, s;
        if(!res.nameOf(a.data, type, name))
            return "";
        if(type == "string")
            return res.defaultString(a.data, s) ? s : "";
        return "@" + type + "/" + name;
    }
    default:
        return a.str;
    }
}

// The <meta-data> settings under <application>, in manifest order, as Android hands them to the game.
bool metaData(const Apk::Zip& apk, std::vector<std::pair<std::string, std::string>>& out, std::string& error) {
    std::string manifest, table;
    if(!apk.read("AndroidManifest.xml", manifest, error) || !apk.read("resources.arsc", table, error))
        return false;
    std::vector<Apk::XmlElement> xml;
    if(!Apk::parseBinaryXml(manifest, xml, error))
        return false;
    Apk::ResourceTable res(std::move(table));
    if(!res.valid()) {
        error = "the game's resource table can't be read";
        return false;
    }
    out.clear();
    for(const auto& e : xml) {
        if(e.tag != "meta-data" || e.parent != "application")
            continue;
        const Apk::XmlAttr* key = e.attr("name");
        if(!key)
            continue;
        std::string value;
        if(const Apk::XmlAttr* v = e.attr("value"))
            value = attrText(*v, res);
        else if(const Apk::XmlAttr* r = e.attr("resource"))
            value = attrText(*r, res);
        out.emplace_back(key->str, value);
    }
    if(out.empty()) {
        error = "the game's manifest has no settings";
        return false;
    }
    return true;
}

bool plistFrom(const Apk::Zip& apk, std::string& out, std::string& error) {
    std::vector<std::pair<std::string, std::string>> settings;
    if(!metaData(apk, settings, error))
        return false;
    out.clear();
    for(auto& [key, value] : settings) {
        if(key == "MayhemServerURL")
            value = kServer;
        else if(key == "DLCLocation")
            value = std::string(kServer) + "/dlc/";
        out += key + "=" + value + "\n";
    }
    return true;
}

struct Manifest {
    std::string package, versionName;
};

bool readManifest(const Apk::Zip& apk, Manifest& m, std::string& error) {
    std::string bytes;
    std::vector<Apk::XmlElement> xml;
    if(!apk.read("AndroidManifest.xml", bytes, error) || !Apk::parseBinaryXml(bytes, xml, error))
        return false;
    for(const auto& e : xml)
        if(e.tag == "manifest") {
            if(auto a = e.attr("package"))
                m.package = a->str;
            if(auto a = e.attr("versionName"))
                m.versionName = a->str;
            return true;
        }
    error = "the manifest has no <manifest> element";
    return false;
}

// Checks a copy of the game: the right game and version, EA's signature on every part used, and exactly the
// engine the app was made for. `exact`: it is the very file the app was tested with.
bool checkCopy(Candidate* base, Candidate* engine, Manifest& m, bool& exact,
               const std::function<void(const std::string&)>& progress, std::string& error) {
    // The right game and version.
    if(!readManifest(*base->zip, m, error)) {
        error = base->label + ": " + error;
        return false;
    }
    if(m.package != THUMBSONS_APK_PACKAGE) {
        error = "This is a different app (" + m.package + "), not the game The Thumbsons plays.";
        return false;
    }
    if(m.versionName != THUMBSONS_APK_VERSION) {
        error = "This is version " + m.versionName +
                " of the game. The Thumbsons needs version " THUMBSONS_APK_VERSION " for Android.";
        return false;
    }
    progress("Game and version: " + m.package + " " + m.versionName);

    // EA's signature on every part used.
    for(Candidate* c : {base, engine}) {
        std::string cert, scheme, err;
        if(!Apk::signerCertificate(*c->zip, cert, scheme, err)) {
            error = c->label + " isn't signed (" + err + "). Use the game as EA published it.";
            return false;
        }
        if(Apk::sha256Fingerprint(cert) != THUMBSONS_APK_SIGNER_SHA256) {
            error = c->label + " is signed by someone other than EA, so it isn't the published game (or it was changed).";
            return false;
        }
        progress("Signed by EA: " + c->label + " (" + scheme + " signature)");
        if(base == engine)
            break;
    }

    // Exactly the engine the app was made for.
    std::string engineBytes;
    if(!engine->zip->read(kEngine, engineBytes, error)) {
        error = engine->label + ": " + error;
        return false;
    }
    if(Apk::sha256Hex(engineBytes) != THUMBSONS_LIBSCORPIO_SHA256) {
        error = "The game engine in this copy is different from the one The Thumbsons was made for, so it may be "
                "another build or a changed copy.";
        return false;
    }
    progress("Engine matches the one The Thumbsons was made for");
    if(base == engine && base->wholeFile) {
        const Apk::Bytes& b = base->zip->bytes();
        exact = Apk::sha256Hex(b.data, b.size) == THUMBSONS_APK_SHA256;
        if(exact)
            progress("This is exactly the file The Thumbsons was tested with");
    }

    return true;
}

bool writeFile(const std::string& path, const char* data, size_t size, std::string& error) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    for(size_t off = 0; f && off < size;) {
        size_t chunk = std::min<size_t>(size - off, 64u << 20);
        f.write(data + off, (std::streamsize)chunk);
        off += chunk;
    }
    f.close();
    if(!f) {
        error = "Can't write " + path + " (is the disk full?)";
        return false;
    }
    return true;
}

std::string isoNow() {
    char b[32];
    time_t t = time(nullptr);
    strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
    return b;
}

// Moves each staged path over its target. Old targets are set aside first and put back if a later move fails.
bool swapIn(const std::vector<std::pair<std::string, std::string>>& moves, std::string& error) {
    std::vector<std::pair<std::string, std::string>> done;  // (target, its old copy or "")
    std::error_code ec;
    for(const auto& [staged, target] : moves) {
        std::string old;
        fs::create_directories(fs::path(target).parent_path(), ec);
        if(exists(target)) {
            old = target + ".old";
            fs::remove_all(old, ec);
            fs::rename(target, old, ec);
            if(ec) {
                error = "Can't replace " + target + ": " + ec.message();
                break;
            }
        }
        fs::rename(staged, target, ec);
        if(ec) {
            error = "Can't move the new " + fileName(target) + " into place: " + ec.message();
            if(!old.empty())
                fs::rename(old, target, ec);
            break;
        }
        done.push_back({target, old});
    }
    if(done.size() != moves.size()) {
        for(auto it = done.rbegin(); it != done.rend(); ++it) {
            fs::remove_all(it->first, ec);
            if(!it->second.empty())
                fs::rename(it->second, it->first, ec);
        }
        return false;
    }
    for(const auto& d : done)
        if(!d.second.empty())
            fs::remove_all(d.second, ec);
    return true;
}

}  // namespace

std::string missing() {
    if(!exists(HostPaths::apkPath()))
        return "the game file";
    if(!exists(HostPaths::gameLibDir() + "libscorpio.so"))
        return "the game's engine libraries";
    if(!exists(HostPaths::root() + "game/plist.txt"))
        return "the game's startup settings";
    return "";
}

bool inspect(const std::vector<std::string>& inputs, Found& found, std::string& error) {
    std::vector<Candidate> all;
    Candidate *base, *engine;
    if(!collect(inputs, all, found.kind, error) || !pick(all, base, engine, error))
        return false;
    found.base = base->label;
    found.engine = engine->label;
    return true;
}

bool makePlist(const std::string& apkPath, std::string& out, std::string& error) {
    auto z = Apk::Zip::openFile(apkPath, error);
    return z && plistFrom(*z, out, error);
}

std::vector<std::string> storedInputs() {
    std::vector<std::string> in = {HostPaths::apkPath()};
    if(exists(HostPaths::engineApkPath()))
        in.push_back(HostPaths::engineApkPath());
    return in;
}

bool verify(std::vector<std::string>& report) {
    bool good = true;
    auto ok = [&](const std::string& line) { report.push_back("ok: " + line); };
    auto bad = [&](const std::string& line) {
        report.push_back("problem: " + line);
        good = false;
    };
    std::vector<Candidate> all;
    std::string kind, error;
    Candidate *base, *engine;
    if(!collect(storedInputs(), all, kind, error) || !pick(all, base, engine, error)) {
        bad("The game file kept in the data folder can't be used: " + error);
        return false;
    }
    Manifest m;
    bool exact = false;
    if(!checkCopy(base, engine, m, exact, ok, error)) {
        bad(error);
        return false;
    }
    // The engine libraries, against the ones in the game file. The engine itself is a copy pointed at the built-in
    // server (host_paths.cpp), so its original is what must match.
    int libs = 0;
    for(const auto& e : engine->zip->entries()) {
        const std::string prefix = "lib/arm64-v8a/";
        if(e.name.rfind(prefix, 0) != 0 || e.name.size() <= prefix.size() + 3 || e.name.substr(e.name.size() - 3) != ".so")
            continue;
        std::string name = e.name.substr(prefix.size()), want, have;
        if(name.find('/') != std::string::npos || name[0] == '.')
            continue;
        std::string installed = HostPaths::gameLibDir() + name;
        if(name == "libscorpio.so" && exists(installed + ".orig"))
            installed += ".orig";
        std::ifstream f(installed, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        have = ss.str();
        if(!engine->zip->read(e, want, error) || !f || have != want)
            bad("The engine library " + name + " differs from the one in the game file");
        else
            libs++;
    }
    if(libs > 0)
        ok("Engine libraries: " + std::to_string(libs) + ", the same as in the game file");
    std::string plist, current;
    {
        std::ifstream f(HostPaths::root() + "game/plist.txt", std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        current = ss.str();
    }
    if(!plistFrom(*base->zip, plist, error) || current != plist)
        bad("The startup settings differ from the ones made from the game file");
    else
        ok("Startup settings: as made from the game file");
    return good;
}

bool contentOrigin(const std::string& apkPath, std::string& out, std::string& error) {
    auto z = Apk::Zip::openFile(apkPath, error);
    std::vector<std::pair<std::string, std::string>> settings;
    if(!z || !metaData(*z, settings, error))
        return false;
    for(const auto& [key, value] : settings)
        if(key == "DLCLocation") {
            bool web = value.rfind("http://", 0) == 0 || value.rfind("https://", 0) == 0;
            if(!web || value.back() != '/' || value.find_first_of(" \"\\?#") != std::string::npos) {
                error = "the game's content address isn't a web address";
                return false;
            }
            out = value;
            return true;
        }
    error = "the game's settings have no content address";
    return false;
}

bool run(const std::vector<std::string>& inputs, const std::function<void(const std::string&)>& progress,
         std::string& error) {
    std::vector<Candidate> all;
    std::string kind;
    Candidate *base, *engine;
    progress("Reading " + std::string(inputs.size() == 1 ? fileName(inputs[0]) : std::to_string(inputs.size()) + " files"));
    if(!collect(inputs, all, kind, error) || !pick(all, base, engine, error))
        return false;
    progress("Found: " + kind + (base == engine ? " (" + base->label + ")" : " (main: " + base->label + ", engine: " + engine->label + ")"));

    Manifest m;
    bool exact = false;
    if(!checkCopy(base, engine, m, exact, progress, error))
        return false;

    // Stage everything beside the data folder's own files, then move it into place.
    std::string root = HostPaths::root();
    std::string stage = root + "setup-staging/";
    std::error_code ec;
    fs::remove_all(stage, ec);
    fs::create_directories(stage + "apk", ec);
    fs::create_directories(stage + "lib", ec);
    if(ec) {
        error = "Can't make a work folder in " + root + ": " + ec.message();
        return false;
    }
    auto fail = [&](const std::string& why) {
        error = why;
        fs::remove_all(stage, ec);
        return false;
    };
    const Apk::Bytes& apkBytes = base->zip->bytes();
    if(!writeFile(stage + "apk/game.apk", (const char*)apkBytes.data, apkBytes.size, error))
        return fail(error);
    progress("Copied the game file (" + std::to_string(apkBytes.size / (1024 * 1024)) + " MB)");
    if(engine != base) {
        const Apk::Bytes& engineApk = engine->zip->bytes();
        if(!writeFile(stage + "apk/engine.apk", (const char*)engineApk.data, engineApk.size, error))
            return fail(error);
        progress("Copied the engine part (" + std::to_string(engineApk.size / (1024 * 1024)) + " MB)");
    }
    int libs = 0;
    for(const auto& e : engine->zip->entries()) {
        const std::string prefix = "lib/arm64-v8a/";
        if(e.name.rfind(prefix, 0) != 0 || e.name.size() <= prefix.size() + 3)
            continue;
        std::string name = e.name.substr(prefix.size());
        if(name.find('/') != std::string::npos || name[0] == '.' || name.substr(name.size() - 3) != ".so")
            continue;
        std::string bytes;
        if(!engine->zip->read(e, bytes, error) || !writeFile(stage + "lib/" + name, bytes.data(), bytes.size(), error))
            return fail(engine->label + ": " + error);
        libs++;
    }
    progress("Unpacked " + std::to_string(libs) + " engine libraries");
    std::string plist;
    if(!plistFrom(*base->zip, plist, error) || !writeFile(stage + "plist.txt", plist.data(), plist.size(), error))
        return fail("Can't make the startup settings: " + error);
    progress("Wrote the startup settings");

    nlohmann::json info = {
        {"format", 1},
        {"game", m.package + " " + m.versionName},
        {"from", kind},
        {"files", nlohmann::json::array()},
        {"exactTestedFile", exact},
        {"engineSha256", THUMBSONS_LIBSCORPIO_SHA256},
        {"setUp", isoNow()},
    };
    for(const auto& in : inputs)
        info["files"].push_back(fileName(in));
    std::string infoText = info.dump(2) + "\n";
    if(!writeFile(stage + "setup.json", infoText.data(), infoText.size(), error))
        return fail(error);

    std::vector<std::pair<std::string, std::string>> moves = {
        {stage + "apk/game.apk", HostPaths::apkPath()},
        {stage + "lib", HostPaths::gameLibDir().substr(0, HostPaths::gameLibDir().size() - 1)},
        {stage + "plist.txt", root + "game/plist.txt"},
        {stage + "setup.json", root + "game/setup.json"}};
    if(engine != base)
        moves.push_back({stage + "apk/engine.apk", HostPaths::engineApkPath()});
    if(!swapIn(moves, error))
        return fail(error);
    if(engine == base)
        fs::remove(HostPaths::engineApkPath(), ec);  // left from an earlier setup from split APKs
    fs::remove_all(stage, ec);
    progress("Installed into " + root);
    return true;
}

}  // namespace Setup
