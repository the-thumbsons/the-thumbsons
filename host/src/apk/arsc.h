#pragma once
// Android's compiled resources: the resource table (resources.arsc) and the string pools it and binary XML
// share. Read only as far as the app needs: names of resources, default strings, and which file each
// language's res/raw/<name> became. Layout: frameworks/base/libs/androidfw/include/androidfw/ResourceTypes.h.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Apk {

// Res_value data types used here.
enum : uint8_t {
    kTypeNull = 0x00,
    kTypeReference = 0x01,
    kTypeString = 0x03,
    kTypeFloat = 0x04,
    kTypeIntDec = 0x10,
    kTypeIntHex = 0x11,
    kTypeIntBoolean = 0x12,
};

// A ResStringPool chunk at `off`, as UTF-8 strings.
std::vector<std::string> readStringPool(const std::string& d, size_t off);

struct RawFile {
    std::string lang, country, entry;  // entry: the file's path inside the APK
};

class ResourceTable {
public:
    explicit ResourceTable(std::string data);
    bool valid() const { return valid_; }

    // res/raw/<name> in each language it exists in, in table order.
    std::vector<RawFile> rawFiles(const std::string& name) const;
    // 0x7f0b0012 -> "string", "app_name"
    bool nameOf(uint32_t id, std::string& type, std::string& entry) const;
    // The string a resource has in the default configuration (values/, no qualifiers).
    bool defaultString(uint32_t id, std::string& out) const;

private:
    struct Entry {
        uint32_t id;
        std::string key;
        bool complex;
        uint8_t type;
        uint32_t data;
        bool defaultConfig;
        std::string lang, country;
    };
    std::string d_;
    bool valid_ = false;
    std::vector<std::string> values_;               // the global string pool
    std::map<uint32_t, std::string> typeNames_;     // (package << 8 | type) -> "string"
    std::vector<Entry> entries_;                    // every entry in every configuration, in table order
    std::multimap<uint32_t, size_t> byId_;          // resource id -> index in entries_

    void parse();
};

}  // namespace Apk
