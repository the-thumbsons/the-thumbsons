#pragma once
// Android binary XML (a compiled AndroidManifest.xml), read into a flat list of elements with typed
// attributes.
#include <cstdint>
#include <string>
#include <vector>

namespace Apk {

struct XmlAttr {
    std::string name;   // without namespace: "name", "value", "versionName"
    uint8_t type = 0;   // Res_value type (see arsc.h)
    uint32_t data = 0;
    std::string str;    // the text, for string attributes
};

struct XmlElement {
    std::string tag;
    std::string parent;  // the enclosing element's tag, "" at the top
    int depth = 0;
    std::vector<XmlAttr> attrs;
    const XmlAttr* attr(const std::string& name) const;
};

bool parseBinaryXml(const std::string& d, std::vector<XmlElement>& out, std::string& error);

}  // namespace Apk
