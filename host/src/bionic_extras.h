#pragma once
#include <string>
#include <unordered_map>

// Android C library functions the game imports that libc-shim doesn't provide (regex, extra zlib entry
// points, fts directory walking, memrchr, getentropy, thread_local destructors, siglongjmp, ...).
// They are added to the symbol table of the Android libc.so the engine links against.
namespace BionicExtras {
void addTo(std::unordered_map<std::string, void*>& libc);
// Map an Android path (/data/data/<pkg>/..., /sdcard/...) to the host folder, like libc-shim does.
std::string rewritePath(const char* path);
}
