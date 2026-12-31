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
    HostPaths::makeDir(HostPaths::root());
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

std::string language() {
    auto j = load();
    auto it = j.find("language");
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

bool setLanguage(const std::string& code, std::string& error) {
    auto j = load();
    j["language"] = code;
    return save(j, error);
}

bool updateChecks() {
    auto j = load();
    auto it = j.find("updateChecks");
    return it == j.end() || !it->is_boolean() || it->get<bool>();
}

bool setUpdateChecks(bool on, std::string& error) {
    auto j = load();
    j["updateChecks"] = on;
    return save(j, error);
}

Events events() {
    auto j = load();
    Events e;
    auto it = j.find("events");
    if(it == j.end() || !it->is_object())
        return e;
    std::string mode = it->value("mode", std::string("auto"));
    if(mode == "off" || mode == "pinned" || mode == "date")
        e.mode = mode;
    e.pinned = it->value("pinned", std::string());
    if(it->contains("pinnedAt") && (*it)["pinnedAt"].is_number())
        e.pinnedAt = (*it)["pinnedAt"].get<long long>();
    e.repeat = it->value("repeat", false);
    e.date = it->value("date", std::string());
    if(it->contains("dateSetAt") && (*it)["dateSetAt"].is_number())
        e.dateSetAt = (*it)["dateSetAt"].get<long long>();
    if(it->contains("seasonsOff") && (*it)["seasonsOff"].is_array())
        for(auto& k : (*it)["seasonsOff"])
            if(k.is_string())
                e.seasonsOff.insert(k.get<std::string>());
    e.story = it->value("story", true);
    if((e.mode == "pinned" && e.pinned.empty()) || (e.mode == "date" && e.date.empty()))
        e.mode = "auto";
    return e;
}

bool setEvents(const Events& e, std::string& error) {
    auto j = load();
    nlohmann::json v = {{"mode", e.mode}};
    if(e.mode == "pinned") {
        v["pinned"] = e.pinned;
        v["pinnedAt"] = e.pinnedAt;
    }
    if(e.repeat)
        v["repeat"] = true;
    if(e.mode == "date") {
        v["date"] = e.date;
        v["dateSetAt"] = e.dateSetAt;
    }
    if(!e.seasonsOff.empty())
        v["seasonsOff"] = e.seasonsOff;
    if(!e.story)
        v["story"] = false;
    j["events"] = v;
    return save(j, error);
}

std::string eventsJson() {
    Events ev = events();
    nlohmann::json v = {{"mode", ev.mode}};
    if(ev.mode == "pinned") {
        v["pinned"] = ev.pinned;
        v["pinnedAt"] = ev.pinnedAt;
        v["repeat"] = ev.repeat;
    }
    if(ev.mode == "date") {
        v["date"] = ev.date;
        v["dateSetAt"] = ev.dateSetAt;
    }
    nlohmann::json seasons = nlohmann::json::object();
    for(auto& k : ev.seasonsOff)
        seasons[k] = false;
    if(!seasons.empty())
        v["seasons"] = seasons;
    if(!ev.story)
        v["story"] = false;
    return v.dump();
}

std::string lastMod() {
    auto j = load();
    auto it = j.find("lastMod");
    return it != j.end() && it->is_object() ? it->dump() : std::string();
}

bool setLastMod(const std::string& json, std::string& error) {
    auto j = load();
    nlohmann::json v = json.empty() ? nlohmann::json() : nlohmann::json::parse(json, nullptr, false);
    if(v.is_object())
        j["lastMod"] = v;
    else
        j.erase("lastMod");
    return save(j, error);
}

}  // namespace Settings
