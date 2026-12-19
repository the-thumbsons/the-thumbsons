#include "zip.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <climits>
#include <cstring>

namespace Apk {

namespace {

uint16_t u16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t u32(const uint8_t* p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
uint64_t u64(const uint8_t* p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

}  // namespace

bool Bytes::mapFile(const std::string& path, Bytes& out, std::string& error) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd < 0) {
        error = "Can't open " + path + ": " + strerror(errno);
        return false;
    }
    struct stat st;
    if(fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        error = path + " is not a regular file";
        return false;
    }
    if(st.st_size == 0) {
        ::close(fd);
        error = path + " is empty";
        return false;
    }
    void* p = mmap(nullptr, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if(p == MAP_FAILED) {
        error = "Can't read " + path + ": " + strerror(errno);
        return false;
    }
    size_t size = (size_t)st.st_size;
    out.data = (const uint8_t*)p;
    out.size = size;
    out.owner = std::shared_ptr<const void>(p, [size](const void* q) { munmap(const_cast<void*>(q), size); });
    return true;
}

Bytes Bytes::own(std::string s) {
    auto keep = std::make_shared<const std::string>(std::move(s));
    Bytes b;
    b.data = (const uint8_t*)keep->data();
    b.size = keep->size();
    b.owner = keep;
    return b;
}

std::unique_ptr<Zip> Zip::openFile(const std::string& path, std::string& error) {
    Bytes b;
    if(!Bytes::mapFile(path, b, error))
        return nullptr;
    return open(std::move(b), error);
}

std::unique_ptr<Zip> Zip::open(Bytes bytes, std::string& error) {
    const uint8_t* d = bytes.data;
    const size_t n = bytes.size;
    // End of central directory: the last record signature within the final 64 KiB (+ its 22 bytes).
    if(n < 22) {
        error = "not a zip file (too short)";
        return nullptr;
    }
    size_t eocd = SIZE_MAX;
    for(size_t i = n - 22 + 1; i-- > (n > 65557 ? n - 65557 : 0);) {
        if(u32(d + i) == 0x06054b50) {
            eocd = i;
            break;
        }
    }
    if(eocd == SIZE_MAX) {
        error = "not a zip file (no end-of-directory record)";
        return nullptr;
    }
    uint64_t count = u16(d + eocd + 10);
    uint64_t cdSize = u32(d + eocd + 12);
    uint64_t cdOffset = u32(d + eocd + 16);
    if(count == 0xffff || cdSize == 0xffffffff || cdOffset == 0xffffffff) {
        // zip64: the locator sits just before the classic record and points at the zip64 record.
        if(eocd < 20 || u32(d + eocd - 20) != 0x07064b50) {
            error = "broken zip64 file (no locator)";
            return nullptr;
        }
        uint64_t rec = u64(d + eocd - 20 + 8);
        if(rec > n - 56 || u32(d + rec) != 0x06064b50) {
            error = "broken zip64 file (no zip64 record)";
            return nullptr;
        }
        count = u64(d + rec + 32);
        cdSize = u64(d + rec + 40);
        cdOffset = u64(d + rec + 48);
    }
    if(cdOffset > n || cdSize > n - cdOffset) {
        error = "broken zip file (directory outside the file; truncated?)";
        return nullptr;
    }
    auto z = std::unique_ptr<Zip>(new Zip());
    z->bytes_ = std::move(bytes);
    z->cdOffset_ = cdOffset;
    uint64_t p = cdOffset, end = cdOffset + cdSize;
    for(uint64_t k = 0; k < count; k++) {
        if(p + 46 > end || u32(d + p) != 0x02014b50) {
            error = "broken zip file (bad directory entry)";
            return nullptr;
        }
        ZipEntry e;
        e.flags = u16(d + p + 8);
        e.method = u16(d + p + 10);
        e.crc = u32(d + p + 16);
        e.compressedSize = u32(d + p + 20);
        e.size = u32(d + p + 24);
        uint16_t nameLen = u16(d + p + 28), extraLen = u16(d + p + 30), commentLen = u16(d + p + 32);
        e.localOffset = u32(d + p + 42);
        if(p + 46 + nameLen + extraLen + commentLen > end) {
            error = "broken zip file (directory entry runs past the directory)";
            return nullptr;
        }
        e.name.assign((const char*)d + p + 46, nameLen);
        // zip64 sizes and offset live in an extra field, in this order, for the fields set to all ones.
        for(uint64_t x = p + 46 + nameLen; x + 4 <= p + 46 + nameLen + extraLen;) {
            uint16_t id = u16(d + x), len = u16(d + x + 2);
            if(x + 4 + len > p + 46 + nameLen + extraLen)
                break;
            if(id == 0x0001) {
                uint64_t q = x + 4, qe = x + 4 + len;
                if(e.size == 0xffffffff && q + 8 <= qe) { e.size = u64(d + q); q += 8; }
                if(e.compressedSize == 0xffffffff && q + 8 <= qe) { e.compressedSize = u64(d + q); q += 8; }
                if(e.localOffset == 0xffffffff && q + 8 <= qe) { e.localOffset = u64(d + q); }
            }
            x += 4 + len;
        }
        z->entries_.push_back(std::move(e));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return z;
}

const ZipEntry* Zip::find(const std::string& name) const {
    for(const auto& e : entries_)
        if(e.name == name)
            return &e;
    return nullptr;
}

bool Zip::read(const std::string& name, std::string& out, std::string& error) const {
    const ZipEntry* e = find(name);
    if(!e) {
        error = "no " + name + " in the file";
        return false;
    }
    return read(*e, out, error);
}

bool Zip::read(const ZipEntry& e, std::string& out, std::string& error) const {
    const uint8_t* d = bytes_.data;
    const size_t n = bytes_.size;
    if(e.flags & 1) {
        error = e.name + " is encrypted";
        return false;
    }
    if(e.size > (uint64_t)INT_MAX) {
        error = e.name + " is too large";
        return false;
    }
    uint64_t p = e.localOffset;
    if(p > n || n - p < 30 || u32(d + p) != 0x04034b50) {
        error = "broken zip file (bad local header for " + e.name + ")";
        return false;
    }
    uint64_t start = p + 30 + u16(d + p + 26) + u16(d + p + 28);
    if(start > n || e.compressedSize > n - start) {
        error = e.name + " runs past the end of the file (truncated?)";
        return false;
    }
    const uint8_t* src = d + start;
    if(e.method == 0) {
        if(e.compressedSize != e.size) {
            error = "broken zip file (" + e.name + " has two sizes)";
            return false;
        }
        out.assign((const char*)src, (size_t)e.size);
    } else if(e.method == 8) {
        out.assign((size_t)e.size, '\0');
        z_stream zs{};
        if(inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            error = "zlib failed to start";
            return false;
        }
        int r = Z_OK;
        uint64_t inLeft = e.compressedSize;
        zs.next_out = (Bytef*)out.data();
        zs.avail_out = (uInt)out.size();
        zs.next_in = (Bytef*)src;
        while(r == Z_OK) {
            if(zs.avail_in == 0 && inLeft > 0) {
                uInt chunk = (uInt)std::min<uint64_t>(inLeft, 1u << 30);
                zs.avail_in = chunk;
                inLeft -= chunk;
            }
            r = inflate(&zs, Z_NO_FLUSH);
            if(r == Z_BUF_ERROR && zs.avail_in == 0 && inLeft == 0)
                break;
        }
        size_t got = out.size() - zs.avail_out;
        inflateEnd(&zs);
        if(r != Z_STREAM_END || got != e.size) {
            error = e.name + " is damaged (it doesn't unpack)";
            return false;
        }
    } else {
        error = e.name + " uses an unsupported compression method";
        return false;
    }
    uint32_t crc = (uint32_t)crc32(0L, Z_NULL, 0);
    for(size_t off = 0; off < out.size();) {
        uInt chunk = (uInt)std::min<size_t>(out.size() - off, 1u << 30);
        crc = (uint32_t)crc32(crc, (const Bytef*)out.data() + off, chunk);
        off += chunk;
    }
    if(crc != e.crc) {
        error = e.name + " is damaged (checksum mismatch)";
        return false;
    }
    return true;
}

}  // namespace Apk
