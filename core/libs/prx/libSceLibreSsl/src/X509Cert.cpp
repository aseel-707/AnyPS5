#include "prx/libSceLibreSsl/include/Api.hpp"
#include "prx/libSceLibreSsl/include/Bio.hpp"
#include "prx/libSceLibreSsl/include/Ec.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libSceLibreSsl/include/ObjectTable.hpp"
#include "prx/libSceLibreSsl/include/X509Internal.hpp"
#include "prx/libSceLibreSsl/src/PemReadBio.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha1.h"
#include "mbedtls/x509_crl.h"
#include "mbedtls/x509_crt.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

constexpr int Asn1Library = 13;
constexpr int PemLibrary = 9;
constexpr int X509Library = 11;
constexpr int AnyFunction = 0xfff;
constexpr int ReasonMallocFailure = 65;
constexpr int ReasonBadArgument = 100;
constexpr int Asn1BadObjectHeader = 102;
constexpr int Asn1HeaderTooLong = 123;
constexpr int Asn1NestedError = 58;
constexpr int PemBadEndLine = 102;
constexpr int PemNoStartLine = 108;
constexpr int X509BadFiletype = 100;
constexpr int X509NoCertSet = 105;
constexpr int DynamicObjectFlag = 0x01;
constexpr int DynamicDataFlag = 0x08;
constexpr int NidRsaEncryption = 6;
constexpr int NidCommonName = 13;
constexpr int NidEcPublicKey = 408;
constexpr int NidSubjectKeyIdentifier = 82;
constexpr int NidKeyUsage = 83;
constexpr int NidSubjectAltName = 85;
constexpr int NidIssuerAltName = 86;
constexpr int NidBasicConstraints = 87;
constexpr int NidAuthorityKeyIdentifier = 90;
constexpr int NidExtKeyUsage = 126;
constexpr int X509VOk = 0;
constexpr int X509VErrUnableToGetCrl = 3;
constexpr int X509VErrCertSignatureFailure = 7;
constexpr int X509VErrCrlSignatureFailure = 8;
constexpr int X509VErrCertNotYetValid = 9;
constexpr int X509VErrCertHasExpired = 10;
constexpr int X509VErrCrlNotYetValid = 11;
constexpr int X509VErrCrlHasExpired = 12;
constexpr int X509VErrDepthZeroSelfSigned = 18;
constexpr int X509VErrSelfSignedInChain = 19;
constexpr int X509VErrUnableToGetIssuerCertLocally = 20;
constexpr int X509VErrCertRevoked = 23;
constexpr int X509VErrInvalidCa = 24;
constexpr int X509VErrSubjectIssuerMismatch = 29;
constexpr int X509VErrAkidSkidMismatch = 30;
constexpr int X509VErrAkidIssuerSerialMismatch = 31;
constexpr int X509VErrKeyusageNoCertsign = 32;
constexpr int X509VErrHostnameMismatch = 62;
constexpr int X509VErrIpAddressMismatch = 64;
constexpr std::uint64_t X509VFlagCrlCheck = 0x4;
constexpr std::uint64_t X509VFlagCrlCheckAll = 0x8;
constexpr std::uint32_t X509CheckFlagAlwaysCheckSubject = 0x1;
constexpr std::uint32_t X509CheckFlagNoWildcards = 0x2;
constexpr std::uint32_t X509CheckFlagNoPartialWildcards = 0x4;
constexpr std::uint32_t X509CheckFlagNeverCheckSubject = 0x20;
constexpr int X509FiletypePem = 1;
constexpr int X509FiletypeAsn1 = 2;
constexpr int BioControlSetFilename = 108;
constexpr int BioClose = 0x01;
constexpr int BioFileRead = 0x02;

struct Asn1Type {
    std::int32_t type;
    std::int32_t padding;
    void* value;
};

struct X509Algor {
    LibreSslAsn1Object* algorithm;
    Asn1Type* parameter;
};

struct X509Validity {
    Asn1String* notBefore;
    Asn1String* notAfter;
};

struct X509Pubkey {
    X509Algor* algor;
    Asn1String* publicKey;
    void* pkey;
};

struct X509Extension {
    LibreSslAsn1Object* object;
    std::int32_t critical;
    std::int32_t padding;
    Asn1String* value;
};

struct BasicConstraints {
    int ca;
    Asn1String* pathlen;
};

struct AuthorityKeyId {
    Asn1String* keyid;
    LibreSslStack* issuer;
    Asn1String* serial;
};

struct OtherName {
    LibreSslAsn1Object* typeId;
    Asn1Type* value;
};

struct EdiPartyName {
    Asn1String* nameAssigner;
    Asn1String* partyName;
};

struct CertMetadata {
    std::vector<unsigned char> fullDer;
    std::vector<unsigned char> spkiDer;
};

struct CrlMetadata {
    std::vector<unsigned char> fullDer;
    std::vector<unsigned char> issuerCanonical;
};

std::mutex x509RegistryMutex;
std::unordered_map<const LibreSslX509*, CertMetadata> certRegistry;
std::unordered_map<const void*, std::vector<unsigned char>> pubkeyDerRegistry;
std::unordered_map<const LibreSslX509Crl*, CrlMetadata> crlRegistry;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

void CopyIn(void* dst, const void* src, std::size_t size, const char* function) {
    if (size == 0) return;
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(dst, src, size))
        throw std::invalid_argument(std::string(function) + ": unreadable guest memory");
}

void CopyOut(void* dst, const void* src, std::size_t size, const char* function) {
    if (size == 0) return;
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(dst, src, size))
        throw std::invalid_argument(std::string(function) + ": unwritable guest memory");
}

template <typename T>
T LoadGuest(const T* src, const char* function) {
    T value{};
    CopyIn(&value, src, sizeof(T), function);
    return value;
}

template <typename T>
void StoreGuest(T* dst, const T& value, const char* function) {
    CopyOut(dst, &value, sizeof(T), function);
}

std::int32_t AdjustRef(std::int32_t* refPtr, std::int32_t delta, const char* function) {
    const ErrnoGuard guard;
    const GuestArena::HostWrite write(refPtr, sizeof(*refPtr));
    if (!write.Open() || !GuestWritable_nid_no_patch(refPtr, sizeof(*refPtr)))
        throw std::invalid_argument(std::string(function) + ": unwritable reference count");
    return std::atomic_ref<std::int32_t>(*refPtr).fetch_add(delta, std::memory_order_acq_rel);
}

struct DerElement {
    unsigned char tag = 0;
    const unsigned char* raw = nullptr;
    std::size_t rawLen = 0;
    const unsigned char* content = nullptr;
    std::size_t contentLen = 0;
};

bool ReadDer(const unsigned char*& cursor, const unsigned char* end, DerElement& out) {
    if (!cursor || cursor >= end) return false;
    const unsigned char* const start = cursor;
    const unsigned char first = *cursor++;
    if ((first & 0x1f) == 0x1f) {
        while (cursor < end && (*cursor & 0x80) != 0) ++cursor;
        if (cursor >= end) return false;
        ++cursor;
    }
    if (cursor >= end) return false;
    const unsigned char lenByte = *cursor++;
    std::size_t contentLen = 0;
    if (lenByte == 0x80) return false;
    if ((lenByte & 0x80) == 0) {
        contentLen = lenByte;
    } else {
        const std::size_t numBytes = lenByte & 0x7f;
        if (numBytes == 0 || numBytes > sizeof(std::size_t) || static_cast<std::size_t>(end - cursor) < numBytes)
            return false;
        for (std::size_t i = 0; i < numBytes; ++i)
            contentLen = (contentLen << 8) | *cursor++;
    }
    if (static_cast<std::size_t>(end - cursor) < contentLen) return false;
    out.tag = first;
    out.raw = start;
    out.content = cursor;
    out.contentLen = contentLen;
    cursor += contentLen;
    out.rawLen = static_cast<std::size_t>(cursor - start);
    return true;
}

void AppendDerLength(std::vector<unsigned char>& out, std::size_t length) {
    if (length < 0x80) {
        out.push_back(static_cast<unsigned char>(length));
        return;
    }
    unsigned char buf[sizeof(std::size_t)];
    std::size_t count = 0;
    std::size_t v = length;
    while (v > 0) {
        buf[count++] = static_cast<unsigned char>(v & 0xff);
        v >>= 8;
    }
    out.push_back(static_cast<unsigned char>(0x80 | count));
    for (std::size_t i = count; i > 0; --i) out.push_back(buf[i - 1]);
}

void AppendDerTlv(std::vector<unsigned char>& out, unsigned char tag, const unsigned char* data, std::size_t len) {
    out.push_back(tag);
    AppendDerLength(out, len);
    if (len > 0 && data) out.insert(out.end(), data, data + len);
}

LibreSslStack* AllocStack(int initialCap = 4) {
    auto* stack = static_cast<LibreSslStack*>(calloc_nid_postfix(1, sizeof(LibreSslStack)));
    if (!stack) return nullptr;
    stack->data = static_cast<char**>(calloc_nid_postfix(static_cast<std::size_t>(initialCap), sizeof(char*)));
    if (!stack->data) {
        free_nid_postfix(stack);
        return nullptr;
    }
    stack->numAlloc = initialCap;
    return stack;
}

bool PushStack(LibreSslStack* stack, void* item) {
    if (!stack) return false;
    if (stack->numAlloc <= stack->num + 1) {
        const int nextCap = stack->numAlloc > 0 ? stack->numAlloc * 2 : 4;
        auto** grown = static_cast<char**>(realloc_nid_postfix(stack->data, static_cast<std::size_t>(nextCap) * sizeof(char*)));
        if (!grown) return false;
        stack->data = grown;
        stack->numAlloc = nextCap;
    }
    stack->data[stack->num++] = static_cast<char*>(item);
    stack->sorted = 0;
    return true;
}

void FreeStackShell(LibreSslStack* stack) {
    if (!stack) return;
    free_nid_postfix(stack->data);
    free_nid_postfix(stack);
}

Asn1String* AllocAsn1String(std::int32_t type, const unsigned char* data, std::size_t len) {
    auto* str = static_cast<Asn1String*>(calloc_nid_postfix(1, sizeof(Asn1String)));
    if (!str) return nullptr;
    str->type = type;
    str->length = static_cast<std::int32_t>(len);
    str->data = static_cast<unsigned char*>(malloc_nid_postfix(len + 1));
    if (!str->data) {
        free_nid_postfix(str);
        return nullptr;
    }
    if (len > 0 && data) std::memcpy(str->data, data, len);
    str->data[len] = 0;
    return str;
}

void FreeAsn1String(Asn1String* str) {
    if (!str) return;
    free_nid_postfix(str->data);
    free_nid_postfix(str);
}

LibreSslAsn1Object* AllocAsn1ObjectFromOid(const unsigned char* oid, std::size_t oidLen) {
    auto* obj = static_cast<LibreSslAsn1Object*>(calloc_nid_postfix(1, sizeof(LibreSslAsn1Object)));
    if (!obj) return nullptr;
    auto* copy = static_cast<unsigned char*>(malloc_nid_postfix(oidLen == 0 ? 1 : oidLen));
    if (!copy) {
        free_nid_postfix(obj);
        return nullptr;
    }
    if (oidLen > 0 && oid) std::memcpy(copy, oid, oidLen);
    obj->data = copy;
    obj->length = static_cast<std::int32_t>(oidLen);
    obj->flags = DynamicObjectFlag | DynamicDataFlag;
    for (int nid = 1; nid < LibreSslObjectCount; ++nid) {
        const LibreSslAsn1Object& candidate = LibreSslObjects_nid_no_patch[nid];
        if (candidate.nid != 0 && candidate.length == static_cast<std::int32_t>(oidLen) &&
            candidate.data && std::memcmp(candidate.data, oid, oidLen) == 0) {
            obj->nid = candidate.nid;
            obj->shortName = candidate.shortName;
            obj->longName = candidate.longName;
            break;
        }
    }
    return obj;
}

LibreSslAsn1Object* DupAsn1Object(const LibreSslAsn1Object* src) {
    if (!src) return nullptr;
    return AllocAsn1ObjectFromOid(src->data, static_cast<std::size_t>(std::max(0, src->length)));
}

void FreeAsn1Type(Asn1Type* type) {
    if (!type) return;
    if (type->type == 6) {
        LibreSslAsn1ObjectFree_nid_no_patch(static_cast<LibreSslAsn1Object*>(type->value));
    } else if (type->type != 5 && type->type != 1) {
        FreeAsn1String(static_cast<Asn1String*>(type->value));
    }
    free_nid_postfix(type);
}

Asn1Type* ParseAsn1Type(const DerElement& elem) {
    auto* type = static_cast<Asn1Type*>(calloc_nid_postfix(1, sizeof(Asn1Type)));
    if (!type) return nullptr;
    const unsigned char tag = elem.tag;
    if (tag == 0x05) {
        type->type = 5;
        type->value = nullptr;
    } else if (tag == 0x06) {
        type->type = 6;
        type->value = AllocAsn1ObjectFromOid(elem.content, elem.contentLen);
        if (!type->value) {
            free_nid_postfix(type);
            return nullptr;
        }
    } else if (tag == 0x01) {
        type->type = 1;
        type->value = (elem.contentLen > 0 && elem.content[0] != 0) ? reinterpret_cast<void*>(static_cast<std::uintptr_t>(0xff)) : nullptr;
    } else {
        type->type = tag & 0x1f;
        const unsigned char* src = (tag & 0x20) ? elem.raw : elem.content;
        const std::size_t len = (tag & 0x20) ? elem.rawLen : elem.contentLen;
        type->value = AllocAsn1String(type->type, src, len);
        if (!type->value) {
            free_nid_postfix(type);
            return nullptr;
        }
    }
    return type;
}

void FreeAlgor(X509Algor* algor) {
    if (!algor) return;
    LibreSslAsn1ObjectFree_nid_no_patch(algor->algorithm);
    FreeAsn1Type(algor->parameter);
    free_nid_postfix(algor);
}

X509Algor* ParseAlgor(const unsigned char* data, std::size_t len) {
    const unsigned char* cursor = data;
    const unsigned char* const end = data + len;
    DerElement oidElem;
    if (!ReadDer(cursor, end, oidElem) || oidElem.tag != 0x06) return nullptr;
    auto* algor = static_cast<X509Algor*>(calloc_nid_postfix(1, sizeof(X509Algor)));
    if (!algor) return nullptr;
    algor->algorithm = AllocAsn1ObjectFromOid(oidElem.content, oidElem.contentLen);
    if (!algor->algorithm) {
        free_nid_postfix(algor);
        return nullptr;
    }
    if (cursor < end) {
        DerElement paramElem;
        if (!ReadDer(cursor, end, paramElem)) {
            FreeAlgor(algor);
            return nullptr;
        }
        algor->parameter = ParseAsn1Type(paramElem);
        if (!algor->parameter) {
            FreeAlgor(algor);
            return nullptr;
        }
    }
    return algor;
}

void AppendUtf8CodePoint(std::vector<unsigned char>& out, std::uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<unsigned char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<unsigned char>(0xc0u | (cp >> 6)));
        out.push_back(static_cast<unsigned char>(0x80u | (cp & 0x3fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<unsigned char>(0xe0u | (cp >> 12)));
        out.push_back(static_cast<unsigned char>(0x80u | ((cp >> 6) & 0x3fu)));
        out.push_back(static_cast<unsigned char>(0x80u | (cp & 0x3fu)));
    } else if (cp <= 0x10ffffu) {
        out.push_back(static_cast<unsigned char>(0xf0u | (cp >> 18)));
        out.push_back(static_cast<unsigned char>(0x80u | ((cp >> 12) & 0x3fu)));
        out.push_back(static_cast<unsigned char>(0x80u | ((cp >> 6) & 0x3fu)));
        out.push_back(static_cast<unsigned char>(0x80u | (cp & 0x3fu)));
    }
}

bool IsCanonicalizableStringType(int asn1Type) {
    return asn1Type == 12 || asn1Type == 19 || asn1Type == 20 || asn1Type == 22 || asn1Type == 28 || asn1Type == 30;
}

std::vector<unsigned char> ConvertAsn1StringToUtf8(int asn1Type, const unsigned char* data, std::size_t len) {
    std::vector<unsigned char> utf8;
    if (!data || len == 0) return utf8;
    if (asn1Type == 30) {
        utf8.reserve(len);
        for (std::size_t i = 0; i + 1 < len; i += 2) {
            const std::uint32_t cp = (static_cast<std::uint32_t>(data[i]) << 8) | data[i + 1];
            AppendUtf8CodePoint(utf8, cp);
        }
        return utf8;
    }
    if (asn1Type == 28) {
        utf8.reserve(len);
        for (std::size_t i = 0; i + 3 < len; i += 4) {
            const std::uint32_t cp = (static_cast<std::uint32_t>(data[i]) << 24) |
                                     (static_cast<std::uint32_t>(data[i + 1]) << 16) |
                                     (static_cast<std::uint32_t>(data[i + 2]) << 8) |
                                     static_cast<std::uint32_t>(data[i + 3]);
            AppendUtf8CodePoint(utf8, cp);
        }
        return utf8;
    }
    if (asn1Type == 20 || asn1Type == 22) {
        utf8.reserve(len);
        for (std::size_t i = 0; i < len; ++i) AppendUtf8CodePoint(utf8, data[i]);
        return utf8;
    }
    utf8.assign(data, data + len);
    return utf8;
}

bool DecodeCnStringToUtf8(int asn1Type, const unsigned char* data, std::size_t len, std::string& out) {
    out.clear();
    if (!data || len == 0) return false;
    std::vector<unsigned char> utf8;
    if (asn1Type == 30) {
        if ((len % 2) != 0) return false;
        utf8.reserve(len);
        for (std::size_t i = 0; i < len; i += 2) {
            const std::uint32_t cp = (static_cast<std::uint32_t>(data[i]) << 8) | data[i + 1];
            if (cp >= 0xd800u && cp <= 0xdfffu) return false;
            AppendUtf8CodePoint(utf8, cp);
        }
    } else if (asn1Type == 28) {
        if ((len % 4) != 0) return false;
        utf8.reserve(len);
        for (std::size_t i = 0; i < len; i += 4) {
            const std::uint32_t cp = (static_cast<std::uint32_t>(data[i]) << 24) |
                                     (static_cast<std::uint32_t>(data[i + 1]) << 16) |
                                     (static_cast<std::uint32_t>(data[i + 2]) << 8) |
                                     static_cast<std::uint32_t>(data[i + 3]);
            if (cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) return false;
            AppendUtf8CodePoint(utf8, cp);
        }
    } else if (asn1Type == 20 || asn1Type == 22) {
        utf8.reserve(len);
        for (std::size_t i = 0; i < len; ++i) AppendUtf8CodePoint(utf8, data[i]);
    } else {
        out.assign(reinterpret_cast<const char*>(data), len);
        return true;
    }
    out.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    return !out.empty();
}

bool IsAsciiSpace(unsigned char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
}

std::vector<unsigned char> NormalizeNameString(int asn1Type, const unsigned char* data, std::size_t len) {
    std::vector<unsigned char> utf8 = ConvertAsn1StringToUtf8(asn1Type, data, len);
    std::vector<unsigned char> normalized;
    if (utf8.empty()) return normalized;
    std::size_t start = 0;
    while (start < utf8.size() && IsAsciiSpace(utf8[start])) ++start;
    std::size_t finish = utf8.size();
    while (finish > start && IsAsciiSpace(utf8[finish - 1])) --finish;
    bool inSpace = false;
    for (std::size_t k = start; k < finish; ++k) {
        const unsigned char ch = utf8[k];
        if (IsAsciiSpace(ch)) {
            if (!inSpace) {
                normalized.push_back(' ');
                inSpace = true;
            }
        } else {
            normalized.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<unsigned char>(ch - 'A' + 'a') : ch);
            inSpace = false;
        }
    }
    return normalized;
}

std::vector<unsigned char> EncodeCanonicalAtv(const unsigned char* oidData, std::size_t oidLen, int asn1Type,
                                              const unsigned char* valData, std::size_t valLen) {
    std::vector<unsigned char> atvBody;
    AppendDerTlv(atvBody, 0x06, oidData, oidLen);
    if (IsCanonicalizableStringType(asn1Type)) {
        const std::vector<unsigned char> normalized = NormalizeNameString(asn1Type, valData, valLen);
        AppendDerTlv(atvBody, 0x0c, normalized.data(), normalized.size());
    } else {
        AppendDerTlv(atvBody, static_cast<unsigned char>(asn1Type & 0x1f), valData, valLen);
    }
    std::vector<unsigned char> atv;
    AppendDerTlv(atv, 0x30, atvBody.data(), atvBody.size());
    return atv;
}

void FlushCanonicalRdn(std::vector<unsigned char>& out, std::vector<std::vector<unsigned char>>& rdnEntries) {
    if (rdnEntries.empty()) return;
    std::sort(rdnEntries.begin(), rdnEntries.end(),
              [](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
                  const std::size_t n = std::min(a.size(), b.size());
                  if (n > 0) {
                      const int cmp = std::memcmp(a.data(), b.data(), n);
                      if (cmp != 0) return cmp < 0;
                  }
                  return a.size() < b.size();
              });
    std::vector<unsigned char> rdnBuf;
    for (const auto& entry : rdnEntries) rdnBuf.insert(rdnBuf.end(), entry.begin(), entry.end());
    AppendDerTlv(out, 0x31, rdnBuf.data(), rdnBuf.size());
    rdnEntries.clear();
}

std::vector<unsigned char> CanonicalizeName(const LibreSslX509Name* name) {
    std::vector<unsigned char> out;
    if (!name || !name->entries) return out;
    int currentSet = -1;
    std::vector<std::vector<unsigned char>> rdnEntries;
    for (int i = 0; i < name->entries->num; ++i) {
        const auto* entry = reinterpret_cast<const LibreSslX509NameEntry*>(name->entries->data[i]);
        if (!entry || !entry->object || !entry->value) continue;
        if (entry->set != currentSet) {
            FlushCanonicalRdn(out, rdnEntries);
            currentSet = entry->set;
        }
        const auto* obj = static_cast<const LibreSslAsn1Object*>(entry->object);
        const auto* val = static_cast<const Asn1String*>(entry->value);
        rdnEntries.push_back(EncodeCanonicalAtv(
            obj->data, static_cast<std::size_t>(std::max(0, obj->length)), val->type,
            val->data, val->length > 0 ? static_cast<std::size_t>(val->length) : 0));
    }
    FlushCanonicalRdn(out, rdnEntries);
    return out;
}

std::vector<unsigned char> CanonicalizeNameDer(const unsigned char* rawDer, std::size_t rawLen) {
    std::vector<unsigned char> out;
    if (!rawDer || rawLen == 0) return out;
    const unsigned char* cursor = rawDer;
    const unsigned char* const end = rawDer + rawLen;
    DerElement seqElem;
    if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return out;
    const unsigned char* rdnSeqCursor = seqElem.content;
    const unsigned char* const rdnSeqEnd = seqElem.content + seqElem.contentLen;
    while (rdnSeqCursor < rdnSeqEnd) {
        DerElement rdn;
        if (!ReadDer(rdnSeqCursor, rdnSeqEnd, rdn) || rdn.tag != 0x31) {
            out.clear();
            return out;
        }
        std::vector<std::vector<unsigned char>> rdnEntries;
        const unsigned char* rdnCursor = rdn.content;
        const unsigned char* const rdnEnd = rdn.content + rdn.contentLen;
        while (rdnCursor < rdnEnd) {
            DerElement atv;
            if (!ReadDer(rdnCursor, rdnEnd, atv) || atv.tag != 0x30) {
                out.clear();
                return out;
            }
            const unsigned char* atvCursor = atv.content;
            const unsigned char* const atvEnd = atv.content + atv.contentLen;
            DerElement oidElem;
            DerElement valElem;
            if (!ReadDer(atvCursor, atvEnd, oidElem) || oidElem.tag != 0x06 || !ReadDer(atvCursor, atvEnd, valElem)) {
                out.clear();
                return out;
            }
            rdnEntries.push_back(EncodeCanonicalAtv(
                oidElem.content, oidElem.contentLen, valElem.tag & 0x1f, valElem.content, valElem.contentLen));
        }
        FlushCanonicalRdn(out, rdnEntries);
    }
    return out;
}

LibreSslX509Name* ParseX509Name(const unsigned char* content, std::size_t contentLen) {
    auto* name = static_cast<LibreSslX509Name*>(calloc_nid_postfix(1, sizeof(LibreSslX509Name)));
    if (!name) return nullptr;
    name->entries = AllocStack();
    if (!name->entries) {
        free_nid_postfix(name);
        return nullptr;
    }
    const unsigned char* cursor = content;
    const unsigned char* const end = content + contentLen;
    int setIndex = 0;
    while (cursor < end) {
        DerElement rdn;
        if (!ReadDer(cursor, end, rdn) || rdn.tag != 0x31) {
            LibreSslX509NameFree_nid_no_patch(name);
            return nullptr;
        }
        const unsigned char* rdnCursor = rdn.content;
        const unsigned char* const rdnEnd = rdn.content + rdn.contentLen;
        while (rdnCursor < rdnEnd) {
            DerElement atv;
            if (!ReadDer(rdnCursor, rdnEnd, atv) || atv.tag != 0x30) {
                LibreSslX509NameFree_nid_no_patch(name);
                return nullptr;
            }
            const unsigned char* atvCursor = atv.content;
            const unsigned char* const atvEnd = atv.content + atv.contentLen;
            DerElement oidElem;
            DerElement valElem;
            if (!ReadDer(atvCursor, atvEnd, oidElem) || oidElem.tag != 0x06 || !ReadDer(atvCursor, atvEnd, valElem)) {
                LibreSslX509NameFree_nid_no_patch(name);
                return nullptr;
            }
            auto* entry = static_cast<LibreSslX509NameEntry*>(calloc_nid_postfix(1, sizeof(LibreSslX509NameEntry)));
            if (!entry) {
                LibreSslX509NameFree_nid_no_patch(name);
                return nullptr;
            }
            entry->object = AllocAsn1ObjectFromOid(oidElem.content, oidElem.contentLen);
            entry->value = AllocAsn1String(valElem.tag & 0x1f, valElem.content, valElem.contentLen);
            entry->set = setIndex;
            entry->size = -1;
            if (!entry->object || !entry->value || !PushStack(name->entries, entry)) {
                LibreSslAsn1ObjectFree_nid_no_patch(static_cast<LibreSslAsn1Object*>(entry->object));
                FreeAsn1String(static_cast<Asn1String*>(entry->value));
                free_nid_postfix(entry);
                LibreSslX509NameFree_nid_no_patch(name);
                return nullptr;
            }
        }
        ++setIndex;
    }
    const std::vector<unsigned char> canon = CanonicalizeName(name);
    if (!canon.empty()) {
        name->canonEnc = static_cast<unsigned char*>(malloc_nid_postfix(canon.size()));
        if (!name->canonEnc) {
            LibreSslX509NameFree_nid_no_patch(name);
            return nullptr;
        }
        std::memcpy(name->canonEnc, canon.data(), canon.size());
        name->canonEnclen = static_cast<int>(canon.size());
    }
    return name;
}

void FreeValidity(X509Validity* validity) {
    if (!validity) return;
    FreeAsn1String(validity->notBefore);
    FreeAsn1String(validity->notAfter);
    free_nid_postfix(validity);
}

X509Validity* ParseValidity(const unsigned char* content, std::size_t contentLen) {
    const unsigned char* cursor = content;
    const unsigned char* const end = content + contentLen;
    DerElement before;
    DerElement after;
    if (!ReadDer(cursor, end, before) || !ReadDer(cursor, end, after)) return nullptr;
    auto* validity = static_cast<X509Validity*>(calloc_nid_postfix(1, sizeof(X509Validity)));
    if (!validity) return nullptr;
    validity->notBefore = AllocAsn1String(before.tag & 0x1f, before.content, before.contentLen);
    validity->notAfter = AllocAsn1String(after.tag & 0x1f, after.content, after.contentLen);
    if (!validity->notBefore || !validity->notAfter) {
        FreeValidity(validity);
        return nullptr;
    }
    return validity;
}

void FreePubkey(X509Pubkey* pubkey) {
    if (!pubkey) return;
    {
        std::lock_guard<std::mutex> lock(x509RegistryMutex);
        pubkeyDerRegistry.erase(pubkey);
    }
    FreeAlgor(pubkey->algor);
    FreeAsn1String(pubkey->publicKey);
    if (pubkey->pkey) EVP_PKEY_free_nid_postfix(pubkey->pkey);
    free_nid_postfix(pubkey);
}

X509Pubkey* ParsePubkey(const DerElement& spkiElem) {
    const unsigned char* cursor = spkiElem.content;
    const unsigned char* const end = spkiElem.content + spkiElem.contentLen;
    DerElement algorElem;
    DerElement bitsElem;
    if (!ReadDer(cursor, end, algorElem) || algorElem.tag != 0x30) return nullptr;
    if (!ReadDer(cursor, end, bitsElem) || bitsElem.tag != 0x03 || bitsElem.contentLen == 0) return nullptr;
    auto* pubkey = static_cast<X509Pubkey*>(calloc_nid_postfix(1, sizeof(X509Pubkey)));
    if (!pubkey) return nullptr;
    pubkey->algor = ParseAlgor(algorElem.content, algorElem.contentLen);
    pubkey->publicKey = AllocAsn1String(3, bitsElem.content + 1, bitsElem.contentLen - 1);
    if (!pubkey->algor || !pubkey->publicKey) {
        FreePubkey(pubkey);
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(x509RegistryMutex);
        pubkeyDerRegistry[pubkey].assign(spkiElem.raw, spkiElem.raw + spkiElem.rawLen);
    }
    return pubkey;
}

void FreeExtension(X509Extension* ext) {
    if (!ext) return;
    LibreSslAsn1ObjectFree_nid_no_patch(ext->object);
    FreeAsn1String(ext->value);
    free_nid_postfix(ext);
}

void FreeExtensions(LibreSslStack* extensions) {
    if (!extensions) return;
    for (int i = 0; i < extensions->num; ++i)
        FreeExtension(reinterpret_cast<X509Extension*>(extensions->data[i]));
    FreeStackShell(extensions);
}

LibreSslStack* ParseExtensions(const unsigned char* content, std::size_t contentLen) {
    const unsigned char* cursor = content;
    const unsigned char* const end = content + contentLen;
    DerElement seqElem;
    if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return nullptr;
    LibreSslStack* stack = AllocStack();
    if (!stack) return nullptr;
    const unsigned char* extCursor = seqElem.content;
    const unsigned char* const extEnd = seqElem.content + seqElem.contentLen;
    while (extCursor < extEnd) {
        DerElement extElem;
        if (!ReadDer(extCursor, extEnd, extElem) || extElem.tag != 0x30) {
            FreeExtensions(stack);
            return nullptr;
        }
        const unsigned char* fCursor = extElem.content;
        const unsigned char* const fEnd = extElem.content + extElem.contentLen;
        DerElement oidElem;
        if (!ReadDer(fCursor, fEnd, oidElem) || oidElem.tag != 0x06) {
            FreeExtensions(stack);
            return nullptr;
        }
        DerElement nextElem;
        if (!ReadDer(fCursor, fEnd, nextElem)) {
            FreeExtensions(stack);
            return nullptr;
        }
        int critical = -1;
        DerElement valElem = nextElem;
        if (nextElem.tag == 0x01) {
            critical = (nextElem.contentLen > 0 && nextElem.content[0] != 0) ? 0xff : -1;
            if (!ReadDer(fCursor, fEnd, valElem)) {
                FreeExtensions(stack);
                return nullptr;
            }
        }
        if (valElem.tag != 0x04) {
            FreeExtensions(stack);
            return nullptr;
        }
        auto* ext = static_cast<X509Extension*>(calloc_nid_postfix(1, sizeof(X509Extension)));
        if (!ext) {
            FreeExtensions(stack);
            return nullptr;
        }
        ext->object = AllocAsn1ObjectFromOid(oidElem.content, oidElem.contentLen);
        ext->critical = critical;
        ext->value = AllocAsn1String(4, valElem.content, valElem.contentLen);
        if (!ext->object || !ext->value || !PushStack(stack, ext)) {
            FreeExtension(ext);
            FreeExtensions(stack);
            return nullptr;
        }
    }
    return stack;
}

Asn1String* ParseInteger(const DerElement& elem) {
    if (elem.contentLen == 0) return AllocAsn1String(2, nullptr, 0);
    const unsigned char* ptr = elem.content;
    std::size_t len = elem.contentLen;
    if (len > 1 && ptr[0] == 0x00) {
        ++ptr;
        --len;
    }
    return AllocAsn1String(2, ptr, len);
}

void FreeCertInfo(LibreSslX509CertInfo* info) {
    if (!info) return;
    FreeAsn1String(static_cast<Asn1String*>(info->version));
    FreeAsn1String(static_cast<Asn1String*>(info->serialNumber));
    FreeAlgor(static_cast<X509Algor*>(info->signature));
    LibreSslX509NameFree_nid_no_patch(static_cast<LibreSslX509Name*>(info->issuer));
    FreeValidity(static_cast<X509Validity*>(info->validity));
    LibreSslX509NameFree_nid_no_patch(static_cast<LibreSslX509Name*>(info->subject));
    FreePubkey(static_cast<X509Pubkey*>(info->key));
    FreeAsn1String(static_cast<Asn1String*>(info->issuerUid));
    FreeAsn1String(static_cast<Asn1String*>(info->subjectUid));
    FreeExtensions(static_cast<LibreSslStack*>(info->extensions));
    free_nid_postfix(info->enc.enc);
    free_nid_postfix(info);
}

LibreSslX509* DecodeCertificateDer(const unsigned char* der, std::size_t derLen) {
    mbedtls_x509_crt parsed;
    mbedtls_x509_crt_init(&parsed);
    const int status = mbedtls_x509_crt_parse_der(&parsed, der, derLen);
    mbedtls_x509_crt_free(&parsed);
    if (status != 0) return nullptr;

    const unsigned char* cursor = der;
    const unsigned char* const end = der + derLen;
    DerElement certElem;
    if (!ReadDer(cursor, end, certElem) || certElem.tag != 0x30) return nullptr;

    const unsigned char* certCursor = certElem.content;
    const unsigned char* const certEnd = certElem.content + certElem.contentLen;
    DerElement tbsElem;
    DerElement sigAlgElem;
    DerElement sigValElem;
    if (!ReadDer(certCursor, certEnd, tbsElem) || tbsElem.tag != 0x30) return nullptr;
    if (!ReadDer(certCursor, certEnd, sigAlgElem) || sigAlgElem.tag != 0x30) return nullptr;
    if (!ReadDer(certCursor, certEnd, sigValElem) || sigValElem.tag != 0x03 || sigValElem.contentLen == 0) return nullptr;

    auto* cert = static_cast<LibreSslX509*>(calloc_nid_postfix(1, sizeof(LibreSslX509)));
    auto* info = static_cast<LibreSslX509CertInfo*>(calloc_nid_postfix(1, sizeof(LibreSslX509CertInfo)));
    if (!cert || !info) {
        free_nid_postfix(cert);
        free_nid_postfix(info);
        return nullptr;
    }
    cert->certificateInfo = info;
    cert->references = 1;
    cert->valid = 1;

    info->enc.enc = static_cast<unsigned char*>(malloc_nid_postfix(tbsElem.rawLen));
    if (!info->enc.enc) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }
    std::memcpy(info->enc.enc, tbsElem.raw, tbsElem.rawLen);
    info->enc.len = static_cast<std::int64_t>(tbsElem.rawLen);
    info->enc.modified = 0;

    const unsigned char* tbsCursor = tbsElem.content;
    const unsigned char* const tbsEnd = tbsElem.content + tbsElem.contentLen;
    DerElement field;
    if (!ReadDer(tbsCursor, tbsEnd, field)) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }
    if (field.tag == 0xa0) {
        const unsigned char* vCursor = field.content;
        DerElement verElem;
        if (!ReadDer(vCursor, field.content + field.contentLen, verElem) || verElem.tag != 0x02) {
            X509_free_nid_postfix(cert);
            return nullptr;
        }
        info->version = ParseInteger(verElem);
        if (!ReadDer(tbsCursor, tbsEnd, field)) {
            X509_free_nid_postfix(cert);
            return nullptr;
        }
    }
    if (field.tag != 0x02) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }
    info->serialNumber = ParseInteger(field);

    DerElement tbsSigAlg;
    DerElement issuerElem;
    DerElement validityElem;
    DerElement subjectElem;
    DerElement spkiElem;
    if (!ReadDer(tbsCursor, tbsEnd, tbsSigAlg) || tbsSigAlg.tag != 0x30 ||
        !ReadDer(tbsCursor, tbsEnd, issuerElem) || issuerElem.tag != 0x30 ||
        !ReadDer(tbsCursor, tbsEnd, validityElem) || validityElem.tag != 0x30 ||
        !ReadDer(tbsCursor, tbsEnd, subjectElem) || subjectElem.tag != 0x30 ||
        !ReadDer(tbsCursor, tbsEnd, spkiElem) || spkiElem.tag != 0x30) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }
    info->signature = ParseAlgor(tbsSigAlg.content, tbsSigAlg.contentLen);
    info->issuer = ParseX509Name(issuerElem.content, issuerElem.contentLen);
    info->validity = ParseValidity(validityElem.content, validityElem.contentLen);
    info->subject = ParseX509Name(subjectElem.content, subjectElem.contentLen);
    info->key = ParsePubkey(spkiElem);
    if (!info->signature || !info->issuer || !info->validity || !info->subject || !info->key) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }
    while (tbsCursor < tbsEnd) {
        DerElement opt;
        if (!ReadDer(tbsCursor, tbsEnd, opt)) {
            X509_free_nid_postfix(cert);
            return nullptr;
        }
        if (opt.tag == 0x81) {
            info->issuerUid = AllocAsn1String(3, opt.content, opt.contentLen);
        } else if (opt.tag == 0x82) {
            info->subjectUid = AllocAsn1String(3, opt.content, opt.contentLen);
        } else if (opt.tag == 0xa3) {
            info->extensions = ParseExtensions(opt.content, opt.contentLen);
            if (!info->extensions) {
                X509_free_nid_postfix(cert);
                return nullptr;
            }
        }
    }
    cert->signatureAlgorithm = ParseAlgor(sigAlgElem.content, sigAlgElem.contentLen);
    cert->signature = AllocAsn1String(3, sigValElem.content + 1, sigValElem.contentLen - 1);
    if (!cert->signatureAlgorithm || !cert->signature) {
        X509_free_nid_postfix(cert);
        return nullptr;
    }

    {
        std::lock_guard<std::mutex> lock(x509RegistryMutex);
        CertMetadata meta;
        meta.fullDer.assign(der, der + derLen);
        meta.spkiDer.assign(spkiElem.raw, spkiElem.raw + spkiElem.rawLen);
        certRegistry.emplace(cert, std::move(meta));
    }
    return cert;
}

std::vector<unsigned char> RegisteredPubkeyDer(const X509Pubkey* pubkey) {
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    const auto it = pubkeyDerRegistry.find(pubkey);
    return it != pubkeyDerRegistry.end() ? it->second : std::vector<unsigned char>{};
}

std::vector<unsigned char> EncodePubkeyDer(const X509Pubkey* pubkey) {
    if (auto registered = RegisteredPubkeyDer(pubkey); !registered.empty()) return registered;
    if (!pubkey || !pubkey->algor || !pubkey->algor->algorithm || !pubkey->publicKey) return {};
    std::vector<unsigned char> algorContent;
    const auto* obj = pubkey->algor->algorithm;
    AppendDerTlv(algorContent, 0x06, obj->data, static_cast<std::size_t>(std::max(0, obj->length)));
    if (pubkey->algor->parameter) {
        const auto* param = pubkey->algor->parameter;
        if (param->type == 5) {
            AppendDerTlv(algorContent, 0x05, nullptr, 0);
        } else if (param->type == 6 && param->value) {
            const auto* pObj = static_cast<const LibreSslAsn1Object*>(param->value);
            AppendDerTlv(algorContent, 0x06, pObj->data, static_cast<std::size_t>(std::max(0, pObj->length)));
        }
    }
    std::vector<unsigned char> seqContent;
    AppendDerTlv(seqContent, 0x30, algorContent.data(), algorContent.size());
    std::vector<unsigned char> bitPayload;
    bitPayload.push_back(0x00);
    if (pubkey->publicKey->data && pubkey->publicKey->length > 0)
        bitPayload.insert(bitPayload.end(), pubkey->publicKey->data, pubkey->publicKey->data + pubkey->publicKey->length);
    AppendDerTlv(seqContent, 0x03, bitPayload.data(), bitPayload.size());
    std::vector<unsigned char> full;
    AppendDerTlv(full, 0x30, seqContent.data(), seqContent.size());
    return full;
}

const X509Extension* FindExtension(const LibreSslX509* cert, int nid, int startIndex, int* foundIndex) {
    if (!cert || !cert->certificateInfo) return nullptr;
    const auto* info = static_cast<const LibreSslX509CertInfo*>(cert->certificateInfo);
    const auto* extensions = static_cast<const LibreSslStack*>(info->extensions);
    if (!extensions || !extensions->data) return nullptr;
    for (int i = std::max(0, startIndex); i < extensions->num; ++i) {
        const auto* ext = reinterpret_cast<const X509Extension*>(extensions->data[i]);
        if (!ext || !ext->object) continue;
        if (OBJ_obj2nid_nid_postfix(ext->object) == nid) {
            if (foundIndex) *foundIndex = i;
            return ext;
        }
    }
    return nullptr;
}

LibreSslStack* DecodeGeneralNames(const unsigned char* data, std::size_t len) {
    const unsigned char* cursor = data;
    const unsigned char* const end = data + len;
    DerElement seqElem;
    if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return nullptr;
    LibreSslStack* stack = AllocStack();
    if (!stack) return nullptr;
    const unsigned char* itemCursor = seqElem.content;
    const unsigned char* const itemEnd = seqElem.content + seqElem.contentLen;
    while (itemCursor < itemEnd) {
        DerElement item;
        if (!ReadDer(itemCursor, itemEnd, item)) {
            GENERAL_NAMES_free_nid_postfix(stack);
            return nullptr;
        }
        const int gnType = item.tag & 0x1f;
        auto* gn = static_cast<LibreSslGeneralName*>(calloc_nid_postfix(1, sizeof(LibreSslGeneralName)));
        if (!gn) {
            GENERAL_NAMES_free_nid_postfix(stack);
            return nullptr;
        }
        gn->type = gnType;
        if (gnType == 0) {
            if ((item.tag & 0xe0) == 0xa0) {
                const unsigned char* onCursor = item.content;
                const unsigned char* const onEnd = item.content + item.contentLen;
                DerElement oidElem;
                DerElement valWrap;
                if (ReadDer(onCursor, onEnd, oidElem) && oidElem.tag == 0x06 &&
                    ReadDer(onCursor, onEnd, valWrap) && valWrap.tag == 0xa0 && onCursor == onEnd) {
                    const unsigned char* vCursor = valWrap.content;
                    const unsigned char* const vEnd = valWrap.content + valWrap.contentLen;
                    DerElement valElem;
                    if (ReadDer(vCursor, vEnd, valElem) && vCursor == vEnd) {
                        auto* other = static_cast<OtherName*>(calloc_nid_postfix(1, sizeof(OtherName)));
                        if (other) {
                            other->typeId = AllocAsn1ObjectFromOid(oidElem.content, oidElem.contentLen);
                            other->value = ParseAsn1Type(valElem);
                            if (other->typeId && other->value) {
                                gn->value = other;
                            } else {
                                LibreSslAsn1ObjectFree_nid_no_patch(other->typeId);
                                FreeAsn1Type(other->value);
                                free_nid_postfix(other);
                            }
                        }
                    }
                }
            }
        } else if (gnType == 1 || gnType == 2 || gnType == 6) {
            gn->value = AllocAsn1String(22, item.content, item.contentLen);
        } else if (gnType == 3) {
            gn->value = AllocAsn1String(16, item.raw, item.rawLen);
        } else if (gnType == 4) {
            const unsigned char* nameCursor = item.content;
            DerElement nameSeq;
            if (ReadDer(nameCursor, item.content + item.contentLen, nameSeq) && nameSeq.tag == 0x30)
                gn->value = ParseX509Name(nameSeq.content, nameSeq.contentLen);
        } else if (gnType == 5) {
            if ((item.tag & 0xe0) == 0xa0) {
                const unsigned char* ediCursor = item.content;
                const unsigned char* const ediEnd = item.content + item.contentLen;
                Asn1String* assigner = nullptr;
                Asn1String* party = nullptr;
                bool ok = true;
                while (ediCursor < ediEnd) {
                    DerElement field;
                    if (!ReadDer(ediCursor, ediEnd, field)) {
                        ok = false;
                        break;
                    }
                    const unsigned char* strData = field.content;
                    std::size_t strLen = field.contentLen;
                    std::int32_t strType = 12;
                    if (field.tag == 0xa0 || field.tag == 0xa1) {
                        const unsigned char* innerCur = field.content;
                        DerElement innerElem;
                        if (!ReadDer(innerCur, field.content + field.contentLen, innerElem) ||
                            innerCur != field.content + field.contentLen) {
                            ok = false;
                            break;
                        }
                        strData = innerElem.content;
                        strLen = innerElem.contentLen;
                        strType = innerElem.tag & 0x1f;
                    }
                    if ((field.tag == 0xa0 || field.tag == 0x80) && !assigner) {
                        assigner = AllocAsn1String(strType, strData, strLen);
                        if (!assigner) {
                            ok = false;
                            break;
                        }
                    } else if ((field.tag == 0xa1 || field.tag == 0x81) && !party) {
                        party = AllocAsn1String(strType, strData, strLen);
                        if (!party) {
                            ok = false;
                            break;
                        }
                    } else {
                        ok = false;
                        break;
                    }
                }
                if (ok && party) {
                    auto* edi = static_cast<EdiPartyName*>(calloc_nid_postfix(1, sizeof(EdiPartyName)));
                    if (edi) {
                        edi->nameAssigner = assigner;
                        edi->partyName = party;
                        gn->value = edi;
                    } else {
                        FreeAsn1String(assigner);
                        FreeAsn1String(party);
                    }
                } else {
                    FreeAsn1String(assigner);
                    FreeAsn1String(party);
                }
            }
        } else if (gnType == 7) {
            gn->value = AllocAsn1String(4, item.content, item.contentLen);
        } else if (gnType == 8) {
            gn->value = AllocAsn1ObjectFromOid(item.content, item.contentLen);
        }
        if (!gn->value || !PushStack(stack, gn)) {
            GENERAL_NAME_free_nid_postfix(gn);
            GENERAL_NAMES_free_nid_postfix(stack);
            return nullptr;
        }
    }
    return stack;
}

void* DecodeExtensionValue(int nid, const Asn1String* value) {
    if (!value || !value->data || value->length <= 0) return nullptr;
    const unsigned char* data = value->data;
    const std::size_t len = static_cast<std::size_t>(value->length);
    const unsigned char* cursor = data;
    const unsigned char* const end = data + len;

    if (nid == NidSubjectAltName || nid == NidIssuerAltName) {
        return DecodeGeneralNames(data, len);
    }
    if (nid == NidBasicConstraints) {
        DerElement seqElem;
        if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return nullptr;
        auto* bc = static_cast<BasicConstraints*>(calloc_nid_postfix(1, sizeof(BasicConstraints)));
        if (!bc) return nullptr;
        const unsigned char* fCursor = seqElem.content;
        const unsigned char* const fEnd = seqElem.content + seqElem.contentLen;
        while (fCursor < fEnd) {
            DerElement f;
            if (!ReadDer(fCursor, fEnd, f)) {
                FreeAsn1String(bc->pathlen);
                free_nid_postfix(bc);
                return nullptr;
            }
            if (f.tag == 0x01) bc->ca = (f.contentLen > 0 && f.content[0] != 0) ? 0xff : 0;
            else if (f.tag == 0x02) bc->pathlen = ParseInteger(f);
        }
        return bc;
    }
    if (nid == NidKeyUsage) {
        DerElement bits;
        if (!ReadDer(cursor, end, bits) || bits.tag != 0x03 || bits.contentLen == 0) return nullptr;
        return AllocAsn1String(3, bits.content + 1, bits.contentLen - 1);
    }
    if (nid == NidSubjectKeyIdentifier) {
        DerElement oct;
        if (!ReadDer(cursor, end, oct) || oct.tag != 0x04) return nullptr;
        return AllocAsn1String(4, oct.content, oct.contentLen);
    }
    if (nid == NidExtKeyUsage) {
        DerElement seqElem;
        if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return nullptr;
        LibreSslStack* stack = AllocStack();
        if (!stack) return nullptr;
        const unsigned char* oCursor = seqElem.content;
        const unsigned char* const oEnd = seqElem.content + seqElem.contentLen;
        while (oCursor < oEnd) {
            DerElement oid;
            if (!ReadDer(oCursor, oEnd, oid) || oid.tag != 0x06) {
                for (int i = 0; i < stack->num; ++i)
                    LibreSslAsn1ObjectFree_nid_no_patch(reinterpret_cast<LibreSslAsn1Object*>(stack->data[i]));
                FreeStackShell(stack);
                return nullptr;
            }
            auto* obj = AllocAsn1ObjectFromOid(oid.content, oid.contentLen);
            if (!obj || !PushStack(stack, obj)) {
                LibreSslAsn1ObjectFree_nid_no_patch(obj);
                for (int i = 0; i < stack->num; ++i)
                    LibreSslAsn1ObjectFree_nid_no_patch(reinterpret_cast<LibreSslAsn1Object*>(stack->data[i]));
                FreeStackShell(stack);
                return nullptr;
            }
        }
        return stack;
    }
    if (nid == NidAuthorityKeyIdentifier) {
        DerElement seqElem;
        if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30) return nullptr;
        auto* akid = static_cast<AuthorityKeyId*>(calloc_nid_postfix(1, sizeof(AuthorityKeyId)));
        if (!akid) return nullptr;
        const unsigned char* fCursor = seqElem.content;
        const unsigned char* const fEnd = seqElem.content + seqElem.contentLen;
        while (fCursor < fEnd) {
            DerElement f;
            if (!ReadDer(fCursor, fEnd, f)) {
                FreeAsn1String(akid->keyid);
                GENERAL_NAMES_free_nid_postfix(akid->issuer);
                FreeAsn1String(akid->serial);
                free_nid_postfix(akid);
                return nullptr;
            }
            if (f.tag == 0x80) {
                akid->keyid = AllocAsn1String(4, f.content, f.contentLen);
            } else if (f.tag == 0xa1) {
                std::vector<unsigned char> wrapped;
                AppendDerTlv(wrapped, 0x30, f.content, f.contentLen);
                akid->issuer = DecodeGeneralNames(wrapped.data(), wrapped.size());
            } else if (f.tag == 0x82) {
                akid->serial = ParseInteger(f);
            }
        }
        return akid;
    }
    return nullptr;
}

bool SameAsn1String(const Asn1String* a, const Asn1String* b) {
    if (!a || !b || a->length != b->length) return false;
    if (a->length <= 0) return true;
    return a->data && b->data && std::memcmp(a->data, b->data, static_cast<std::size_t>(a->length)) == 0;
}

bool SameName(const LibreSslX509Name* a, const LibreSslX509Name* b) {
    if (!a || !b) return false;
    if (a->canonEnclen != b->canonEnclen) return false;
    if (a->canonEnclen <= 0) return true;
    return a->canonEnc && b->canonEnc && std::memcmp(a->canonEnc, b->canonEnc, static_cast<std::size_t>(a->canonEnclen)) == 0;
}

std::string Base64Encode(const unsigned char* data, std::size_t len) {
    static constexpr char Table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4 + (len / 48) + 8);
    std::size_t col = 0;
    const auto emit = [&](char ch) {
        out.push_back(ch);
        if (++col == 64) {
            out.push_back('\n');
            col = 0;
        }
    };
    for (std::size_t i = 0; i < len; i += 3) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        const std::uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        emit(Table[(triple >> 18) & 0x3f]);
        emit(Table[(triple >> 12) & 0x3f]);
        emit((i + 1 < len) ? Table[(triple >> 6) & 0x3f] : '=');
        emit((i + 2 < len) ? Table[triple & 0x3f] : '=');
    }
    if (col != 0) out.push_back('\n');
    return out;
}

std::string ReadGuestCString(const char* ptr, const char* function) {
    if (!ptr) throw std::invalid_argument(std::string(function) + ": null string");
    std::string result;
    constexpr std::uintptr_t Page = 4096;
    auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    char chunk[Page];
    for (;;) {
        const std::size_t size = Page - (addr % Page);
        CopyIn(chunk, reinterpret_cast<const void*>(addr), size, function);
        const auto* nul = static_cast<const char*>(std::memchr(chunk, '\0', size));
        result.append(chunk, nul ? static_cast<std::size_t>(nul - chunk) : size);
        if (nul) return result;
        addr += size;
    }
}

bool GetCertDer(const LibreSslX509* cert, std::vector<unsigned char>& out) {
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    auto it = certRegistry.find(cert);
    if (it == certRegistry.end()) return false;
    out = it->second.fullDer;
    return true;
}

bool GetCrlDer(const LibreSslX509Crl* crl, std::vector<unsigned char>& out) {
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    auto it = crlRegistry.find(crl);
    if (it == crlRegistry.end()) return false;
    out = it->second.fullDer;
    return true;
}

int MapMbedtlsVerifyFlags(std::uint32_t flags, bool selfSigned, int depth) {
    if (flags == 0) return X509VOk;
    if (flags & MBEDTLS_X509_BADCERT_REVOKED) return X509VErrCertRevoked;
    if (flags & MBEDTLS_X509_BADCERT_EXPIRED) return X509VErrCertHasExpired;
    if (flags & MBEDTLS_X509_BADCERT_FUTURE) return X509VErrCertNotYetValid;
    if (flags & MBEDTLS_X509_BADCRL_EXPIRED) return X509VErrCrlHasExpired;
    if (flags & MBEDTLS_X509_BADCRL_FUTURE) return X509VErrCrlNotYetValid;
    if (flags & (MBEDTLS_X509_BADCRL_NOT_TRUSTED | MBEDTLS_X509_BADCRL_BAD_MD |
                 MBEDTLS_X509_BADCRL_BAD_PK | MBEDTLS_X509_BADCRL_BAD_KEY))
        return X509VErrCrlSignatureFailure;
    if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) return X509VErrHostnameMismatch;
    if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) {
        if (selfSigned) return depth == 0 ? X509VErrDepthZeroSelfSigned : X509VErrSelfSignedInChain;
        return X509VErrUnableToGetIssuerCertLocally;
    }
    if (flags & MBEDTLS_X509_BADCERT_BAD_KEY) return X509VErrCertSignatureFailure;
    return X509VErrInvalidCa;
}

bool EqualsAsciiCaseInsensitive(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool StartsWithPunycodePrefix(std::string_view label) {
    return label.size() >= 4 && EqualsAsciiCaseInsensitive(label.substr(0, 4), "xn--");
}

bool HasAtLeastTwoNonEmptyLabels(std::string_view suffix) {
    if (suffix.empty()) return false;
    if (suffix.back() == '.') suffix.remove_suffix(1);
    if (suffix.empty()) return false;
    std::size_t labelCount = 0;
    std::size_t pos = 0;
    while (pos <= suffix.size()) {
        const std::size_t dot = suffix.find('.', pos);
        const std::size_t end = (dot == std::string_view::npos) ? suffix.size() : dot;
        if (end == pos) return false;
        ++labelCount;
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return labelCount >= 2;
}

bool IsIpAddressLiteral(std::string_view host) {
    if (host.find(':') != std::string_view::npos) return true;
    std::size_t pos = 0;
    int parts = 0;
    while (pos < host.size()) {
        const std::size_t dot = host.find('.', pos);
        const std::size_t end = (dot == std::string_view::npos) ? host.size() : dot;
        if (end == pos || end - pos > 3) return false;
        unsigned int value = 0;
        for (std::size_t i = pos; i < end; ++i) {
            const unsigned char ch = static_cast<unsigned char>(host[i]);
            if (ch < '0' || ch > '9') return false;
            value = value * 10u + static_cast<unsigned int>(ch - '0');
        }
        if (value > 255u) return false;
        ++parts;
        if (dot == std::string_view::npos) return parts == 4;
        pos = dot + 1;
    }
    return false;
}

bool MatchDnsPattern(std::string_view pattern, std::string_view host, bool allowWildcards, bool allowPartialWildcards) {
    if (pattern.empty() || host.empty()) return false;
    if (pattern.find('\0') != std::string_view::npos || host.find('\0') != std::string_view::npos) return false;
    if (EqualsAsciiCaseInsensitive(pattern, host)) return true;
    if (!allowWildcards) return false;
    if (IsIpAddressLiteral(host)) return false;
    const std::size_t star = pattern.find('*');
    if (star == std::string_view::npos) return false;
    if (pattern.find('*', star + 1) != std::string_view::npos) return false;
    const std::size_t patternDot = pattern.find('.');
    if (patternDot == std::string_view::npos || star > patternDot) return false;
    if (star != 0 && star + 1 != patternDot) return false;
    if (!HasAtLeastTwoNonEmptyLabels(pattern.substr(patternDot + 1))) return false;
    const std::string_view patternLabel = pattern.substr(0, patternDot);
    const bool isFullLabelWildcard = (patternLabel == "*");
    if (!isFullLabelWildcard && !allowPartialWildcards) return false;
    if (StartsWithPunycodePrefix(patternLabel)) return false;
    const std::size_t hostDot = host.find('.');
    if (hostDot == std::string_view::npos || hostDot == 0) return false;
    if (!EqualsAsciiCaseInsensitive(pattern.substr(patternDot), host.substr(hostDot))) return false;
    const std::string_view hostLabel = host.substr(0, hostDot);
    if (!isFullLabelWildcard && StartsWithPunycodePrefix(hostLabel)) return false;
    const std::string_view prefix = patternLabel.substr(0, star);
    const std::string_view suffix = patternLabel.substr(star + 1);
    if (isFullLabelWildcard ? hostLabel.empty() : (hostLabel.size() < prefix.size() + suffix.size())) return false;
    if (!EqualsAsciiCaseInsensitive(hostLabel.substr(0, prefix.size()), prefix)) return false;
    if (!EqualsAsciiCaseInsensitive(hostLabel.substr(hostLabel.size() - suffix.size()), suffix)) return false;
    return true;
}

bool CheckLeafIpSan(const LibreSslX509* leaf, const unsigned char* ip, std::size_t ipLen) {
    if (!leaf || !ip || ipLen == 0) return false;
    const X509Extension* ext = FindExtension(leaf, NidSubjectAltName, 0, nullptr);
    if (!ext || !ext->value || !ext->value->data || ext->value->length <= 0) return false;
    LibreSslStack* names = DecodeGeneralNames(ext->value->data, static_cast<std::size_t>(ext->value->length));
    if (!names) return false;
    bool matched = false;
    for (int i = 0; i < names->num; ++i) {
        const auto* gn = reinterpret_cast<const LibreSslGeneralName*>(names->data[i]);
        if (!gn || gn->type != 7 || !gn->value) continue;
        const auto* str = static_cast<const Asn1String*>(gn->value);
        if (str->length == static_cast<std::int32_t>(ipLen) && str->data &&
            std::memcmp(str->data, ip, ipLen) == 0) {
            matched = true;
            break;
        }
    }
    GENERAL_NAMES_free_nid_postfix(names);
    return matched;
}

bool CheckLeafHostname(const LibreSslX509* leaf, std::string_view host, std::uint32_t hostFlags) {
    if (!leaf || host.empty()) return false;
    const bool allowWildcards = (hostFlags & X509CheckFlagNoWildcards) == 0;
    const bool allowPartialWildcards = (hostFlags & X509CheckFlagNoPartialWildcards) == 0;
    bool sawDnsSan = false;
    const X509Extension* ext = FindExtension(leaf, NidSubjectAltName, 0, nullptr);
    if (ext && ext->value && ext->value->data && ext->value->length > 0) {
        LibreSslStack* names = DecodeGeneralNames(ext->value->data, static_cast<std::size_t>(ext->value->length));
        if (names) {
            bool matched = false;
            for (int i = 0; i < names->num; ++i) {
                const auto* gn = reinterpret_cast<const LibreSslGeneralName*>(names->data[i]);
                if (!gn || gn->type != 2 || !gn->value) continue;
                sawDnsSan = true;
                const auto* str = static_cast<const Asn1String*>(gn->value);
                if (str->data && str->length > 0) {
                    const std::string_view candidate(reinterpret_cast<const char*>(str->data), static_cast<std::size_t>(str->length));
                    if (MatchDnsPattern(candidate, host, allowWildcards, allowPartialWildcards)) {
                        matched = true;
                        break;
                    }
                }
            }
            GENERAL_NAMES_free_nid_postfix(names);
            if (matched) return true;
            if (sawDnsSan && !(hostFlags & X509CheckFlagAlwaysCheckSubject)) return false;
        }
    }
    if (hostFlags & X509CheckFlagNeverCheckSubject) return false;
    if (!leaf->certificateInfo) return false;
    const auto* info = static_cast<const LibreSslX509CertInfo*>(leaf->certificateInfo);
    const auto* subject = static_cast<const LibreSslX509Name*>(info->subject);
    if (!subject || !subject->entries) return false;
    for (int i = 0; i < subject->entries->num; ++i) {
        const auto* entry = reinterpret_cast<const LibreSslX509NameEntry*>(subject->entries->data[i]);
        if (!entry || !entry->object || !entry->value) continue;
        if (OBJ_obj2nid_nid_postfix(static_cast<const LibreSslAsn1Object*>(entry->object)) != NidCommonName) continue;
        const auto* val = static_cast<const Asn1String*>(entry->value);
        std::string cn;
        if (val->data && val->length > 0 &&
            DecodeCnStringToUtf8(val->type, val->data, static_cast<std::size_t>(val->length), cn) &&
            MatchDnsPattern(cn, host, allowWildcards, allowPartialWildcards))
            return true;
    }
    return false;
}

bool VerifyCrlSignature(const mbedtls_x509_crl* crl, const mbedtls_x509_crt* issuer) {
    if (!crl || !issuer || !crl->tbs.p || crl->tbs.len == 0) return false;
    const mbedtls_md_info_t* mdInfo = mbedtls_md_info_from_type(crl->MBEDTLS_PRIVATE(sig_md));
    if (!mdInfo) return false;
    unsigned char hash[MBEDTLS_MD_MAX_SIZE];
    if (mbedtls_md(mdInfo, crl->tbs.p, crl->tbs.len, hash) != 0) return false;
    return mbedtls_pk_verify_ext(crl->MBEDTLS_PRIVATE(sig_pk), crl->MBEDTLS_PRIVATE(sig_opts),
                                 const_cast<mbedtls_pk_context*>(&issuer->pk),
                                 crl->MBEDTLS_PRIVATE(sig_md), hash, mbedtls_md_get_size(mdInfo),
                                 crl->MBEDTLS_PRIVATE(sig).p, crl->MBEDTLS_PRIVATE(sig).len) == 0;
}

bool MbedtlsStringEquals(const mbedtls_x509_buf& a, const mbedtls_x509_buf& b) {
    if (a.len != b.len) return false;
    if (a.len > 0 && (!a.p || !b.p)) return false;
    if (a.tag == b.tag && (a.len == 0 || std::memcmp(a.p, b.p, a.len) == 0)) return true;
    const bool aStr = (a.tag == MBEDTLS_ASN1_UTF8_STRING || a.tag == MBEDTLS_ASN1_PRINTABLE_STRING);
    const bool bStr = (b.tag == MBEDTLS_ASN1_UTF8_STRING || b.tag == MBEDTLS_ASN1_PRINTABLE_STRING);
    if (!aStr || !bStr) return false;
    return EqualsAsciiCaseInsensitive(
        std::string_view(reinterpret_cast<const char*>(a.p), a.len),
        std::string_view(reinterpret_cast<const char*>(b.p), b.len));
}

bool MbedtlsNameEquals(const mbedtls_x509_name* a, const mbedtls_x509_name* b) {
    while (a != nullptr || b != nullptr) {
        if (a == nullptr || b == nullptr) return false;
        if (a->oid.tag != b->oid.tag || a->oid.len != b->oid.len) return false;
        if (a->oid.len > 0 && (!a->oid.p || !b->oid.p || std::memcmp(a->oid.p, b->oid.p, a->oid.len) != 0))
            return false;
        if (!MbedtlsStringEquals(a->val, b->val)) return false;
        if (a->MBEDTLS_PRIVATE(next_merged) != b->MBEDTLS_PRIVATE(next_merged)) return false;
        a = a->next;
        b = b->next;
    }
    return true;
}

bool IsLocallyTrustedLeaf(const mbedtls_x509_crt* crt, const mbedtls_x509_crt* trustCa) {
    if (!crt || !trustCa || !crt->raw.p || crt->raw.len == 0) return false;
    if (!MbedtlsNameEquals(&crt->issuer, &crt->subject)) return false;
    for (const mbedtls_x509_crt* cur = trustCa; cur != nullptr; cur = cur->next) {
        if (cur->raw.p && cur->raw.len == crt->raw.len &&
            std::memcmp(cur->raw.p, crt->raw.p, crt->raw.len) == 0)
            return true;
    }
    return false;
}

bool CheckDirectTrustedLeafCrl(const mbedtls_x509_crt* cert, const mbedtls_x509_crl* crls, std::uint32_t& flags) {
    if (!cert || !crls) return false;
    bool sawMatchingIssuer = false;
    const bool canSignCrl = (mbedtls_x509_crt_check_key_usage(cert, MBEDTLS_X509_KU_CRL_SIGN) == 0);
    std::vector<const mbedtls_x509_crl*> currentCrls;
    std::vector<const mbedtls_x509_crl*> outOfWindowCrls;
    for (const mbedtls_x509_crl* crl = crls; crl != nullptr; crl = crl->next) {
        if (!crl->raw.p) continue;
        if (!MbedtlsNameEquals(&crl->issuer, &cert->issuer)) continue;
        sawMatchingIssuer = true;
        if (!canSignCrl) continue;
        if (!VerifyCrlSignature(crl, cert)) continue;
        const bool expired = mbedtls_x509_time_is_past(&crl->next_update) != 0;
        const bool future = mbedtls_x509_time_is_future(&crl->this_update) != 0;
        if (!expired && !future) {
            currentCrls.push_back(crl);
        } else {
            outOfWindowCrls.push_back(crl);
        }
    }
    if (!currentCrls.empty()) {
        for (const mbedtls_x509_crl* crl : currentCrls) {
            if (mbedtls_x509_crt_is_revoked(cert, crl) == 1) flags |= MBEDTLS_X509_BADCERT_REVOKED;
        }
        return true;
    }
    if (!outOfWindowCrls.empty()) {
        for (const mbedtls_x509_crl* crl : outOfWindowCrls) {
            if (mbedtls_x509_time_is_past(&crl->next_update)) flags |= MBEDTLS_X509_BADCRL_EXPIRED;
            if (mbedtls_x509_time_is_future(&crl->this_update)) flags |= MBEDTLS_X509_BADCRL_FUTURE;
            if (mbedtls_x509_crt_is_revoked(cert, crl) == 1) flags |= MBEDTLS_X509_BADCERT_REVOKED;
        }
        return true;
    }
    if (sawMatchingIssuer) flags |= MBEDTLS_X509_BADCRL_NOT_TRUSTED;
    return false;
}

bool ReadAllBioContent(LibreSsl::Bio* bio, std::string& out, const char* caller) {
    constexpr int BioFlagsShouldRetry = 0x08;
    out.clear();
    char chunk[4096];
    for (;;) {
        const LibreSsl::Bio bioCopy = LoadGuest(bio, caller);
        if (!bioCopy.method) return false;
        const LibreSsl::BioMethod methodCopy = LoadGuest(bioCopy.method, caller);
        if (!methodCopy.read) return false;
        const int got = methodCopy.read(bio, chunk, sizeof(chunk));
        if (got > 0) {
            out.append(chunk, static_cast<std::size_t>(got));
            continue;
        }
        if (got == 0) return true;
        const LibreSsl::Bio afterRead = LoadGuest(bio, caller);
        if ((afterRead.flags & BioFlagsShouldRetry) != 0) return true;
        return false;
    }
}

void AppendDerBignum(std::vector<unsigned char>& out, const Bignum* bn) {
    std::vector<unsigned char> payload;
    if (bn) {
        const int bits = BN_num_bits_nid_postfix(bn);
        const int byteCount = (bits + 7) / 8;
        if (byteCount > 0) {
            payload.resize(static_cast<std::size_t>(byteCount));
            BN_bn2bin_nid_postfix(bn, payload.data());
        }
    }
    if (payload.empty()) {
        payload.push_back(0x00);
    } else if ((payload[0] & 0x80u) != 0) {
        payload.insert(payload.begin(), 0x00);
    }
    AppendDerTlv(out, 0x02, payload.data(), payload.size());
}

std::uint32_t HashCanonicalNameBytes(const std::vector<unsigned char>& canonical) {
    unsigned char digest[20]{};
    mbedtls_sha1(canonical.data(), canonical.size(), digest);
    return static_cast<std::uint32_t>(digest[0]) |
           (static_cast<std::uint32_t>(digest[1]) << 8) |
           (static_cast<std::uint32_t>(digest[2]) << 16) |
           (static_cast<std::uint32_t>(digest[3]) << 24);
}

bool HasApplicableCrl(const mbedtls_x509_crt* cert, const mbedtls_x509_crl* crls) {
    if (!cert || !crls) return false;
    for (const mbedtls_x509_crl* crl = crls; crl != nullptr; crl = crl->next) {
        if (crl->raw.p == nullptr) continue;
        if (MbedtlsNameEquals(&crl->issuer, &cert->issuer)) return true;
    }
    return false;
}

void* DecodePemPrivateKeyToEvpPkey(const std::string& label, const unsigned char* rawData, long decodedLen, const char* function) {
    if (!rawData || decodedLen <= 0) return nullptr;
    if (label == "RSA PRIVATE KEY") {
        const unsigned char* p = rawData;
        LibreSslRsa* rsa = LibreSsl::DecodeRsaPrivateKey(&p, decodedLen, function);
        if (!rsa) return nullptr;
        void* pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !EVP_PKEY_set1_RSA_nid_postfix(pkey, rsa)) {
            RSA_free_nid_postfix(rsa);
            EVP_PKEY_free_nid_postfix(pkey);
            return nullptr;
        }
        RSA_free_nid_postfix(rsa);
        return pkey;
    }
    if (label == "EC PRIVATE KEY") {
        EcKey* ec = LibreSslDecodeEcPrivateKeyDer_nid_no_patch(rawData, static_cast<std::size_t>(decodedLen));
        if (!ec) return nullptr;
        void* pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !LibreSslPkeySet1EcKey_nid_no_patch(pkey, ec)) {
            EC_KEY_free_nid_postfix(ec);
            EVP_PKEY_free_nid_postfix(pkey);
            return nullptr;
        }
        EC_KEY_free_nid_postfix(ec);
        return pkey;
    }
    if (label == "PRIVATE KEY") {
        LibreSsl::Pkcs8Key info;
        const unsigned char* p = rawData;
        if (LibreSsl::DecodePkcs8(&p, decodedLen, info, function)) {
            if (info.algorithm == NidRsaEncryption || info.algorithm == 19) {
                const unsigned char* inner = info.key;
                LibreSslRsa* rsa = LibreSsl::DecodeRsaPrivateKey(&inner, info.keyLength, function);
                if (!rsa) return nullptr;
                void* pkey = EVP_PKEY_new_nid_postfix();
                if (!pkey || !EVP_PKEY_set1_RSA_nid_postfix(pkey, rsa)) {
                    RSA_free_nid_postfix(rsa);
                    EVP_PKEY_free_nid_postfix(pkey);
                    return nullptr;
                }
                RSA_free_nid_postfix(rsa);
                return pkey;
            }
            if (info.algorithm == NidEcPublicKey) {
                EcKey* ec = LibreSslDecodeEcPrivateKeyDer_nid_no_patch(rawData, static_cast<std::size_t>(decodedLen));
                if (!ec) return nullptr;
                void* pkey = EVP_PKEY_new_nid_postfix();
                if (!pkey || !LibreSslPkeySet1EcKey_nid_no_patch(pkey, ec)) {
                    EC_KEY_free_nid_postfix(ec);
                    EVP_PKEY_free_nid_postfix(pkey);
                    return nullptr;
                }
                EC_KEY_free_nid_postfix(ec);
                return pkey;
            }
        }
    }
    return nullptr;
}

bool SameBignum(const Bignum* a, const Bignum* b) {
    if (!a || !b) return false;
    const int bitsA = BN_num_bits_nid_postfix(a);
    const int bitsB = BN_num_bits_nid_postfix(b);
    if (bitsA != bitsB) return false;
    const int bytes = (bitsA + 7) / 8;
    std::vector<unsigned char> bufA(static_cast<std::size_t>(bytes));
    std::vector<unsigned char> bufB(static_cast<std::size_t>(bytes));
    if (bytes > 0) {
        BN_bn2bin_nid_postfix(a, bufA.data());
        BN_bn2bin_nid_postfix(b, bufB.data());
    }
    return bufA == bufB;
}

}

extern "C" {

LibreSslX509Name* LibreSslX509NameDup_nid_no_patch(const LibreSslX509Name* name) {
    if (!name) return nullptr;
    const LibreSslX509Name copy = LoadGuest(name, __func__);
    auto* dup = static_cast<LibreSslX509Name*>(calloc_nid_postfix(1, sizeof(LibreSslX509Name)));
    if (!dup) return nullptr;
    dup->entries = AllocStack();
    if (!dup->entries) {
        free_nid_postfix(dup);
        return nullptr;
    }
    if (copy.entries) {
        const LibreSslStack srcStack = LoadGuest(copy.entries, __func__);
        for (int i = 0; i < srcStack.num; ++i) {
            auto* srcEntryPtr = reinterpret_cast<LibreSslX509NameEntry*>(LoadGuest(srcStack.data + i, __func__));
            if (!srcEntryPtr) continue;
            const LibreSslX509NameEntry srcEntry = LoadGuest(srcEntryPtr, __func__);
            auto* entry = static_cast<LibreSslX509NameEntry*>(calloc_nid_postfix(1, sizeof(LibreSslX509NameEntry)));
            if (!entry) {
                LibreSslX509NameFree_nid_no_patch(dup);
                return nullptr;
            }
            if (srcEntry.object) {
                const auto srcObj = LoadGuest(static_cast<const LibreSslAsn1Object*>(srcEntry.object), __func__);
                entry->object = AllocAsn1ObjectFromOid(srcObj.data, static_cast<std::size_t>(std::max(0, srcObj.length)));
            }
            if (srcEntry.value) {
                const auto srcVal = LoadGuest(static_cast<const Asn1String*>(srcEntry.value), __func__);
                entry->value = AllocAsn1String(srcVal.type, srcVal.data, static_cast<std::size_t>(std::max(0, srcVal.length)));
            }
            entry->set = srcEntry.set;
            entry->size = srcEntry.size;
            if (!PushStack(dup->entries, entry)) {
                LibreSslAsn1ObjectFree_nid_no_patch(static_cast<LibreSslAsn1Object*>(entry->object));
                FreeAsn1String(static_cast<Asn1String*>(entry->value));
                free_nid_postfix(entry);
                LibreSslX509NameFree_nid_no_patch(dup);
                return nullptr;
            }
        }
    }
    if (copy.canonEnc && copy.canonEnclen > 0) {
        dup->canonEnc = static_cast<unsigned char*>(malloc_nid_postfix(static_cast<std::size_t>(copy.canonEnclen)));
        if (!dup->canonEnc) {
            LibreSslX509NameFree_nid_no_patch(dup);
            return nullptr;
        }
        CopyIn(dup->canonEnc, copy.canonEnc, static_cast<std::size_t>(copy.canonEnclen), __func__);
        dup->canonEnclen = copy.canonEnclen;
    }
    return dup;
}

LibreSslX509Crl* LibreSslD2iX509Crl_nid_no_patch(const unsigned char* data, std::size_t length) {
    if (!data || length == 0) return nullptr;
    mbedtls_x509_crl parsed;
    mbedtls_x509_crl_init(&parsed);
    const int status = mbedtls_x509_crl_parse_der(&parsed, data, length);
    std::vector<unsigned char> issuerCanonical;
    if (status == 0 && parsed.issuer_raw.p && parsed.issuer_raw.len > 0)
        issuerCanonical = CanonicalizeNameDer(parsed.issuer_raw.p, parsed.issuer_raw.len);
    mbedtls_x509_crl_free(&parsed);
    if (status != 0) return nullptr;

    auto* crl = static_cast<LibreSslX509Crl*>(calloc_nid_postfix(1, sizeof(LibreSslX509Crl)));
    if (!crl) return nullptr;
    crl->references = 1;
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    CrlMetadata meta;
    meta.fullDer.assign(data, data + length);
    meta.issuerCanonical = std::move(issuerCanonical);
    crlRegistry.emplace(crl, std::move(meta));
    return crl;
}

void LibreSslX509CrlFree_nid_no_patch(LibreSslX509Crl* crl) {
    if (!crl) return;
    if (AdjustRef(&crl->references, -1, __func__) - 1 > 0) return;
    {
        std::lock_guard<std::mutex> lock(x509RegistryMutex);
        crlRegistry.erase(crl);
    }
    free_nid_postfix(crl);
}

bool LibreSslX509CrlSame_nid_no_patch(const LibreSslX509Crl* first, const LibreSslX509Crl* second) {
    if (first == second) return true;
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    const auto itA = crlRegistry.find(first);
    const auto itB = crlRegistry.find(second);
    if (itA == crlRegistry.end() || itB == crlRegistry.end()) return false;
    return itA->second.fullDer == itB->second.fullDer;
}

int LibreSslX509CrlCompare_nid_no_patch(const LibreSslX509Crl* first, const LibreSslX509Crl* second) {
    if (first == second) return 0;
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    const auto itA = crlRegistry.find(first);
    const auto itB = crlRegistry.find(second);
    if (itA == crlRegistry.end() || itB == crlRegistry.end()) return first < second ? -1 : 1;
    if (itA->second.issuerCanonical == itB->second.issuerCanonical) return 0;
    return itA->second.issuerCanonical < itB->second.issuerCanonical ? -1 : 1;
}

void LibreSslX509UpRef_nid_no_patch(LibreSslX509* certificate) {
    if (!certificate) return;
    AdjustRef(&certificate->references, 1, __func__);
}

int LibreSslCertSlotForPkey_nid_no_patch(const void* pkey) {
    if (!pkey) return -1;
    const int id = EVP_PKEY_id_nid_postfix(pkey);
    if (id == NidRsaEncryption) return 0;
    if (id == NidEcPublicKey) return 5;
    return -1;
}

int LibreSslCertSlotForX509_nid_no_patch(LibreSslX509* certificate) {
    void* pkey = X509_get_pubkey_nid_postfix(certificate);
    if (!pkey) return -1;
    const int slot = LibreSslCertSlotForPkey_nid_no_patch(pkey);
    EVP_PKEY_free_nid_postfix(pkey);
    return slot;
}

int LibreSslX509CheckPrivateKey_nid_no_patch(const LibreSslX509* certificate, const void* pkey) {
    if (!certificate || !pkey) return 0;
    void* certKey = X509_get_pubkey_nid_postfix(const_cast<LibreSslX509*>(certificate));
    if (!certKey) return 0;
    int match = 0;
    const int certType = EVP_PKEY_id_nid_postfix(certKey);
    const int privType = EVP_PKEY_id_nid_postfix(pkey);
    if (certType == privType) {
        if (certType == NidRsaEncryption) {
            LibreSslRsa* pubRsa = EVP_PKEY_get1_RSA_nid_postfix(certKey);
            LibreSslRsa* privRsa = EVP_PKEY_get1_RSA_nid_postfix(const_cast<void*>(pkey));
            if (pubRsa && privRsa) {
                match = SameBignum(static_cast<const Bignum*>(pubRsa->n), static_cast<const Bignum*>(privRsa->n)) &&
                        SameBignum(static_cast<const Bignum*>(pubRsa->e), static_cast<const Bignum*>(privRsa->e)) ? 1 : 0;
            }
            RSA_free_nid_postfix(pubRsa);
            RSA_free_nid_postfix(privRsa);
        } else if (certType == NidEcPublicKey) {
            EcKey* pubEc = EVP_PKEY_get1_EC_KEY_nid_postfix(certKey);
            EcKey* privEc = EVP_PKEY_get1_EC_KEY_nid_postfix(const_cast<void*>(pkey));
            if (pubEc && privEc) match = LibreSslEcKeysMatch_nid_no_patch(pubEc, privEc);
            EC_KEY_free_nid_postfix(pubEc);
            EC_KEY_free_nid_postfix(privEc);
        }
    }
    EVP_PKEY_free_nid_postfix(certKey);
    return match;
}

LibreSslX509* APS5_VABI d2i_X509_nid_postfix(LibreSslX509** output, const unsigned char** input, std::int64_t length) {
    if (!input) {
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1HeaderTooLong, __FILE__, __LINE__);
        return nullptr;
    }
    const unsigned char* guestPtr = LoadGuest(input, __func__);
    if (length <= 0 || !guestPtr) {
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1HeaderTooLong, __FILE__, __LINE__);
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1BadObjectHeader, __FILE__, __LINE__);
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1NestedError, __FILE__, __LINE__);
        return nullptr;
    }
    std::vector<unsigned char> buf(static_cast<std::size_t>(length));
    CopyIn(buf.data(), guestPtr, buf.size(), __func__);
    const unsigned char* cursor = buf.data();
    const unsigned char* const end = buf.data() + buf.size();
    DerElement outer;
    if (!ReadDer(cursor, end, outer) || outer.tag != 0x30) {
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1BadObjectHeader, __FILE__, __LINE__);
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1NestedError, __FILE__, __LINE__);
        return nullptr;
    }
    LibreSslX509* cert = DecodeCertificateDer(outer.raw, outer.rawLen);
    if (!cert) {
        LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, Asn1NestedError, __FILE__, __LINE__);
        return nullptr;
    }
    struct CertGuard {
        LibreSslX509* ptr;
        ~CertGuard() {
            if (ptr) X509_free_nid_postfix(ptr);
        }
    } certGuard{cert};
    const unsigned char* advanced = guestPtr + outer.rawLen;
    StoreGuest(input, advanced, __func__);
    if (output) {
        LibreSslX509* existing = LoadGuest(output, __func__);
        StoreGuest(output, cert, __func__);
        certGuard.ptr = nullptr;
        if (existing) X509_free_nid_postfix(existing);
    } else {
        certGuard.ptr = nullptr;
    }
    return cert;
}

void APS5_VABI X509_free_nid_postfix(LibreSslX509* certificate) {
    if (!certificate) return;
    const LibreSslX509 copy = LoadGuest(certificate, __func__);
    auto* refPtr = reinterpret_cast<std::int32_t*>(reinterpret_cast<unsigned char*>(certificate) + offsetof(LibreSslX509, references));
    if (AdjustRef(refPtr, -1, __func__) - 1 > 0) return;
    {
        std::lock_guard<std::mutex> lock(x509RegistryMutex);
        certRegistry.erase(certificate);
    }
    FreeCertInfo(static_cast<LibreSslX509CertInfo*>(copy.certificateInfo));
    FreeAlgor(static_cast<X509Algor*>(copy.signatureAlgorithm));
    FreeAsn1String(static_cast<Asn1String*>(copy.signature));
    free_nid_postfix(certificate);
}

void* APS5_VABI X509_get_pubkey_nid_postfix(LibreSslX509* certificate) {
    if (!certificate) return nullptr;
    const LibreSslX509 certCopy = LoadGuest(certificate, __func__);
    if (!certCopy.certificateInfo) return nullptr;
    const auto infoCopy = LoadGuest(static_cast<const LibreSslX509CertInfo*>(certCopy.certificateInfo), __func__);
    if (!infoCopy.key) return nullptr;
    auto* pubkeyPtr = static_cast<X509Pubkey*>(infoCopy.key);
    const X509Pubkey pubkey = LoadGuest(pubkeyPtr, __func__);
    if (pubkey.pkey) {
        LibreSslPkeyUpRef_nid_no_patch(pubkey.pkey);
        return pubkey.pkey;
    }
    if (!pubkey.algor || !pubkey.publicKey) return nullptr;
    const X509Algor algor = LoadGuest(pubkey.algor, __func__);
    if (!algor.algorithm) return nullptr;
    const int algNid = OBJ_obj2nid_nid_postfix(algor.algorithm);
    void* pkey = nullptr;
    if (algNid == NidRsaEncryption) {
        const std::vector<unsigned char> spkiDer = EncodePubkeyDer(pubkeyPtr);
        if (spkiDer.empty()) return nullptr;
        const unsigned char* p = spkiDer.data();
        LibreSslRsa* rsa = d2i_RSA_PUBKEY_nid_postfix(nullptr, &p, static_cast<std::int64_t>(spkiDer.size()));
        if (!rsa) return nullptr;
        pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !EVP_PKEY_set1_RSA_nid_postfix(pkey, rsa)) {
            RSA_free_nid_postfix(rsa);
            EVP_PKEY_free_nid_postfix(pkey);
            return nullptr;
        }
        RSA_free_nid_postfix(rsa);
    } else if (algNid == NidEcPublicKey) {
        if (!algor.parameter) return nullptr;
        const Asn1Type param = LoadGuest(algor.parameter, __func__);
        if (param.type != 6 || !param.value) return nullptr;
        const int curveNid = OBJ_obj2nid_nid_postfix(static_cast<const LibreSslAsn1Object*>(param.value));
        EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(curveNid);
        if (!ec) return nullptr;
        const EcGroup* group = EC_KEY_get0_group_nid_postfix(ec);
        EcPoint* point = EC_POINT_new_nid_postfix(group);
        const Asn1String bits = LoadGuest(pubkey.publicKey, __func__);
        if (!point || bits.length <= 0 || !bits.data ||
            EC_POINT_oct2point_nid_postfix(group, point, bits.data, static_cast<std::size_t>(bits.length), nullptr) != 1 ||
            EC_KEY_set_public_key_nid_postfix(ec, point) != 1) {
            EC_POINT_free_nid_postfix(point);
            EC_KEY_free_nid_postfix(ec);
            return nullptr;
        }
        EC_POINT_free_nid_postfix(point);
        pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !LibreSslPkeySet1EcKey_nid_no_patch(pkey, ec)) {
            EC_KEY_free_nid_postfix(ec);
            EVP_PKEY_free_nid_postfix(pkey);
            return nullptr;
        }
        EC_KEY_free_nid_postfix(ec);
    } else {
        return nullptr;
    }
    StoreGuest(&pubkeyPtr->pkey, pkey, __func__);
    LibreSslPkeyUpRef_nid_no_patch(pkey);
    return pkey;
}

int APS5_VABI i2d_X509_PUBKEY_nid_postfix(const void* pubkey, unsigned char** output) {
    if (!pubkey) return 0;
    std::vector<unsigned char> der = RegisteredPubkeyDer(static_cast<const X509Pubkey*>(pubkey));
    if (der.empty()) der = LibreSslEncodePubkey_nid_no_patch(static_cast<const LibreSslX509Pubkey*>(pubkey));
    if (der.size() > static_cast<std::size_t>(INT_MAX)) return -1;
    const int length = static_cast<int>(der.size());
    if (!output) return length;
    unsigned char* dst = LoadGuest(output, __func__);
    if (!dst) {
        auto* allocated = static_cast<unsigned char*>(malloc_nid_postfix(der.size()));
        if (!allocated) {
            LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, ReasonMallocFailure, __FILE__, __LINE__);
            return -1;
        }
        std::memcpy(allocated, der.data(), der.size());
        try {
            StoreGuest(output, allocated, __func__);
        } catch (...) {
            free_nid_postfix(allocated);
            throw;
        }
        return length;
    }
    CopyOut(dst, der.data(), der.size(), __func__);
    unsigned char* advanced = dst + der.size();
    StoreGuest(output, advanced, __func__);
    return length;
}

int APS5_VABI X509_check_issued_nid_postfix(LibreSslX509* issuer, LibreSslX509* subject) {
    if (!issuer || !subject) return X509VErrSubjectIssuerMismatch;
    const LibreSslX509 issuerCopy = LoadGuest(issuer, __func__);
    const LibreSslX509 subjectCopy = LoadGuest(subject, __func__);
    if (!issuerCopy.certificateInfo || !subjectCopy.certificateInfo) return X509VErrSubjectIssuerMismatch;
    const auto issuerInfo = LoadGuest(static_cast<const LibreSslX509CertInfo*>(issuerCopy.certificateInfo), __func__);
    const auto subjectInfo = LoadGuest(static_cast<const LibreSslX509CertInfo*>(subjectCopy.certificateInfo), __func__);
    if (!SameName(static_cast<const LibreSslX509Name*>(issuerInfo.subject), static_cast<const LibreSslX509Name*>(subjectInfo.issuer)))
        return X509VErrSubjectIssuerMismatch;

    auto* akid = static_cast<AuthorityKeyId*>(X509_get_ext_d2i_nid_postfix(subject, NidAuthorityKeyIdentifier, nullptr, nullptr));
    if (akid) {
        int result = X509VOk;
        if (akid->keyid) {
            auto* skid = static_cast<Asn1String*>(X509_get_ext_d2i_nid_postfix(issuer, NidSubjectKeyIdentifier, nullptr, nullptr));
            if (skid && !SameAsn1String(akid->keyid, skid)) result = X509VErrAkidSkidMismatch;
            FreeAsn1String(skid);
        }
        if (result == X509VOk && akid->serial) {
            if (!SameAsn1String(akid->serial, static_cast<const Asn1String*>(issuerInfo.serialNumber)))
                result = X509VErrAkidIssuerSerialMismatch;
        }
        FreeAsn1String(akid->keyid);
        GENERAL_NAMES_free_nid_postfix(akid->issuer);
        FreeAsn1String(akid->serial);
        free_nid_postfix(akid);
        if (result != X509VOk) return result;
    }

    auto* ku = static_cast<Asn1String*>(X509_get_ext_d2i_nid_postfix(issuer, NidKeyUsage, nullptr, nullptr));
    if (ku) {
        const bool canSignCert = ku->length > 0 && ku->data && (ku->data[0] & 0x04) != 0;
        FreeAsn1String(ku);
        if (!canSignCert) return X509VErrKeyusageNoCertsign;
    }
    return X509VOk;
}

void* APS5_VABI X509_get_ext_d2i_nid_postfix(const LibreSslX509* certificate, int nid, int* critical, int* index) {
    int start = 0;
    if (index) {
        const int cur = LoadGuest(index, __func__);
        start = cur < 0 ? 0 : cur + 1;
    }
    int found = -1;
    const X509Extension* ext = FindExtension(certificate, nid, start, &found);
    if (!ext) {
        if (critical) StoreGuest(critical, -1, __func__);
        if (index) StoreGuest(index, -1, __func__);
        return nullptr;
    }
    if (index) StoreGuest(index, found, __func__);
    void* decoded = DecodeExtensionValue(nid, ext->value);
    if (critical) StoreGuest(critical, decoded ? (ext->critical > 0 ? 1 : 0) : -2, __func__);
    return decoded;
}

std::size_t LibreSslX509CopyDer_nid_no_patch(const LibreSslX509* certificate, unsigned char* out, std::size_t capacity) {
    if (!certificate) return 0;
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    auto it = certRegistry.find(certificate);
    if (it == certRegistry.end()) return 0;
    const auto& der = it->second.fullDer;
    if (out && capacity >= der.size() && !der.empty()) std::memcpy(out, der.data(), der.size());
    return der.size();
}

bool LibreSslX509IsSelfIssued_nid_no_patch(const LibreSslX509* certificate) {
    if (!certificate) return false;
    const LibreSslX509 certCopy = LoadGuest(certificate, __func__);
    if (!certCopy.certificateInfo) return false;
    const auto info = LoadGuest(static_cast<const LibreSslX509CertInfo*>(certCopy.certificateInfo), __func__);
    return SameName(static_cast<const LibreSslX509Name*>(info.subject), static_cast<const LibreSslX509Name*>(info.issuer));
}

bool LibreSslX509SubjectHash_nid_no_patch(const LibreSslX509* certificate, std::uint32_t* outHash) {
    if (!certificate || !outHash) return false;
    const LibreSslX509 certCopy = LoadGuest(certificate, __func__);
    if (!certCopy.certificateInfo) return false;
    const auto info = LoadGuest(static_cast<const LibreSslX509CertInfo*>(certCopy.certificateInfo), __func__);
    const auto* subject = static_cast<const LibreSslX509Name*>(info.subject);
    if (!subject) return false;
    const std::vector<unsigned char> canonical = CanonicalizeName(subject);
    *outHash = HashCanonicalNameBytes(canonical);
    return true;
}

bool LibreSslX509CrlIssuerHash_nid_no_patch(const LibreSslX509Crl* crl, std::uint32_t* outHash) {
    if (!crl || !outHash) return false;
    std::lock_guard<std::mutex> lock(x509RegistryMutex);
    const auto it = crlRegistry.find(crl);
    if (it == crlRegistry.end()) return false;
    *outHash = HashCanonicalNameBytes(it->second.issuerCanonical);
    return true;
}

std::size_t LibreSslPkeyCopyDer_nid_no_patch(const void* pkey, unsigned char* out, std::size_t capacity) {
    if (!pkey) return 0;
    const int keyType = EVP_PKEY_id_nid_postfix(pkey);
    if (keyType == NidRsaEncryption) {
        LibreSslRsa* rsa = EVP_PKEY_get1_RSA_nid_postfix(const_cast<void*>(pkey));
        if (!rsa) return 0;
        std::vector<unsigned char> seq;
        const unsigned char zeroByte = 0x00;
        AppendDerTlv(seq, 0x02, &zeroByte, 1);
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->n));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->e));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->d));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->p));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->q));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->dmp1));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->dmq1));
        AppendDerBignum(seq, static_cast<const Bignum*>(rsa->iqmp));
        RSA_free_nid_postfix(rsa);
        std::vector<unsigned char> der;
        AppendDerTlv(der, 0x30, seq.data(), seq.size());
        if (out && capacity >= der.size()) std::memcpy(out, der.data(), der.size());
        return der.size();
    }
    if (keyType == NidEcPublicKey) {
        EcKey* ec = EVP_PKEY_get1_EC_KEY_nid_postfix(const_cast<void*>(pkey));
        if (!ec) return 0;
        const std::size_t len = LibreSslEcPrivateKeyCopyDer_nid_no_patch(ec, out, capacity);
        EC_KEY_free_nid_postfix(ec);
        return len;
    }
    return 0;
}

bool LibreSslValidateX509AuxDer_nid_no_patch(const unsigned char* data, std::size_t length) {
    if (!data || length == 0) return false;
    const unsigned char* cursor = data;
    const unsigned char* const end = data + length;
    DerElement seqElem;
    if (!ReadDer(cursor, end, seqElem) || seqElem.tag != 0x30 || cursor != end) return false;
    const unsigned char* fCursor = seqElem.content;
    const unsigned char* const fEnd = seqElem.content + seqElem.contentLen;
    int stage = 0;
    while (fCursor < fEnd) {
        DerElement field;
        if (!ReadDer(fCursor, fEnd, field)) return false;
        if (field.tag == 0x30 && stage < 1) {
            const unsigned char* oCur = field.content;
            const unsigned char* const oEnd = field.content + field.contentLen;
            while (oCur < oEnd) {
                DerElement oid;
                if (!ReadDer(oCur, oEnd, oid) || oid.tag != 0x06) return false;
            }
            stage = 1;
        } else if (field.tag == 0xa0 && stage < 2) {
            const unsigned char* oCur = field.content;
            const unsigned char* const oEnd = field.content + field.contentLen;
            while (oCur < oEnd) {
                DerElement oid;
                if (!ReadDer(oCur, oEnd, oid) || oid.tag != 0x06) return false;
            }
            stage = 2;
        } else if (field.tag == 0x0c && stage < 3) {
            stage = 3;
        } else if (field.tag == 0x04 && stage < 4) {
            stage = 4;
        } else if (field.tag == 0xa1 && stage < 5) {
            const unsigned char* aCur = field.content;
            const unsigned char* const aEnd = field.content + field.contentLen;
            while (aCur < aEnd) {
                DerElement alg;
                if (!ReadDer(aCur, aEnd, alg) || alg.tag != 0x30) return false;
                const unsigned char* algCur = alg.content;
                const unsigned char* const algEnd = alg.content + alg.contentLen;
                DerElement oidElem;
                if (!ReadDer(algCur, algEnd, oidElem) || oidElem.tag != 0x06 || oidElem.contentLen == 0)
                    return false;
                if (algCur < algEnd) {
                    DerElement paramElem;
                    if (!ReadDer(algCur, algEnd, paramElem) || algCur != algEnd)
                        return false;
                }
            }
            stage = 5;
        } else {
            return false;
        }
    }
    return true;
}

int APS5_VABI X509_verify_cert_nid_postfix(LibreSslX509StoreContext* context) {
    if (!context) return -1;
    const LibreSslX509StoreContext ctxCopy = LoadGuest(context, __func__);
    auto* leaf = static_cast<LibreSslX509*>(ctxCopy.cert);
    if (!leaf) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, X509NoCertSet, __FILE__, __LINE__);
        return -1;
    }

    auto* ctxBytes = reinterpret_cast<unsigned char*>(context);
    const auto storeCtxField = [&](std::size_t offset, const auto& value) {
        CopyOut(ctxBytes + offset, &value, sizeof(value), __func__);
    };

    std::vector<unsigned char> leafDer;
    if (!GetCertDer(leaf, leafDer)) {
        storeCtxField(offsetof(LibreSslX509StoreContext, error), X509VErrUnableToGetIssuerCertLocally);
        storeCtxField(offsetof(LibreSslX509StoreContext, currentCert), static_cast<void*>(leaf));
        return 0;
    }

    mbedtls_x509_crt chain;
    mbedtls_x509_crt caChain;
    mbedtls_x509_crl crlChain;
    mbedtls_x509_crt_init(&chain);
    mbedtls_x509_crt_init(&caChain);
    mbedtls_x509_crl_init(&crlChain);

    const auto cleanup = [&]() {
        mbedtls_x509_crt_free(&chain);
        mbedtls_x509_crt_free(&caChain);
        mbedtls_x509_crl_free(&crlChain);
    };

    if (mbedtls_x509_crt_parse_der(&chain, leafDer.data(), leafDer.size()) != 0) {
        cleanup();
        storeCtxField(offsetof(LibreSslX509StoreContext, error), X509VErrCertSignatureFailure);
        storeCtxField(offsetof(LibreSslX509StoreContext, currentCert), static_cast<void*>(leaf));
        return 0;
    }

    std::unordered_map<std::string, LibreSslX509*> derToCert;
    derToCert.emplace(std::string(reinterpret_cast<const char*>(leafDer.data()), leafDer.size()), leaf);

    if (ctxCopy.untrusted) {
        const auto untrusted = LoadGuest(static_cast<const LibreSslStack*>(ctxCopy.untrusted), __func__);
        for (int i = 0; i < untrusted.num; ++i) {
            auto* extra = reinterpret_cast<LibreSslX509*>(LoadGuest(untrusted.data + i, __func__));
            if (!extra) continue;
            std::vector<unsigned char> extraDer;
            if (GetCertDer(extra, extraDer) && mbedtls_x509_crt_parse_der(&chain, extraDer.data(), extraDer.size()) == 0)
                derToCert.emplace(std::string(reinterpret_cast<const char*>(extraDer.data()), extraDer.size()), extra);
        }
    }

    bool hasCa = false;
    bool hasCrl = false;
    LibreSslX509VerifyParam* storeParamPtr = nullptr;
    if (ctxCopy.store) {
        const auto store = LoadGuest(static_cast<const LibreSslX509Store*>(ctxCopy.store), __func__);
        storeParamPtr = store.param;
        if (store.objects) {
            const auto objects = LoadGuest(static_cast<const LibreSslStack*>(store.objects), __func__);
            for (int i = 0; i < objects.num; ++i) {
                auto* objPtr = reinterpret_cast<LibreSslX509Object*>(LoadGuest(objects.data + i, __func__));
                if (!objPtr) continue;
                const LibreSslX509Object obj = LoadGuest(objPtr, __func__);
                if (obj.type == LibreSslX509LookupX509 && obj.data) {
                    auto* caCert = static_cast<LibreSslX509*>(obj.data);
                    std::vector<unsigned char> caDer;
                    if (GetCertDer(caCert, caDer) &&
                        mbedtls_x509_crt_parse_der(&caChain, caDer.data(), caDer.size()) == 0) {
                        hasCa = true;
                        derToCert.emplace(std::string(reinterpret_cast<const char*>(caDer.data()), caDer.size()), caCert);
                    }
                } else if (obj.type == LibreSslX509LookupCrl && obj.data) {
                    std::vector<unsigned char> crlDer;
                    if (GetCrlDer(static_cast<const LibreSslX509Crl*>(obj.data), crlDer) &&
                        mbedtls_x509_crl_parse_der(&crlChain, crlDer.data(), crlDer.size()) == 0) {
                        hasCrl = true;
                    }
                }
            }
        }
    }

    if (ctxCopy.crls) {
        const auto crls = LoadGuest(static_cast<const LibreSslStack*>(ctxCopy.crls), __func__);
        for (int i = 0; i < crls.num; ++i) {
            auto* crlPtr = reinterpret_cast<LibreSslX509Crl*>(LoadGuest(crls.data + i, __func__));
            std::vector<unsigned char> crlDer;
            if (crlPtr && GetCrlDer(crlPtr, crlDer) &&
                mbedtls_x509_crl_parse_der(&crlChain, crlDer.data(), crlDer.size()) == 0) {
                hasCrl = true;
            }
        }
    }

    std::uint64_t verifyParamFlags = 0;
    std::uint32_t hostFlags = 0;
    std::string expectedHost;
    std::vector<unsigned char> expectedIp;
    bool hasPolicies = false;
    const auto* effectiveParamPtr = ctxCopy.param
        ? static_cast<const LibreSslX509VerifyParam*>(ctxCopy.param)
        : static_cast<const LibreSslX509VerifyParam*>(storeParamPtr);
    if (effectiveParamPtr) {
        const auto param = LoadGuest(effectiveParamPtr, __func__);
        verifyParamFlags = param.flags;
        if (param.policies) {
            const auto policies = LoadGuest(static_cast<const LibreSslStack*>(param.policies), __func__);
            hasPolicies = policies.num > 0;
        }
        if (param.id) {
            const auto id = LoadGuest(param.id, __func__);
            hostFlags = id.hostFlags;
            if (id.hosts) {
                const auto hosts = LoadGuest(static_cast<const LibreSslStack*>(id.hosts), __func__);
                if (hosts.num > 0 && hosts.data) {
                    const char* hostPtr = LoadGuest(hosts.data, __func__);
                    if (hostPtr) expectedHost = ReadGuestCString(hostPtr, __func__);
                }
            }
            if (id.ip && id.ipLength > 0 && id.ipLength <= 64) {
                expectedIp.resize(static_cast<std::size_t>(id.ipLength));
                CopyIn(expectedIp.data(), id.ip, expectedIp.size(), __func__);
            }
        }
    }

    constexpr std::uint64_t X509VFlagPolicyMask = 0x80 | 0x100 | 0x200 | 0x400 | 0x800;
    if ((verifyParamFlags & X509VFlagPolicyMask) != 0 || hasPolicies) {
        cleanup();
        NotImplemented_nid_no_patch(__func__);
    }

    const bool checkCrl = (verifyParamFlags & X509VFlagCrlCheck) != 0;
    const bool checkCrlAll = (verifyParamFlags & X509VFlagCrlCheckAll) != 0;

    struct SelectedEntry {
        int depth;
        LibreSslX509* cert;
        std::uint32_t flags;
        bool selfSigned;
        bool hasCrl;
    };
    struct VerifyCapture {
        const std::unordered_map<std::string, LibreSslX509*>* derMap;
        const mbedtls_x509_crt* trustCa;
        const mbedtls_x509_crl* crls;
        bool hasCrl;
        bool checkCrl;
        std::vector<SelectedEntry> entries;
    } capture{&derToCert, hasCa ? &caChain : nullptr, hasCrl ? &crlChain : nullptr, hasCrl, checkCrl, {}};

    const auto mbedVerifyCb = [](void* data, mbedtls_x509_crt* crt, int depth, std::uint32_t* flags) -> int {
        auto* state = static_cast<VerifyCapture*>(data);
        LibreSslX509* matched = nullptr;
        if (crt && crt->raw.p && crt->raw.len > 0) {
            const std::string key(reinterpret_cast<const char*>(crt->raw.p), crt->raw.len);
            auto it = state->derMap->find(key);
            if (it != state->derMap->end()) matched = it->second;
        }
        const bool selfSigned = crt && MbedtlsNameEquals(&crt->issuer, &crt->subject);
        std::uint32_t entryFlags = flags ? *flags : 0u;
        bool applicableCrl = false;
        if (state->checkCrl && depth == 0 && IsLocallyTrustedLeaf(crt, state->trustCa)) {
            if (state->hasCrl) applicableCrl = CheckDirectTrustedLeafCrl(crt, state->crls, entryFlags);
        } else {
            applicableCrl = state->hasCrl && HasApplicableCrl(crt, state->crls);
        }
        state->entries.push_back({depth, matched, entryFlags, selfSigned, applicableCrl});
        return 0;
    };

    std::uint32_t verifyFlags = 0;
    const int verifyResult = mbedtls_x509_crt_verify_with_profile(
        &chain, hasCa ? &caChain : nullptr, (checkCrl && hasCrl) ? &crlChain : nullptr,
        &mbedtls_x509_crt_profile_default, nullptr,
        &verifyFlags, mbedVerifyCb, &capture);
    cleanup();

    const bool fatalVerifyError = (verifyResult != 0 && verifyResult != MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    if (capture.entries.empty()) {
        const bool selfSigned = X509_check_issued_nid_postfix(leaf, leaf) == X509VOk;
        const std::uint32_t usableFlags = (!fatalVerifyError && verifyFlags != 0xffffffffu) ? verifyFlags : 0u;
        const std::uint32_t fallbackFlags = (verifyResult == 0) ? usableFlags : (usableFlags ? usableFlags : MBEDTLS_X509_BADCERT_NOT_TRUSTED);
        capture.entries.push_back({0, leaf, fallbackFlags, selfSigned, false});
    }

    std::vector<SelectedEntry> pathOrder = capture.entries;
    std::sort(pathOrder.begin(), pathOrder.end(), [](const SelectedEntry& a, const SelectedEntry& b) {
        return a.depth < b.depth;
    });

    LibreSslStack* resultChain = AllocStack(static_cast<int>(pathOrder.size()) + 1);
    if (!resultChain) {
        storeCtxField(offsetof(LibreSslX509StoreContext, error), 17);
        return 0;
    }
    for (const SelectedEntry& entry : pathOrder) {
        if (!entry.cert) continue;
        if (!PushStack(resultChain, entry.cert)) {
            sk_pop_free_nid_postfix(resultChain, reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
            storeCtxField(offsetof(LibreSslX509StoreContext, error), 17);
            return 0;
        }
        LibreSslX509UpRef_nid_no_patch(entry.cert);
    }
    if (ctxCopy.chain) {
        auto* prevChain = static_cast<LibreSslStack*>(ctxCopy.chain);
        sk_pop_free_nid_postfix(prevChain, reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
    }
    storeCtxField(offsetof(LibreSslX509StoreContext, chain), static_cast<void*>(resultChain));

    using VerifyCb = int (APS5_VABI*)(int, LibreSslX509StoreContext*);
    auto verifyCb = reinterpret_cast<VerifyCb>(ctxCopy.callbacks[2]);

    for (auto it = pathOrder.rbegin(); it != pathOrder.rend(); ++it) {
        const SelectedEntry& entry = *it;
        std::uint32_t effectiveFlags = entry.flags;
        if (fatalVerifyError && effectiveFlags == 0xffffffffu)
            effectiveFlags = MBEDTLS_X509_BADCERT_NOT_TRUSTED;
        if (!checkCrlAll && entry.depth > 0) {
            effectiveFlags &= ~static_cast<std::uint32_t>(
                MBEDTLS_X509_BADCERT_REVOKED |
                MBEDTLS_X509_BADCRL_EXPIRED |
                MBEDTLS_X509_BADCRL_FUTURE |
                MBEDTLS_X509_BADCRL_NOT_TRUSTED |
                MBEDTLS_X509_BADCRL_BAD_MD |
                MBEDTLS_X509_BADCRL_BAD_PK |
                MBEDTLS_X509_BADCRL_BAD_KEY);
        }
        int certError = MapMbedtlsVerifyFlags(effectiveFlags, entry.selfSigned, entry.depth);
        const bool isTerminalRoot = (it == pathOrder.rbegin() && entry.selfSigned && entry.depth > 0);
        if (certError == X509VOk && checkCrl && (entry.depth == 0 || (checkCrlAll && !isTerminalRoot)) && !entry.hasCrl)
            certError = X509VErrUnableToGetCrl;
        if (entry.depth == 0 && certError == X509VOk && !expectedHost.empty()) {
            if (!CheckLeafHostname(leaf, expectedHost, hostFlags))
                certError = X509VErrHostnameMismatch;
        }
        if (entry.depth == 0 && certError == X509VOk && !expectedIp.empty()) {
            if (!CheckLeafIpSan(leaf, expectedIp.data(), expectedIp.size()))
                certError = X509VErrIpAddressMismatch;
        }
        int certOk = (certError == X509VOk) ? 1 : 0;
        storeCtxField(offsetof(LibreSslX509StoreContext, error), certError);
        storeCtxField(offsetof(LibreSslX509StoreContext, errorDepth), entry.depth);
        storeCtxField(offsetof(LibreSslX509StoreContext, currentCert), static_cast<void*>(entry.cert ? entry.cert : leaf));
        if (verifyCb) {
            certOk = verifyCb(certOk, context);
            if (!certOk) return 0;
        } else if (!certOk) {
            return 0;
        }
    }
    return 1;
}

void APS5_VABI X509_INFO_free_nid_postfix(LibreSslX509Info* info) {
    if (!info) return;
    const LibreSslX509Info copy = LoadGuest(info, __func__);
    auto* refPtr = reinterpret_cast<std::int32_t*>(reinterpret_cast<unsigned char*>(info) + offsetof(LibreSslX509Info, references));
    if (AdjustRef(refPtr, -1, __func__) - 1 > 0) return;
    if (copy.x509) X509_free_nid_postfix(copy.x509);
    if (copy.crl) LibreSslX509CrlFree_nid_no_patch(static_cast<LibreSslX509Crl*>(copy.crl));
    if (copy.xPkey) {
        auto* xp = static_cast<LibreSslX509Pkey*>(copy.xPkey);
        const LibreSslX509Pkey xpCopy = LoadGuest(xp, __func__);
        auto* xpRef = reinterpret_cast<std::int32_t*>(reinterpret_cast<unsigned char*>(xp) + offsetof(LibreSslX509Pkey, references));
        if (AdjustRef(xpRef, -1, __func__) - 1 <= 0) {
            if (xpCopy.decPkey) EVP_PKEY_free_nid_postfix(xpCopy.decPkey);
            if (xpCopy.encAlgor) FreeAlgor(static_cast<X509Algor*>(xpCopy.encAlgor));
            if (xpCopy.encPkey) FreeAsn1String(xpCopy.encPkey);
            if (xpCopy.keyFree && xpCopy.keyData) free_nid_postfix(xpCopy.keyData);
            free_nid_postfix(xp);
        }
    }
    if (copy.encData) free_nid_postfix(copy.encData);
    free_nid_postfix(info);
}

int APS5_VABI X509_load_crl_file_nid_postfix(LibreSslX509Lookup* context, const char* file, int type) {
    if (!file) return 1;
    if (!context) return 0;
    const LibreSslX509Lookup lookup = LoadGuest(context, __func__);
    if (!lookup.storeContext) return 0;
    if (type != X509FiletypePem && type != X509FiletypeAsn1) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, X509BadFiletype, __FILE__, __LINE__);
        return 0;
    }
    LibreSsl::Bio* bio = BIO_new_nid_postfix(BIO_s_file_nid_postfix());
    if (!bio) return 0;
    struct BioGuard {
        LibreSsl::Bio* ptr;
        ~BioGuard() { BIO_free_nid_postfix(ptr); }
    } guard{bio};
    if (BIO_ctrl_nid_postfix(bio, BioControlSetFilename, BioClose | BioFileRead, const_cast<char*>(file)) <= 0)
        return 0;

    int count = 0;
    if (type == X509FiletypePem) {
        std::string content;
        if (!ReadAllBioContent(bio, content, __func__)) return 0;
        constexpr const char* BeginCrl = "-----BEGIN X509 CRL-----";
        constexpr const char* EndCrl = "-----END X509 CRL-----";
        const std::size_t beginLen = std::strlen(BeginCrl);
        const std::size_t endLen = std::strlen(EndCrl);
        std::size_t pos = 0;
        while (pos < content.size()) {
            const std::size_t beginPos = content.find(BeginCrl, pos);
            if (beginPos == std::string::npos) break;
            const std::size_t endPos = content.find(EndCrl, beginPos + beginLen);
            if (endPos == std::string::npos) {
                LibreSslPutError_nid_no_patch(PemLibrary, AnyFunction, PemBadEndLine, __FILE__, __LINE__);
                return 0;
            }
            const std::string block = content.substr(beginPos, (endPos + endLen) - beginPos) + "\n";
            pos = endPos + endLen;
            struct MemBioGuard {
                LibreSsl::Bio* ptr = nullptr;
                ~MemBioGuard() {
                    if (ptr) BIO_free_nid_postfix(ptr);
                }
            } memGuard{BIO_new_mem_buf_nid_postfix(block.data(), static_cast<int>(block.size()))};
            if (!memGuard.ptr) return 0;
            LibreSsl::PemBuffers record;
            long decodedLen = 0;
            if (!LibreSsl::ReadPemBytes(memGuard.ptr, "X509 CRL", record, decodedLen, __func__) || decodedLen <= 0)
                return 0;
            const auto* rawData = reinterpret_cast<const unsigned char*>(record.data->data);
            LibreSslX509Crl* crl = LibreSslD2iX509Crl_nid_no_patch(rawData, static_cast<std::size_t>(decodedLen));
            if (!crl) return 0;
            const int added = X509_STORE_add_crl_nid_postfix(lookup.storeContext, crl);
            LibreSslX509CrlFree_nid_no_patch(crl);
            if (!added) return 0;
            ++count;
        }
    } else {
        std::string content;
        if (!ReadAllBioContent(bio, content, __func__)) return 0;
        LibreSslX509Crl* crl = LibreSslD2iX509Crl_nid_no_patch(
            reinterpret_cast<const unsigned char*>(content.data()), content.size());
        if (crl) {
            if (X509_STORE_add_crl_nid_postfix(lookup.storeContext, crl)) count = 1;
            LibreSslX509CrlFree_nid_no_patch(crl);
        }
    }
    return count;
}

int APS5_VABI PEM_write_bio_X509_nid_postfix(LibreSsl::Bio* bio, LibreSslX509* certificate) {
    if (!bio || !certificate) return 0;
    std::vector<unsigned char> der;
    if (!GetCertDer(certificate, der)) return 0;
    std::string pem = "-----BEGIN CERTIFICATE-----\n";
    pem += Base64Encode(der.data(), der.size());
    pem += "-----END CERTIFICATE-----\n";
    const int written = LibreSslBioWrite_nid_no_patch(bio, pem.data(), static_cast<int>(pem.size()));
    return written == static_cast<int>(pem.size()) ? 1 : 0;
}

LibreSslStack* APS5_VABI PEM_X509_INFO_read_bio_nid_postfix(LibreSsl::Bio* bio, LibreSslStack* stack,
                                                             LibreSslPemPasswordCallback callback, void* userData) {
    static_cast<void>(callback);
    static_cast<void>(userData);
    if (!bio) return nullptr;
    LibreSslStack* target = stack ? stack : AllocStack();
    if (!target) return nullptr;

    struct StackGuard {
        LibreSslStack* ptr;
        bool owned;
        ~StackGuard() {
            if (owned && ptr) sk_pop_free_nid_postfix(ptr, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
        }
    } stackGuard{target, stack == nullptr};

    std::string content;
    if (!ReadAllBioContent(bio, content, __func__)) return nullptr;

    struct InfoGuard {
        LibreSslX509Info* ptr = nullptr;
        ~InfoGuard() {
            if (ptr) X509_INFO_free_nid_postfix(ptr);
        }
    } currentInfo;

    const auto flushInfo = [&]() -> bool {
        if (!currentInfo.ptr) return true;
        if (!PushStack(target, currentInfo.ptr)) return false;
        currentInfo.ptr = nullptr;
        return true;
    };

    const auto ensureInfo = [&](bool occupied) -> LibreSslX509Info* {
        if (currentInfo.ptr && occupied && !flushInfo()) return nullptr;
        if (!currentInfo.ptr) {
            currentInfo.ptr = static_cast<LibreSslX509Info*>(calloc_nid_postfix(1, sizeof(LibreSslX509Info)));
            if (!currentInfo.ptr) return nullptr;
            currentInfo.ptr->references = 1;
        }
        return currentInfo.ptr;
    };

    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t beginPos = content.find("-----BEGIN ", pos);
        if (beginPos == std::string::npos) break;
        const std::size_t headerEnd = content.find("-----", beginPos + 11);
        if (headerEnd == std::string::npos) {
            LibreSslPutError_nid_no_patch(PemLibrary, AnyFunction, PemBadEndLine, __FILE__, __LINE__);
            return nullptr;
        }
        const std::string label = content.substr(beginPos + 11, headerEnd - (beginPos + 11));
        const std::string endMarker = "-----END " + label + "-----";
        const std::size_t endPos = content.find(endMarker, headerEnd + 5);
        if (endPos == std::string::npos) {
            LibreSslPutError_nid_no_patch(PemLibrary, AnyFunction, PemBadEndLine, __FILE__, __LINE__);
            return nullptr;
        }

        const std::string block = content.substr(beginPos, (endPos + endMarker.size()) - beginPos) + "\n";
        pos = endPos + endMarker.size();

        const bool isCert = (label == "CERTIFICATE" || label == "X509 CERTIFICATE" || label == "TRUSTED CERTIFICATE");
        const bool isCrl = (label == "X509 CRL");
        const bool isKey = (label == "RSA PRIVATE KEY" || label == "EC PRIVATE KEY" || label == "PRIVATE KEY");
        const bool isUnsupportedKey = (label == "DSA PRIVATE KEY" || label == "ENCRYPTED PRIVATE KEY");
        if (isUnsupportedKey) NotImplemented_nid_no_patch(__func__);
        if (!isCert && !isCrl && !isKey) continue;

        struct BioGuard {
            LibreSsl::Bio* ptr = nullptr;
            ~BioGuard() {
                if (ptr) BIO_free_nid_postfix(ptr);
            }
        } memGuard{BIO_new_mem_buf_nid_postfix(block.data(), static_cast<int>(block.size()))};
        if (!memGuard.ptr) return nullptr;
        LibreSsl::PemBuffers record;
        long decodedLen = 0;
        const bool ok = LibreSsl::ReadPemBytes(memGuard.ptr, label.c_str(), record, decodedLen, __func__);
        if (!ok || decodedLen <= 0) return nullptr;
        const auto* rawData = reinterpret_cast<const unsigned char*>(record.data->data);
        if (isCert) {
            LibreSslX509Info* info = ensureInfo(currentInfo.ptr && currentInfo.ptr->x509 != nullptr);
            if (!info) return nullptr;
            const unsigned char* p = rawData;
            info->x509 = d2i_X509_nid_postfix(nullptr, &p, decodedLen);
            if (!info->x509) return nullptr;
            if (label == "TRUSTED CERTIFICATE") {
                const std::size_t consumed = static_cast<std::size_t>(p - rawData);
                const std::size_t total = static_cast<std::size_t>(decodedLen);
                if (consumed < total) {
                    const bool validAux = LibreSslValidateX509AuxDer_nid_no_patch(p, total - consumed);
                    if (!validAux) {
                        LibreSslPutError_nid_no_patch(PemLibrary, AnyFunction, Asn1Library, __FILE__, __LINE__);
                        return nullptr;
                    }
                    NotImplemented_nid_no_patch(__func__);
                }
            }
        } else if (isCrl) {
            LibreSslX509Info* info = ensureInfo(currentInfo.ptr && currentInfo.ptr->crl != nullptr);
            if (!info) return nullptr;
            info->crl = LibreSslD2iX509Crl_nid_no_patch(rawData, static_cast<std::size_t>(decodedLen));
            if (!info->crl) return nullptr;
        } else {
            LibreSslX509Info* info = ensureInfo(currentInfo.ptr && currentInfo.ptr->xPkey != nullptr);
            if (!info) return nullptr;
            void* pkey = DecodePemPrivateKeyToEvpPkey(label, rawData, decodedLen, __func__);
            if (!pkey) return nullptr;
            auto* xp = static_cast<LibreSslX509Pkey*>(calloc_nid_postfix(1, sizeof(LibreSslX509Pkey)));
            if (!xp) {
                EVP_PKEY_free_nid_postfix(pkey);
                return nullptr;
            }
            xp->decPkey = pkey;
            xp->references = 1;
            info->xPkey = xp;
        }
    }

    if (!flushInfo()) return nullptr;
    if (ERR_peek_error_nid_postfix() == ((static_cast<std::uint64_t>(PemLibrary) << 24) | (static_cast<std::uint64_t>(AnyFunction) << 12) | PemNoStartLine))
        ERR_clear_error_nid_postfix();
    stackGuard.owned = false;
    return target;
}

}
