#pragma once
#include <map>
#include <mutex>
#include <string>

// Android SharedPreferences, stored as small text files in the data folder's data/shared_prefs/.
// The game uses two stores: "com.bight.android.app.BGActivity" (app-wide) and "SimpsonsActivity" (activity).
// The store that holds this install's IDs (android_id, ea_device_id, synergy_id), which the built-in server knows
// the town by. Its name dates from when the app was called Springfield, and it must not change.
inline constexpr const char* kInstallPrefs = "springfield";

class Prefs {
public:
    static Prefs& get(const std::string& name);
    static Prefs& app() { return get("com.bight.android.app.BGActivity"); }
    static Prefs& activity() { return get("SimpsonsActivity"); }

    bool has(const std::string& key);
    std::string getString(const std::string& key, const std::string& def = "");
    bool getBool(const std::string& key, bool def = false);
    float getFloat(const std::string& key, float def = 0.0f);
    long long getLong(const std::string& key, long long def = 0);
    void putString(const std::string& key, const std::string& value);
    void putBool(const std::string& key, bool value) { putString(key, value ? "true" : "false"); }
    void putFloat(const std::string& key, float value) { putString(key, std::to_string(value)); }
    void putLong(const std::string& key, long long value) { putString(key, std::to_string(value)); }
    void remove(const std::string& key);

private:
    explicit Prefs(std::string path);
    void save();
    std::string path_;
    std::map<std::string, std::string> values_;
    std::mutex mutex_;
};
