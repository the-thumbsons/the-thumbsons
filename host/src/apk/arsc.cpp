#include "arsc.h"

namespace Apk {

namespace {

struct In {
    const std::string& d;
    uint8_t u8(size_t o) const { return o < d.size() ? (uint8_t)d[o] : 0; }
    uint16_t u16(size_t o) const { return (uint16_t)(u8(o) | u8(o + 1) << 8); }
    uint32_t u32(size_t o) const { return u16(o) | (uint32_t)u16(o + 2) << 16; }
};

void appendUtf8(std::string& s, uint32_t c) {
    if(c < 0x80) {
        s += (char)c;
    } else if(c < 0x800) {
        s += (char)(0xc0 | c >> 6);
        s += (char)(0x80 | (c & 0x3f));
    } else if(c < 0x10000) {
        s += (char)(0xe0 | c >> 12);
        s += (char)(0x80 | ((c >> 6) & 0x3f));
        s += (char)(0x80 | (c & 0x3f));
    } else {
        s += (char)(0xf0 | c >> 18);
        s += (char)(0x80 | ((c >> 12) & 0x3f));
        s += (char)(0x80 | ((c >> 6) & 0x3f));
        s += (char)(0x80 | (c & 0x3f));
    }
}

}  // namespace

std::vector<std::string> readStringPool(const std::string& d, size_t off) {
    In in{d};
    std::vector<std::string> out;
    if(in.u16(off) != 0x0001)  // RES_STRING_POOL_TYPE
        return out;
    uint16_t hsize = in.u16(off + 2);
    uint32_t count = in.u32(off + 8), flags = in.u32(off + 16), start = in.u32(off + 20);
    bool utf8 = flags & 0x100;
    for(uint32_t i = 0; i < count && i < 4000000; i++) {
        size_t p = off + start + in.u32(off + hsize + 4 * (size_t)i);
        std::string s;
        if(utf8) {
            p += (in.u8(p) & 0x80) ? 2 : 1;  // the length in UTF-16 units, not needed
            size_t n = in.u8(p);
            if(n & 0x80) {
                n = ((n & 0x7f) << 8) | in.u8(p + 1);
                p += 2;
            } else {
                p += 1;
            }
            if(p + n <= d.size())
                s = d.substr(p, n);
        } else {
            size_t n = in.u16(p);
            p += 2;
            if(n & 0x8000) {
                n = ((n & 0x7fff) << 16) | in.u16(p);
                p += 2;
            }
            for(size_t k = 0; k < n && p + 2 * k + 1 < d.size(); k++) {
                uint32_t c = in.u16(p + 2 * k);
                if(c >= 0xd800 && c < 0xdc00 && k + 1 < n) {
                    uint32_t lo = in.u16(p + 2 * (k + 1));
                    if(lo >= 0xdc00 && lo < 0xe000) {
                        c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
                        k++;
                    }
                }
                appendUtf8(s, c);
            }
        }
        out.push_back(std::move(s));
    }
    return out;
}

ResourceTable::ResourceTable(std::string data) : d_(std::move(data)) {
    parse();
}

void ResourceTable::parse() {
    In in{d_};
    if(d_.size() < 12 || in.u16(0) != 0x0002)  // RES_TABLE_TYPE
        return;
    size_t p = in.u16(2);
    while(p + 8 <= d_.size()) {
        uint16_t type = in.u16(p);
        uint32_t size = in.u32(p + 4);
        if(size < 8 || size > d_.size() - p)
            break;
        if(type == 0x0001) {  // the global string pool: string values and file paths
            values_ = readStringPool(d_, p);
        } else if(type == 0x0200) {  // RES_TABLE_PACKAGE_TYPE
            size_t pkg = p;
            uint32_t pkgId = in.u32(pkg + 8);
            auto types = readStringPool(d_, pkg + in.u32(pkg + 268));
            auto keys = readStringPool(d_, pkg + in.u32(pkg + 276));
            for(size_t t = 0; t < types.size(); t++)
                typeNames_[pkgId << 8 | (uint32_t)(t + 1)] = types[t];
            for(size_t q = pkg + in.u16(pkg + 2); q + 8 <= pkg + size;) {
                uint16_t ct = in.u16(q), th = in.u16(q + 2);
                uint32_t cs = in.u32(q + 4);
                if(cs < 8 || cs > pkg + size - q)
                    break;
                if(ct == 0x0201) {  // RES_TABLE_TYPE_TYPE: one configuration of one type
                    uint8_t tid = in.u8(q + 8), flags = in.u8(q + 9);
                    uint32_t count = in.u32(q + 12), start = in.u32(q + 16);
                    size_t cfg = q + 20;
                    uint32_t cfgSize = in.u32(cfg);
                    bool isDefault = true;
                    for(size_t k = 4; k < cfgSize && cfg + k < q + th; k++)
                        if(in.u8(cfg + k)) {
                            isDefault = false;
                            break;
                        }
                    auto two = [&](size_t o) {
                        std::string s;
                        for(int k = 0; k < 2; k++)
                            if(in.u8(o + k))
                                s += (char)in.u8(o + k);
                        return s;
                    };
                    std::string lang = two(cfg + 8), country = two(cfg + 10);
                    for(uint32_t i = 0; i < count && i < 1000000; i++) {
                        uint32_t index = i, eo;
                        if(flags & 0x01) {  // FLAG_SPARSE: (entry index, offset / 4) pairs
                            index = in.u16(q + th + 4 * (size_t)i);
                            eo = in.u16(q + th + 4 * (size_t)i + 2) * 4u;
                        } else if(flags & 0x02) {  // FLAG_OFFSET16: offsets / 4, 0xffff = none
                            uint16_t v = in.u16(q + th + 2 * (size_t)i);
                            if(v == 0xffff)
                                continue;
                            eo = v * 4u;
                        } else {
                            eo = in.u32(q + th + 4 * (size_t)i);
                            if(eo == 0xffffffff)
                                continue;
                        }
                        size_t e = q + start + eo;
                        if(e + 8 > q + cs)
                            continue;
                        Entry en{};
                        en.id = pkgId << 24 | (uint32_t)tid << 16 | index;
                        uint16_t eflags = in.u16(e + 2);
                        en.complex = eflags & 0x0001;
                        uint32_t key;
                        if(eflags & 0x0008) {  // FLAG_COMPACT: key, flags with the type in the high byte, data
                            key = in.u16(e);
                            en.type = (uint8_t)(eflags >> 8);
                            en.data = in.u32(e + 4);
                        } else {
                            key = in.u32(e + 4);
                            uint16_t esize = in.u16(e);
                            if(!en.complex) {
                                en.type = in.u8(e + esize + 3);
                                en.data = in.u32(e + esize + 4);
                            }
                        }
                        if(key < keys.size())
                            en.key = keys[key];
                        en.defaultConfig = isDefault;
                        en.lang = lang;
                        en.country = country;
                        byId_.emplace(en.id, entries_.size());
                        entries_.push_back(std::move(en));
                    }
                }
                q += cs;
            }
        }
        p += size;
    }
    valid_ = !entries_.empty();
}

std::vector<RawFile> ResourceTable::rawFiles(const std::string& name) const {
    std::vector<RawFile> out;
    for(const auto& e : entries_) {
        auto t = typeNames_.find(e.id >> 16);
        if(t == typeNames_.end() || t->second != "raw" || e.complex || e.key != name)
            continue;
        if(e.type == kTypeString && e.data < values_.size())
            out.push_back({e.lang, e.country, values_[e.data]});
    }
    return out;
}

bool ResourceTable::nameOf(uint32_t id, std::string& type, std::string& entry) const {
    auto t = typeNames_.find(id >> 16);
    auto e = byId_.find(id);
    if(t == typeNames_.end() || e == byId_.end())
        return false;
    type = t->second;
    entry = entries_[e->second].key;
    return true;
}

bool ResourceTable::defaultString(uint32_t id, std::string& out) const {
    auto range = byId_.equal_range(id);
    for(auto it = range.first; it != range.second; ++it) {
        const Entry& e = entries_[it->second];
        if(e.defaultConfig && !e.complex && e.type == kTypeString && e.data < values_.size()) {
            out = values_[e.data];
            return true;
        }
    }
    return false;
}

}  // namespace Apk
