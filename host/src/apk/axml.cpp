#include "axml.h"
#include "arsc.h"

namespace Apk {

const XmlAttr* XmlElement::attr(const std::string& name) const {
    for(const auto& a : attrs)
        if(a.name == name)
            return &a;
    return nullptr;
}

bool parseBinaryXml(const std::string& d, std::vector<XmlElement>& out, std::string& error) {
    auto u8 = [&](size_t o) -> uint8_t { return o < d.size() ? (uint8_t)d[o] : 0; };
    auto u16 = [&](size_t o) -> uint16_t { return (uint16_t)(u8(o) | u8(o + 1) << 8); };
    auto u32 = [&](size_t o) -> uint32_t { return u16(o) | (uint32_t)u16(o + 2) << 16; };
    if(d.size() < 8 || u16(0) != 0x0003) {  // RES_XML_TYPE
        error = "not a compiled Android XML file";
        return false;
    }
    std::vector<std::string> strings;
    std::vector<std::string> stack;
    auto str = [&](uint32_t i) { return i < strings.size() ? strings[i] : std::string(); };
    for(size_t pos = u16(2); pos + 8 <= d.size();) {
        uint16_t type = u16(pos);
        uint32_t size = u32(pos + 4);
        if(size < 8 || size > d.size() - pos) {
            error = "damaged compiled XML (bad chunk size)";
            return false;
        }
        if(type == 0x0001) {  // the string pool
            strings = readStringPool(d, pos);
        } else if(type == 0x0102) {  // start element: header, then ResXMLTree_attrExt
            XmlElement e;
            e.tag = str(u32(pos + 20));
            e.parent = stack.empty() ? "" : stack.back();
            e.depth = (int)stack.size();
            uint16_t attrStart = u16(pos + 24), attrSize = u16(pos + 26), attrCount = u16(pos + 28);
            for(uint16_t k = 0; k < attrCount; k++) {
                size_t a = pos + 16 + attrStart + (size_t)k * attrSize;  // ResXMLTree_attribute
                if(a + 20 > pos + size)
                    break;
                XmlAttr at;
                at.name = str(u32(a + 4));
                uint32_t raw = u32(a + 8);
                at.type = u8(a + 15);
                at.data = u32(a + 16);
                if(at.type == kTypeString)
                    at.str = str(at.data);
                else if(raw != 0xffffffff)
                    at.str = str(raw);
                e.attrs.push_back(std::move(at));
            }
            stack.push_back(e.tag);
            out.push_back(std::move(e));
        } else if(type == 0x0103) {  // end element
            if(!stack.empty())
                stack.pop_back();
        }
        pos += size;
    }
    return true;
}

}  // namespace Apk
