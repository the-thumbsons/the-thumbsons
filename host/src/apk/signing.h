#pragma once
// Who signed an APK: the first signer's certificate, from the APK Signature Scheme v3 or v2 block, or else from
// the older JAR signature (META-INF/*.RSA, .DSA or .EC). Only the certificate is read; that is enough to tell
// the publisher's copy from another build. (The engine library is checked separately, by its SHA-256.)
#include <cstddef>
#include <cstdint>
#include <string>

namespace Apk {

class Zip;

// The certificate as DER bytes, and which scheme it came from ("v3", "v2" or "v1").
bool signerCertificate(const Zip& apk, std::string& der, std::string& scheme, std::string& error);

// SHA-256 as hex: lower case, or upper case with colons ("5B:FF:...") like keytool and apksigner print.
std::string sha256Hex(const std::string& bytes);
std::string sha256Hex(const uint8_t* data, size_t size);
std::string sha256Fingerprint(const std::string& bytes);

}  // namespace Apk
