#include "settings.h"
#include "host_paths.h"
#include <nlohmann/json.hpp>
#include <FileUtil.h>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace Settings {

namespace {

nlohmann::json load() {
    std::ifstream f(HostPaths::settingsPath());
    if(!f)
        return nlohmann::json::object();
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    return j.is_object() ? j : nlohmann::json::object();
}

bool save(const nlohmann::json& j, std::string& error) {
    FileUtil::mkdirRecursive(HostPaths::root());
    std::string path = HostPaths::settingsPath(), tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << j.dump(2) << "\n";
        f.close();
        if(!f) {
            error = "can't write " + tmp;
            return false;
        }
    }
    if(std::rename(tmp.c_str(), path.c_str()) != 0) {
        error = "can't replace " + path;
        return false;
    }
    return true;
}

}  // namespace

bool contentDownloads() {
    auto j = load();
    auto it = j.find("contentDownloads");
    return it != j.end() && it->is_boolean() && it->get<bool>();
}

bool setContentDownloads(bool on, std::string& error) {
    auto j = load();
    j["contentDownloads"] = on;
    j.erase("contentDownloadsForFirstSession");
    if(!save(j, error))
        return false;
    if(on)
        std::remove((HostPaths::backendDir() + "content-misses.json").c_str());
    return true;
}

bool setContentDownloadsForFirstSession(std::string& error) {
    if(!setContentDownloads(true, error))
        return false;
    auto j = load();
    j["contentDownloadsForFirstSession"] = true;
    return save(j, error);
}

bool contentDownloadsForFirstSession() {
    auto j = load();
    auto it = j.find("contentDownloadsForFirstSession");
    return contentDownloads() && it != j.end() && it->is_boolean() && it->get<bool>();
}

bool finishedSession(bool hasContent) {
    if(!hasContent || !contentDownloadsForFirstSession())
        return false;
    std::string error;
    return setContentDownloads(false, error);
}

}  // namespace Settings
