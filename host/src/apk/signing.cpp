#include "signing.h"
#include "zip.h"

#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <cstring>

namespace Apk {

namespace {

uint32_t u32(const uint8_t* p) { return (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }
uint64_t u64(const uint8_t* p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

// A u32-length-prefixed slice inside [p, end): moves p past it.
bool lengthPrefixed(const uint8_t*& p, const uint8_t* end, const uint8_t*& start, const uint8_t*& stop) {
    if(end - p < 4)
        return false;
    uint32_t n = u32(p);
    if((uint64_t)(end - p - 4) < n)
        return false;
    start = p + 4;
    stop = start + n;
    p = stop;
    return true;
}

// APK Signing Block: just before the central directory, framed by its size and the magic "APK Sig Block 42".
bool fromSigningBlock(const Zip& apk, uint32_t wanted, std::string& der) {
    const uint8_t* d = apk.bytes().data;
    uint64_t cd = apk.centralDirectoryOffset();
    if(cd < 32 || memcmp(d + cd - 16, "APK Sig Block 42", 16) != 0)
        return false;
    uint64_t size = u64(d + cd - 24);
    if(size < 24 || size > cd - 8)
        return false;
    uint64_t start = cd - size - 8;
    if(u64(d + start) != size)
        return false;
    for(uint64_t p = start + 8; p + 12 <= cd - 24;) {
        uint64_t len = u64(d + p);
        if(len < 4 || len > cd - 24 - p - 8)
            return false;
        uint32_t id = u32(d + p + 8);
        if(id == wanted) {
            // signers -> first signer -> signed data -> (digests, certificates) -> first certificate
            const uint8_t* q = d + p + 12;
            const uint8_t* end = d + p + 8 + len;
            const uint8_t *signersStart, *signersEnd, *signerStart, *signerEnd, *sdStart, *sdEnd;
            const uint8_t *digStart, *digEnd, *certsStart, *certsEnd, *certStart, *certEnd;
            if(!lengthPrefixed(q, end, signersStart, signersEnd))
                return false;
            const uint8_t* s = signersStart;
            if(!lengthPrefixed(s, signersEnd, signerStart, signerEnd))
                return false;
            const uint8_t* g = signerStart;
            if(!lengthPrefixed(g, signerEnd, sdStart, sdEnd))
                return false;
            const uint8_t* h = sdStart;
            if(!lengthPrefixed(h, sdEnd, digStart, digEnd) || !lengthPrefixed(h, sdEnd, certsStart, certsEnd))
                return false;
            const uint8_t* c = certsStart;
            if(!lengthPrefixed(c, certsEnd, certStart, certEnd) || certEnd == certStart)
                return false;
            der.assign((const char*)certStart, (size_t)(certEnd - certStart));
            return true;
        }
        p += 8 + len;
    }
    return false;
}

// Minimal DER walking for PKCS#7 SignedData: ContentInfo { oid, [0] { SignedData { version, digestAlgorithms,
// contentInfo, [0] IMPLICIT certificates, ... } } }.
struct Tlv {
    uint8_t tag = 0;
    const uint8_t* start = nullptr;  // the whole element, header included
    const uint8_t* body = nullptr;
    const uint8_t* end = nullptr;
};

bool readTlv(const uint8_t*& p, const uint8_t* end, Tlv& t) {
    if(end - p < 2)
        return false;
    t.start = p;
    t.tag = p[0];
    size_t n = p[1];
    const uint8_t* q = p + 2;
    if(n & 0x80) {
        int bytes = n & 0x7f;
        if(bytes == 0 || bytes > 4 || end - q < bytes)
            return false;
        n = 0;
        for(int i = 0; i < bytes; i++)
            n = n << 8 | *q++;
    }
    if((size_t)(end - q) < n)
        return false;
    t.body = q;
    t.end = q + n;
    p = t.end;
    return true;
}

bool fromPkcs7(const std::string& pkcs7, std::string& der) {
    const uint8_t* p = (const uint8_t*)pkcs7.data();
    const uint8_t* end = p + pkcs7.size();
    Tlv ci, oid, explicit0, sd, version, algs, content, certs, cert;
    if(!readTlv(p, end, ci) || ci.tag != 0x30)
        return false;
    const uint8_t* q = ci.body;
    if(!readTlv(q, ci.end, oid) || oid.tag != 0x06 || !readTlv(q, ci.end, explicit0) || explicit0.tag != 0xa0)
        return false;
    q = explicit0.body;
    if(!readTlv(q, explicit0.end, sd) || sd.tag != 0x30)
        return false;
    q = sd.body;
    if(!readTlv(q, sd.end, version) || !readTlv(q, sd.end, algs) || !readTlv(q, sd.end, content))
        return false;
    if(!readTlv(q, sd.end, certs) || certs.tag != 0xa0)
        return false;
    q = certs.body;
    if(!readTlv(q, certs.end, cert) || cert.tag != 0x30)
        return false;
    der.assign((const char*)cert.start, (size_t)(cert.end - cert.start));
    return true;
}

std::string hex(const unsigned char* md, size_t n, bool upperColons) {
    static const char* lower = "0123456789abcdef";
    static const char* upper = "0123456789ABCDEF";
    const char* digits = upperColons ? upper : lower;
    std::string s;
    for(size_t i = 0; i < n; i++) {
        if(upperColons && i)
            s += ':';
        s += digits[md[i] >> 4];
        s += digits[md[i] & 15];
    }
    return s;
}

void sha256(const uint8_t* data, size_t size, unsigned char md[CC_SHA256_DIGEST_LENGTH]) {
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    for(size_t off = 0; off < size;) {
        CC_LONG chunk = (CC_LONG)std::min<size_t>(size - off, 1u << 30);
        CC_SHA256_Update(&ctx, data + off, chunk);
        off += chunk;
    }
    CC_SHA256_Final(md, &ctx);
}

}  // namespace

bool signerCertificate(const Zip& apk, std::string& der, std::string& scheme, std::string& error) {
    if(fromSigningBlock(apk, 0xf05368c0, der)) {
        scheme = "v3";
        return true;
    }
    if(fromSigningBlock(apk, 0x7109871a, der)) {
        scheme = "v2";
        return true;
    }
    for(const auto& e : apk.entries()) {
        const std::string& n = e.name;
        if(n.rfind("META-INF/", 0) != 0 || n.find('/', 9) != std::string::npos)
            continue;
        size_t dot = n.rfind('.');
        std::string ext = dot == std::string::npos ? "" : n.substr(dot + 1);
        if(ext != "RSA" && ext != "DSA" && ext != "EC")
            continue;
        std::string pkcs7;
        if(apk.read(e, pkcs7, error) && fromPkcs7(pkcs7, der)) {
            scheme = "v1";
            return true;
        }
    }
    error = "no v1, v2 or v3 signature found";
    return false;
}

std::string sha256Hex(const std::string& bytes) {
    return sha256Hex((const uint8_t*)bytes.data(), bytes.size());
}

std::string sha256Hex(const uint8_t* data, size_t size) {
    unsigned char md[CC_SHA256_DIGEST_LENGTH];
    sha256(data, size, md);
    return hex(md, sizeof(md), false);
}

std::string sha256Fingerprint(const std::string& bytes) {
    unsigned char md[CC_SHA256_DIGEST_LENGTH];
    sha256((const uint8_t*)bytes.data(), bytes.size(), md);
    return hex(md, sizeof(md), true);
}

}  // namespace Apk
