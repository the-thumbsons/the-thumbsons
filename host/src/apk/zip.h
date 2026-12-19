#pragma once
// A small zip reader for APKs and app bundles: the central directory (zip64 included), stored and deflated
// entries, CRC-checked reads. Works on a mapped file or on bytes in memory (an APK inside a bundle).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Apk {

// Read-only bytes plus whatever keeps them alive (a file mapping or a string).
struct Bytes {
    const uint8_t* data = nullptr;
    size_t size = 0;
    std::shared_ptr<const void> owner;

    static bool mapFile(const std::string& path, Bytes& out, std::string& error);
    static Bytes own(std::string s);
};

struct ZipEntry {
    std::string name;
    uint16_t flags = 0;
    uint16_t method = 0;  // 0 stored, 8 deflated
    uint32_t crc = 0;
    uint64_t compressedSize = 0;
    uint64_t size = 0;
    uint64_t localOffset = 0;
};

class Zip {
public:
    static std::unique_ptr<Zip> open(Bytes bytes, std::string& error);
    static std::unique_ptr<Zip> openFile(const std::string& path, std::string& error);

    const std::vector<ZipEntry>& entries() const { return entries_; }
    const ZipEntry* find(const std::string& name) const;
    bool has(const std::string& name) const { return find(name) != nullptr; }
    // The entry's contents, checked against its CRC.
    bool read(const ZipEntry& e, std::string& out, std::string& error) const;
    bool read(const std::string& name, std::string& out, std::string& error) const;

    const Bytes& bytes() const { return bytes_; }
    uint64_t centralDirectoryOffset() const { return cdOffset_; }

private:
    Bytes bytes_;
    std::vector<ZipEntry> entries_;
    uint64_t cdOffset_ = 0;
};

}  // namespace Apk
