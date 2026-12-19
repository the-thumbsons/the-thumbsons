#include "prefs.h"
#include "../host_paths.h"
#include <FileUtil.h>
#include <cstdio>
#include <fstream>
#include <memory>
#include <unordered_map>

namespace {
std::string escape(const std::string& s) {
    std::string r;
    for(char c : s) {
        if(c == '\\')
            r += "\\\\";
        else if(c == '\n')
            r += "\\n";
        else if(c == '=')
            r += "\\e";
        else
            r += c;
    }
    return r;
}
std::string unescape(const std::string& s) {
    std::string r;
    for(size_t i = 0; i < s.size(); i++) {
        if(s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            r += n == 'n' ? '\n' : n == 'e' ? '=' : n;
        } else {
            r += s[i];
        }
    }
    return r;
}
}  // namespace

Prefs& Prefs::get(const std::string& name) {
    static std::mutex m;
    static std::unordered_map<std::string, std::unique_ptr<Prefs>> stores;
    std::lock_guard<std::mutex> lock(m);
    auto& p = stores[name];
    if(!p) {
        std::string dir = HostPaths::dataDir() + "shared_prefs/";
        FileUtil::mkdirRecursive(dir);
        p.reset(new Prefs(dir + name + ".prefs"));
    }
    return *p;
}

Prefs::Prefs(std::string path) : path_(std::move(path)) {
    std::ifstream f(path_);
    std::string line;
    while(std::getline(f, line)) {
        // escaped '=' never appears raw in keys, so the first raw '=' separates key and value
        auto eq = line.find('=');
        if(eq == std::string::npos)
            continue;
        values_[unescape(line.substr(0, eq))] = unescape(line.substr(eq + 1));
    }
}

void Prefs::save() {
    std::string tmp = path_ + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        for(auto& kv : values_)
            f << escape(kv.first) << '=' << escape(kv.second) << '\n';
    }
    std::rename(tmp.c_str(), path_.c_str());
}

bool Prefs::has(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    return values_.count(key) > 0;
}

std::string Prefs::getString(const std::string& key, const std::string& def) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = values_.find(key);
    return it == values_.end() ? def : it->second;
}

bool Prefs::getBool(const std::string& key, bool def) {
    std::string v = getString(key, def ? "true" : "false");
    return v == "true" || v == "1";
}

float Prefs::getFloat(const std::string& key, float def) {
    std::string v = getString(key);
    return v.empty() ? def : std::strtof(v.c_str(), nullptr);
}

long long Prefs::getLong(const std::string& key, long long def) {
    std::string v = getString(key);
    return v.empty() ? def : std::strtoll(v.c_str(), nullptr, 10);
}

void Prefs::putString(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    values_[key] = value;
    save();
}

void Prefs::remove(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(values_.erase(key))
        save();
}
