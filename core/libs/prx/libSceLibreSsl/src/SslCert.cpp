#include "prx/libSceLibreSsl/include/Api.hpp"
#include "prx/libSceLibreSsl/include/Bio.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libSceLibreSsl/include/X509Internal.hpp"
#include "prx/libSceLibreSsl/src/PemReadBio.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestDirectory.hpp"
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int ErrLibEvp = 6;
constexpr int ErrLibPem = 9;
constexpr int ErrLibX509 = 11;
constexpr int ErrLibAsn1 = 13;
constexpr int ErrLibSsl = 20;
constexpr int ErrFunctionNone = 0xfff;
constexpr int ErrReasonSystem = 2;
constexpr int ErrReasonBuffer = 7;
constexpr int ErrReasonAsn1 = 13;
constexpr int ErrReasonPem = 9;
constexpr int ErrReasonX509 = 11;
constexpr int ErrMallocFailure = 65;
constexpr int ErrPassedNullParameter = 67;
constexpr int ErrBadSslFiletype = 124;
constexpr int ErrNoCertificateAssigned = 177;
constexpr int ErrNoPrivateKeyAssigned = 190;
constexpr int ErrUnknownCertificateType = 247;
constexpr int ErrUnknownKeyType = 163;
constexpr int ErrUnsupportedAlgorithm = 156;
constexpr int ErrKeyValuesMismatch = 116;
constexpr int Asn1BadObjectHeader = 102;
constexpr int Asn1HeaderTooLong = 123;
constexpr int Asn1NestedError = 58;
constexpr int Asn1SequenceNotConstructed = 149;
constexpr int Asn1TooLong = 155;
constexpr int Asn1WrongTag = 168;
constexpr int PemNoStartLine = 108;
constexpr int SslFileTypePem = 1;
constexpr int SslFileTypeAsn1 = 2;
constexpr int BioControlSetFilename = 108;
constexpr int BioClose = 0x01;
constexpr int BioFileRead = 0x02;
constexpr int PkeyRsa = 6;
constexpr int PkeyEc = 408;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

void CopyIn(void* dst, const void* src, std::size_t size, const char* function) {
    if (size == 0) return;
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(dst, src, size))
        throw std::runtime_error(std::string(function) + ": unreadable guest memory");
}

void CopyOut(void* dst, const void* src, std::size_t size, const char* function) {
    if (size == 0) return;
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(dst, src, size))
        throw std::runtime_error(std::string(function) + ": unwritable guest memory");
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

unsigned char ReadGuestByte(const unsigned char* data, std::size_t offset, const char* function) {
    unsigned char byte = 0;
    CopyIn(&byte, data + offset, sizeof(byte), function);
    return byte;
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

void PutSslError(int reason) {
    LibreSslPutError_nid_no_patch(ErrLibSsl, ErrFunctionNone, reason, __FILE__, __LINE__);
}

void PutAsn1Error(int reason) {
    LibreSslPutError_nid_no_patch(ErrLibAsn1, ErrFunctionNone, reason, __FILE__, __LINE__);
}

bool ValidateX509OuterSequenceHeader(const unsigned char* data, int length, const char* function) {
    if (length == 0) {
        PutAsn1Error(Asn1HeaderTooLong);
        PutAsn1Error(Asn1BadObjectHeader);
        PutAsn1Error(Asn1NestedError);
        return false;
    }
    std::size_t cursor = 0;
    const std::size_t available = static_cast<std::size_t>(length);
    const unsigned char first = ReadGuestByte(data, cursor++, function);
    const bool constructed = (first & 0x20) != 0;
    const int objectClass = first & 0xc0;
    int tag = first & 0x1f;
    if (tag == 0x1f) {
        if (cursor == available) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
        std::uint64_t highTag = 0;
        unsigned char byte = ReadGuestByte(data, cursor++, function);
        while ((byte & 0x80) != 0) {
            highTag = (highTag << 7) | (byte & 0x7f);
            if (cursor == available || highTag > (static_cast<std::uint64_t>(INT_MAX) >> 7)) {
                PutAsn1Error(Asn1HeaderTooLong);
                PutAsn1Error(Asn1BadObjectHeader);
                PutAsn1Error(Asn1NestedError);
                return false;
            }
            byte = ReadGuestByte(data, cursor++, function);
        }
        highTag = (highTag << 7) | (byte & 0x7f);
        if (highTag > static_cast<std::uint64_t>(INT_MAX)) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
        tag = static_cast<int>(highTag);
    }
    if (cursor == available) {
        PutAsn1Error(Asn1HeaderTooLong);
        PutAsn1Error(Asn1BadObjectHeader);
        PutAsn1Error(Asn1NestedError);
        return false;
    }
    const unsigned char firstLength = ReadGuestByte(data, cursor++, function);
    bool indefinite = false;
    std::uint64_t contentLength = 0;
    if (firstLength == 0x80) {
        indefinite = true;
        if (!constructed) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
    } else if ((firstLength & 0x80) == 0) {
        contentLength = firstLength;
    } else {
        std::size_t lengthBytes = firstLength & 0x7f;
        if (lengthBytes > available - cursor) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
        while (lengthBytes != 0 && ReadGuestByte(data, cursor, function) == 0) {
            ++cursor;
            --lengthBytes;
        }
        if (lengthBytes > sizeof(std::int64_t)) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
        for (std::size_t index = 0; index < lengthBytes; ++index)
            contentLength = (contentLength << 8) | ReadGuestByte(data, cursor++, function);
        if (contentLength > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            PutAsn1Error(Asn1HeaderTooLong);
            PutAsn1Error(Asn1BadObjectHeader);
            PutAsn1Error(Asn1NestedError);
            return false;
        }
    }
    if (!indefinite && contentLength > available - cursor) {
        PutAsn1Error(Asn1TooLong);
        PutAsn1Error(Asn1BadObjectHeader);
        PutAsn1Error(Asn1NestedError);
        return false;
    }
    if (objectClass != 0 || tag != 16) {
        PutAsn1Error(Asn1WrongTag);
        PutAsn1Error(Asn1NestedError);
        return false;
    }
    if (!constructed) {
        PutAsn1Error(Asn1SequenceNotConstructed);
        return false;
    }
    return true;
}

int SetCertOnCertStruct(LibreSslCert* cert, LibreSslX509* x509, const char* function) {
    if (!x509) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    if (!cert) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    const int slot = LibreSslCertSlotForX509_nid_no_patch(x509);
    if (slot < 0 || slot >= 7) {
        PutSslError(ErrUnknownCertificateType);
        return 0;
    }
    LibreSslCert copy = LoadGuest(cert, function);
    LibreSslX509UpRef_nid_no_patch(x509);
    if (copy.keys[slot].x509) X509_free_nid_postfix(static_cast<LibreSslX509*>(copy.keys[slot].x509));
    copy.keys[slot].x509 = x509;
    copy.key = &cert->keys[slot];
    StoreGuest(&cert->keys[slot].x509, static_cast<void*>(x509), function);
    StoreGuest(&cert->key, &cert->keys[slot], function);
    return 1;
}

int SetPrivateKeyOnCertStruct(LibreSslCert* cert, void* pkey, const char* function) {
    if (!pkey) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    if (!cert) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    const int slot = LibreSslCertSlotForPkey_nid_no_patch(pkey);
    if (slot < 0 || slot >= 7) {
        PutSslError(ErrUnknownCertificateType);
        return 0;
    }
    LibreSslCert copy = LoadGuest(cert, function);
    if (copy.keys[slot].x509) {
        if (!LibreSslX509CheckPrivateKey_nid_no_patch(static_cast<const LibreSslX509*>(copy.keys[slot].x509), pkey)) {
            void* const nullCert = nullptr;
            StoreGuest(&cert->keys[slot].x509, nullCert, function);
            X509_free_nid_postfix(static_cast<LibreSslX509*>(copy.keys[slot].x509));
            LibreSslPutError_nid_no_patch(ErrLibX509, ErrFunctionNone, ErrKeyValuesMismatch, __FILE__, __LINE__);
            return 0;
        }
    }
    LibreSslPkeyUpRef_nid_no_patch(pkey);
    if (copy.keys[slot].privatekey) EVP_PKEY_free_nid_postfix(copy.keys[slot].privatekey);
    copy.keys[slot].privatekey = pkey;
    copy.key = &cert->keys[slot];
    StoreGuest(&cert->keys[slot].privatekey, pkey, function);
    StoreGuest(&cert->key, &cert->keys[slot], function);
    return 1;
}

int CheckPrivateKeyOnCertStruct(const LibreSslCert* cert, const char* function) {
    if (!cert) {
        PutSslError(ErrNoCertificateAssigned);
        return 0;
    }
    const LibreSslCert copy = LoadGuest(cert, function);
    if (!copy.key) {
        PutSslError(ErrNoCertificateAssigned);
        return 0;
    }
    const LibreSslCertKey key = LoadGuest(copy.key, function);
    if (!key.x509) {
        PutSslError(ErrNoCertificateAssigned);
        return 0;
    }
    if (!key.privatekey) {
        PutSslError(ErrNoPrivateKeyAssigned);
        return 0;
    }
    if (!LibreSslX509CheckPrivateKey_nid_no_patch(static_cast<const LibreSslX509*>(key.x509), key.privatekey)) {
        LibreSslPutError_nid_no_patch(ErrLibX509, ErrFunctionNone, ErrKeyValuesMismatch, __FILE__, __LINE__);
        return 0;
    }
    return 1;
}

void* DecodePrivateKeyDer(int type, const unsigned char* data, std::int64_t length, const char* function) {
    if (type == 0) {
        void* const pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey) {
            LibreSslPutError_nid_no_patch(ErrLibEvp, ErrFunctionNone, ErrMallocFailure);
            LibreSslPutError_nid_no_patch(ErrLibAsn1, ErrFunctionNone, ErrLibEvp);
            PutSslError(ErrReasonAsn1);
            return nullptr;
        }
        LibreSslPutError_nid_no_patch(ErrLibEvp, ErrFunctionNone, ErrUnsupportedAlgorithm);
        LibreSslPutError_nid_no_patch(ErrLibAsn1, ErrFunctionNone, ErrUnknownKeyType);
        EVP_PKEY_free_nid_postfix(pkey);
        PutSslError(ErrReasonAsn1);
        return nullptr;
    }
    if (length <= 0 || !data) {
        PutSslError(ErrReasonAsn1);
        return nullptr;
    }
    std::vector<unsigned char> buf(static_cast<std::size_t>(length));
    CopyIn(buf.data(), data, buf.size(), function);

    if (type == PkeyRsa) {
        const unsigned char* p = buf.data();
        LibreSslRsa* rsa = LibreSsl::DecodeRsaPrivateKey(&p, static_cast<long>(buf.size()), function);
        if (!rsa) {
            LibreSsl::Pkcs8Key info;
            p = buf.data();
            if (LibreSsl::DecodePkcs8(&p, static_cast<long>(buf.size()), info, function) &&
                (info.algorithm == PkeyRsa || info.algorithm == 19)) {
                const unsigned char* inner = info.key;
                rsa = LibreSsl::DecodeRsaPrivateKey(&inner, info.keyLength, function);
            }
        }
        if (!rsa) {
            PutSslError(ErrReasonAsn1);
            return nullptr;
        }
        void* pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !EVP_PKEY_set1_RSA_nid_postfix(pkey, rsa)) {
            RSA_free_nid_postfix(rsa);
            EVP_PKEY_free_nid_postfix(pkey);
            PutSslError(ErrMallocFailure);
            return nullptr;
        }
        RSA_free_nid_postfix(rsa);
        return pkey;
    }

    if (type == PkeyEc) {
        EcKey* ec = LibreSslDecodeEcPrivateKeyDer_nid_no_patch(buf.data(), buf.size());
        if (!ec) {
            PutSslError(ErrReasonAsn1);
            return nullptr;
        }
        void* pkey = EVP_PKEY_new_nid_postfix();
        if (!pkey || !LibreSslPkeySet1EcKey_nid_no_patch(pkey, ec)) {
            EC_KEY_free_nid_postfix(ec);
            EVP_PKEY_free_nid_postfix(pkey);
            PutSslError(ErrMallocFailure);
            return nullptr;
        }
        EC_KEY_free_nid_postfix(ec);
        return pkey;
    }

    LibreSslPutError_nid_no_patch(ErrLibEvp, ErrFunctionNone, ErrUnsupportedAlgorithm);
    LibreSslPutError_nid_no_patch(ErrLibAsn1, ErrFunctionNone, ErrUnknownKeyType);
    PutSslError(ErrReasonAsn1);
    return nullptr;
}

bool ReadAllBio(LibreSsl::Bio* bio, std::vector<unsigned char>& out, const char* caller) {
    constexpr int BioFlagsShouldRetry = 0x08;
    out.clear();
    if (!bio) return false;
    char chunk[4096];
    for (;;) {
        const LibreSsl::Bio bioCopy = LoadGuest(bio, caller);
        if (!bioCopy.method) return false;
        const LibreSsl::BioMethod methodCopy = LoadGuest(bioCopy.method, caller);
        if (!methodCopy.read) return false;
        const int got = methodCopy.read(bio, chunk, sizeof(chunk));
        if (got > 0) {
            out.insert(out.end(), reinterpret_cast<unsigned char*>(chunk), reinterpret_cast<unsigned char*>(chunk) + got);
            continue;
        }
        if (got == 0) return true;
        const LibreSsl::Bio afterRead = LoadGuest(bio, caller);
        if ((afterRead.flags & BioFlagsShouldRetry) != 0) return true;
        return false;
    }
}

struct StagedVerifyItems {
    std::vector<LibreSslX509*> certs;
    std::vector<LibreSslX509Crl*> crls;
    ~StagedVerifyItems() {
        for (LibreSslX509* cert : certs) X509_free_nid_postfix(cert);
        for (LibreSslX509Crl* crl : crls) LibreSslX509CrlFree_nid_no_patch(crl);
    }
};

int StageInfos(LibreSslStack* infos, StagedVerifyItems& staged, bool filterHash, bool isCrlEntry, std::uint32_t expectedHash) {
    if (!infos) return 0;
    int parsed = 0;
    for (int i = 0; i < infos->num; ++i) {
        auto* info = reinterpret_cast<LibreSslX509Info*>(infos->data[i]);
        if (!info) continue;
        if (info->x509) {
            ++parsed;
            bool accept = !filterHash;
            if (filterHash && !isCrlEntry) {
                std::uint32_t hash = 0;
                accept = LibreSslX509SubjectHash_nid_no_patch(info->x509, &hash) && hash == expectedHash;
            }
            if (accept) {
                staged.certs.push_back(info->x509);
                info->x509 = nullptr;
            }
        }
        if (info->crl) {
            ++parsed;
            bool accept = !filterHash;
            if (filterHash && isCrlEntry) {
                std::uint32_t hash = 0;
                accept = LibreSslX509CrlIssuerHash_nid_no_patch(static_cast<const LibreSslX509Crl*>(info->crl), &hash) &&
                         hash == expectedHash;
            }
            if (accept) {
                staged.crls.push_back(static_cast<LibreSslX509Crl*>(info->crl));
                info->crl = nullptr;
            }
        }
    }
    return parsed;
}

bool StageVerifyFile(const char* file, StagedVerifyItems& staged, bool filterHash, bool isCrlEntry, std::uint32_t expectedHash) {
    LibreSsl::Bio* bio = BIO_new_nid_postfix(BIO_s_file_nid_postfix());
    if (!bio) return false;
    struct BioGuard {
        LibreSsl::Bio* ptr;
        ~BioGuard() { BIO_free_nid_postfix(ptr); }
    } guard{bio};
    if (BIO_ctrl_nid_postfix(bio, BioControlSetFilename, BioClose | BioFileRead, const_cast<char*>(file)) <= 0)
        return false;
    LibreSslStack* infos = PEM_X509_INFO_read_bio_nid_postfix(bio, nullptr, nullptr, nullptr);
    if (!infos) return false;
    const int parsed = StageInfos(infos, staged, filterHash, isCrlEntry, expectedHash);
    sk_pop_free_nid_postfix(infos, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
    return parsed > 0;
}

bool ParseHashedCaPathEntry(std::string_view entryName, std::uint32_t& outHash, bool& outIsCrl) {
    if (entryName.size() < 10 || entryName[8] != '.') return false;
    std::uint32_t hash = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const unsigned char ch = static_cast<unsigned char>(entryName[i]);
        std::uint32_t nibble = 0;
        if (ch >= '0' && ch <= '9') nibble = static_cast<std::uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') nibble = static_cast<std::uint32_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') nibble = static_cast<std::uint32_t>(ch - 'A' + 10);
        else return false;
        hash = (hash << 4) | nibble;
    }
    std::size_t idx = 9;
    bool isCrl = false;
    if (entryName[idx] == 'r') {
        isCrl = true;
        ++idx;
        if (idx >= entryName.size()) return false;
    }
    for (; idx < entryName.size(); ++idx) {
        const unsigned char ch = static_cast<unsigned char>(entryName[idx]);
        if (ch < '0' || ch > '9') return false;
    }
    outHash = hash;
    outIsCrl = isCrl;
    return true;
}

bool PushToGuestStack(LibreSslStack*& stack, void* item) {
    if (!stack) {
        stack = static_cast<LibreSslStack*>(calloc_nid_postfix(1, sizeof(LibreSslStack)));
        if (!stack) return false;
        stack->data = static_cast<char**>(calloc_nid_postfix(4, sizeof(char*)));
        if (!stack->data) {
            free_nid_postfix(stack);
            stack = nullptr;
            return false;
        }
        stack->numAlloc = 4;
    }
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

}

extern "C" {

int APS5_VABI SSL_CTX_use_certificate_nid_postfix(LibreSslCtx* ctx, void* certificate) {
    if (!certificate) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    if (!ctx) throw std::invalid_argument(std::string(__func__) + ": null context");
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (!ctxCopy.internal) throw std::invalid_argument(std::string(__func__) + ": null internal state");
    const LibreSslCtxInternal internal = LoadGuest(ctxCopy.internal, __func__);
    return SetCertOnCertStruct(static_cast<LibreSslCert*>(internal.cert), static_cast<LibreSslX509*>(certificate), __func__);
}

int APS5_VABI SSL_CTX_use_certificate_ASN1_nid_postfix(LibreSslCtx* context, int length, const unsigned char* data) {
    if (length < 0) {
        if (length == INT_MIN || data == nullptr)
            throw std::invalid_argument(std::string(__func__) + ": invalid certificate length or buffer");
        if ((ReadGuestByte(data, 0, __func__) & 0x1f) == 0x1f)
            throw std::invalid_argument(std::string(__func__) + ": unsupported negative length with high tag");
        PutAsn1Error(Asn1HeaderTooLong);
        PutAsn1Error(Asn1BadObjectHeader);
        PutAsn1Error(Asn1NestedError);
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    if (length > 0 && data == nullptr)
        throw std::invalid_argument(std::string(__func__) + ": null DER buffer");
    if (!ValidateX509OuterSequenceHeader(data, length, __func__)) {
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    const unsigned char* p = data;
    LibreSslX509* x509 = d2i_X509_nid_postfix(nullptr, &p, length);
    if (!x509) {
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    const int result = SSL_CTX_use_certificate_nid_postfix(context, x509);
    X509_free_nid_postfix(x509);
    return result;
}

int APS5_VABI SSL_CTX_use_certificate_file_nid_postfix(LibreSslCtx* ctx, const char* file, int type) {
    LibreSsl::Bio* input = BIO_new_nid_postfix(BIO_s_file_nid_postfix());
    if (!input) {
        PutSslError(ErrReasonBuffer);
        return 0;
    }
    struct BioGuard {
        LibreSsl::Bio* bio;
        ~BioGuard() { BIO_free_nid_postfix(bio); }
    } guard{input};
    if (BIO_ctrl_nid_postfix(input, BioControlSetFilename, BioClose | BioFileRead, const_cast<char*>(file)) <= 0) {
        PutSslError(ErrReasonSystem);
        return 0;
    }
    if (type != SslFileTypeAsn1 && type != SslFileTypePem) {
        PutSslError(ErrBadSslFiletype);
        return 0;
    }
    LibreSslX509* x509 = nullptr;
    if (type == SslFileTypeAsn1) {
        std::vector<unsigned char> der;
        if (!ReadAllBio(input, der, __func__)) {
            PutSslError(ErrReasonSystem);
            return 0;
        }
        const unsigned char* p = der.data();
        x509 = d2i_X509_nid_postfix(nullptr, &p, static_cast<std::int64_t>(der.size()));
    } else {
        LibreSslPemPasswordCallback cb = nullptr;
        void* userData = nullptr;
        if (ctx) {
            const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
            cb = reinterpret_cast<LibreSslPemPasswordCallback>(ctxCopy.defaultPasswdCallback);
            userData = ctxCopy.defaultPasswdCallbackUserdata;
        }
        x509 = PEM_read_bio_X509_nid_postfix(input, nullptr, cb, userData);
    }
    if (!x509) {
        PutSslError(type == SslFileTypeAsn1 ? ErrReasonAsn1 : ErrReasonPem);
        return 0;
    }
    const int result = SSL_CTX_use_certificate_nid_postfix(ctx, x509);
    X509_free_nid_postfix(x509);
    return result;
}

int APS5_VABI SSL_CTX_use_certificate_chain_file_nid_postfix(LibreSslCtx* ctx, const char* file) {
    LibreSsl::Bio* input = BIO_new_nid_postfix(BIO_s_file_nid_postfix());
    if (!input) {
        PutSslError(ErrReasonBuffer);
        return 0;
    }
    struct BioGuard {
        LibreSsl::Bio* bio;
        ~BioGuard() { BIO_free_nid_postfix(bio); }
    } guard{input};
    if (BIO_ctrl_nid_postfix(input, BioControlSetFilename, BioClose | BioFileRead, const_cast<char*>(file)) <= 0) {
        PutSslError(ErrReasonSystem);
        return 0;
    }
    ERR_clear_error_nid_postfix();
    LibreSslPemPasswordCallback cb = nullptr;
    void* userData = nullptr;
    if (ctx) {
        const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
        cb = reinterpret_cast<LibreSslPemPasswordCallback>(ctxCopy.defaultPasswdCallback);
        userData = ctxCopy.defaultPasswdCallbackUserdata;
    }
    LibreSslX509* leaf = PEM_read_bio_X509_AUX_nid_postfix(input, nullptr, cb, userData);
    if (!leaf) {
        PutSslError(ErrReasonPem);
        return 0;
    }
    const int installed = SSL_CTX_use_certificate_nid_postfix(ctx, leaf);
    X509_free_nid_postfix(leaf);
    if (!installed || ERR_peek_error_nid_postfix() != 0) return 0;

    LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (ctxCopy.extraCerts) {
        sk_pop_free_nid_postfix(static_cast<LibreSslStack*>(ctxCopy.extraCerts),
            reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
        ctxCopy.extraCerts = nullptr;
        void* const nullPtr = nullptr;
        CopyOut(reinterpret_cast<unsigned char*>(ctx) + offsetof(LibreSslCtx, extraCerts), &nullPtr, sizeof(nullPtr), __func__);
    }
    LibreSslStack* extraStack = nullptr;
    for (;;) {
        LibreSslX509* ca = PEM_read_bio_X509_nid_postfix(input, nullptr, cb, userData);
        if (!ca) break;
        if (!PushToGuestStack(extraStack, ca)) {
            X509_free_nid_postfix(ca);
            if (extraStack)
                sk_pop_free_nid_postfix(extraStack, reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
            return 0;
        }
    }
    const std::uint64_t err = ERR_peek_error_nid_postfix();
    const bool eofNoStart = ((err >> 24) & 0xff) == ErrLibPem && (err & 0xfff) == PemNoStartLine;
    if (eofNoStart) {
        ERR_clear_error_nid_postfix();
    } else if (err != 0) {
        if (extraStack)
            sk_pop_free_nid_postfix(extraStack, reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
        return 0;
    }
    if (extraStack) {
        void* extraPtr = static_cast<void*>(extraStack);
        CopyOut(reinterpret_cast<unsigned char*>(ctx) + offsetof(LibreSslCtx, extraCerts), &extraPtr, sizeof(extraPtr),
                __func__);
    }
    return 1;
}

int APS5_VABI SSL_CTX_use_PrivateKey_nid_postfix(LibreSslCtx* ctx, void* pkey) {
    if (!pkey) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    if (!ctx) throw std::invalid_argument(std::string(__func__) + ": null context");
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (!ctxCopy.internal) throw std::invalid_argument(std::string(__func__) + ": null internal state");
    const LibreSslCtxInternal internal = LoadGuest(ctxCopy.internal, __func__);
    return SetPrivateKeyOnCertStruct(static_cast<LibreSslCert*>(internal.cert), pkey, __func__);
}

int APS5_VABI SSL_CTX_use_PrivateKey_ASN1_nid_postfix(int type, LibreSslCtx* ctx, const unsigned char* data, std::int64_t length) {
    void* pkey = DecodePrivateKeyDer(type, data, length, __func__);
    if (!pkey) return 0;
    const int result = SSL_CTX_use_PrivateKey_nid_postfix(ctx, pkey);
    EVP_PKEY_free_nid_postfix(pkey);
    return result;
}

int APS5_VABI SSL_CTX_use_PrivateKey_file_nid_postfix(LibreSslCtx* ctx, const char* file, int type) {
    LibreSsl::Bio* input = BIO_new_nid_postfix(BIO_s_file_nid_postfix());
    if (!input) {
        PutSslError(ErrReasonBuffer);
        return 0;
    }
    struct BioGuard {
        LibreSsl::Bio* bio;
        ~BioGuard() { BIO_free_nid_postfix(bio); }
    } guard{input};
    if (BIO_ctrl_nid_postfix(input, BioControlSetFilename, BioClose | BioFileRead, const_cast<char*>(file)) <= 0) {
        PutSslError(ErrReasonSystem);
        return 0;
    }
    if (type != SslFileTypeAsn1 && type != SslFileTypePem) {
        PutSslError(ErrBadSslFiletype);
        return 0;
    }
    void* pkey = nullptr;
    if (type == SslFileTypePem) {
        LibreSslPemPasswordCallback cb = nullptr;
        void* userData = nullptr;
        if (ctx) {
            const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
            cb = reinterpret_cast<LibreSslPemPasswordCallback>(ctxCopy.defaultPasswdCallback);
            userData = ctxCopy.defaultPasswdCallbackUserdata;
        }
        pkey = PEM_read_bio_PrivateKey_nid_postfix(input, nullptr, cb, userData);
    } else {
        std::vector<unsigned char> der;
        if (!ReadAllBio(input, der, __func__)) {
            PutSslError(ErrReasonSystem);
            return 0;
        }
        pkey = DecodePrivateKeyDer(PkeyRsa, der.data(), static_cast<std::int64_t>(der.size()), __func__);
        if (!pkey) {
            ERR_clear_error_nid_postfix();
            pkey = DecodePrivateKeyDer(PkeyEc, der.data(), static_cast<std::int64_t>(der.size()), __func__);
        }
    }
    if (!pkey) {
        PutSslError(type == SslFileTypePem ? ErrReasonPem : ErrReasonAsn1);
        return 0;
    }
    const int result = SSL_CTX_use_PrivateKey_nid_postfix(ctx, pkey);
    EVP_PKEY_free_nid_postfix(pkey);
    return result;
}

int APS5_VABI SSL_CTX_check_private_key_nid_postfix(const LibreSslCtx* ctx) {
    if (!ctx) {
        PutSslError(ErrNoCertificateAssigned);
        return 0;
    }
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (!ctxCopy.internal) throw std::invalid_argument(std::string(__func__) + ": null internal state");
    const LibreSslCtxInternal internal = LoadGuest(ctxCopy.internal, __func__);
    return CheckPrivateKeyOnCertStruct(static_cast<const LibreSslCert*>(internal.cert), __func__);
}

int APS5_VABI SSL_CTX_add_client_CA_nid_postfix(LibreSslCtx* ctx, void* certificate) {
    if (!ctx) throw std::invalid_argument(std::string(__func__) + ": null context");
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (!ctxCopy.internal) throw std::invalid_argument(std::string(__func__) + ": null internal state");
    if (!certificate) return 0;
    const auto* subject = static_cast<const LibreSslX509Name*>(X509_get_subject_name_nid_postfix(static_cast<const LibreSslX509*>(certificate)));
    if (!subject) return 0;
    LibreSslX509Name* dup = LibreSslX509NameDup_nid_no_patch(subject);
    if (!dup) return 0;
    LibreSslCtxInternal internal = LoadGuest(ctxCopy.internal, __func__);
    auto* clientCa = static_cast<LibreSslStack*>(internal.clientCa);
    if (!PushToGuestStack(clientCa, dup)) {
        LibreSslX509NameFree_nid_no_patch(dup);
        return 0;
    }
    if (clientCa != internal.clientCa)
        StoreGuest(&ctxCopy.internal->clientCa, static_cast<void*>(clientCa), __func__);
    return 1;
}

int APS5_VABI SSL_CTX_load_verify_locations_nid_postfix(LibreSslCtx* ctx, const char* file, const char* path) {
    if (!ctx) throw std::invalid_argument(std::string(__func__) + ": null context");
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    if (!file && !path) return 0;
    auto* store = static_cast<LibreSslX509Store*>(ctxCopy.certStore);
    if (!store) return 0;
    StagedVerifyItems staged;
    if (file) {
        const std::string fileStr = ReadGuestCString(file, __func__);
        if (!StageVerifyFile(fileStr.c_str(), staged, false, false, 0)) {
            PutSslError(ErrReasonX509);
            return 0;
        }
    }
    if (path) {
        const std::string pathStr = ReadGuestCString(path, __func__);
        void* dir = opendir_nid_postfix(pathStr.c_str());
        if (!dir) {
            PutSslError(ErrReasonX509);
            return 0;
        }
        struct DirGuard {
            void* handle;
            ~DirGuard() { closedir_nid_postfix(handle); }
        } dirGuard{dir};
        GuestDirectoryEntry entry {};
        GuestDirectoryEntry* result = nullptr;
        int readStatus = 0;
        while ((readStatus = readdir_r_nid_postfix(dir, &entry, &result)) == 0 && result != nullptr) {
            const std::size_t nameLen = std::min<std::size_t>(entry.nameLength, sizeof(entry.name) - 1);
            const std::string name(entry.name, nameLen);
            if (name == "." || name == "..") continue;
            if (entry.type != 0 && entry.type != 8 && entry.type != 10) continue;
            std::uint32_t expectedHash = 0;
            bool isCrlEntry = false;
            if (!ParseHashedCaPathEntry(name, expectedHash, isCrlEntry)) continue;
            std::string entryPath = pathStr;
            if (!entryPath.empty() && entryPath.back() != '/') entryPath.push_back('/');
            entryPath += name;
            if (!StageVerifyFile(entryPath.c_str(), staged, true, isCrlEntry, expectedHash)) {
                PutSslError(ErrReasonX509);
                return 0;
            }
        }
        if (readStatus != 0) {
            PutSslError(ErrReasonX509);
            return 0;
        }
    }
    std::vector<void*> crlPtrs(staged.crls.begin(), staged.crls.end());
    if (!LibreSslX509StoreAddBatch_nid_no_patch(store, staged.certs.data(), staged.certs.size(),
                                                crlPtrs.data(), crlPtrs.size())) {
        PutSslError(ErrReasonX509);
        return 0;
    }
    return 1;
}

int APS5_VABI SSL_CTX_load_verify_mem_nid_postfix(LibreSslCtx* ctx, void* buffer, int length) {
    if (!ctx || !buffer || length <= 0) return 0;
    const LibreSslCtx ctxCopy = LoadGuest(ctx, __func__);
    auto* store = static_cast<LibreSslX509Store*>(ctxCopy.certStore);
    if (!store) return 0;
    std::vector<unsigned char> copy(static_cast<std::size_t>(length));
    CopyIn(copy.data(), buffer, copy.size(), __func__);
    LibreSsl::Bio* bio = BIO_new_mem_buf_nid_postfix(copy.data(), length);
    if (!bio) return 0;
    LibreSslStack* infos = PEM_X509_INFO_read_bio_nid_postfix(bio, nullptr, nullptr, nullptr);
    BIO_free_nid_postfix(bio);
    if (!infos) return 0;
    StagedVerifyItems staged;
    const int parsed = StageInfos(infos, staged, false, false, 0);
    sk_pop_free_nid_postfix(infos, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
    if (parsed <= 0) return 0;
    std::vector<void*> crlPtrs(staged.crls.begin(), staged.crls.end());
    return LibreSslX509StoreAddBatch_nid_no_patch(store, staged.certs.data(), staged.certs.size(),
                                                  crlPtrs.data(), crlPtrs.size())
        ? 1
        : 0;
}

int APS5_VABI SSL_use_certificate_ASN1_nid_postfix(LibreSslSsl* ssl, const unsigned char* data, int length) {
    if (length < 0) {
        if (length == INT_MIN || data == nullptr)
            throw std::invalid_argument(std::string(__func__) + ": invalid certificate length or buffer");
        PutAsn1Error(Asn1HeaderTooLong);
        PutAsn1Error(Asn1BadObjectHeader);
        PutAsn1Error(Asn1NestedError);
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    if (length > 0 && data == nullptr)
        throw std::invalid_argument(std::string(__func__) + ": null DER buffer");
    if (!ValidateX509OuterSequenceHeader(data, length, __func__)) {
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    const unsigned char* p = data;
    LibreSslX509* x509 = d2i_X509_nid_postfix(nullptr, &p, length);
    if (!x509) {
        PutSslError(ErrReasonAsn1);
        return 0;
    }
    if (!ssl) {
        X509_free_nid_postfix(x509);
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    const LibreSslSsl sslCopy = LoadGuest(ssl, __func__);
    const int result = SetCertOnCertStruct(static_cast<LibreSslCert*>(sslCopy.cert), x509, __func__);
    X509_free_nid_postfix(x509);
    return result;
}

int APS5_VABI SSL_use_PrivateKey_ASN1_nid_postfix(int type, LibreSslSsl* ssl, const unsigned char* data, std::int64_t length) {
    void* pkey = DecodePrivateKeyDer(type, data, length, __func__);
    if (!pkey) return 0;
    if (!ssl) {
        EVP_PKEY_free_nid_postfix(pkey);
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    const LibreSslSsl sslCopy = LoadGuest(ssl, __func__);
    const int result = SetPrivateKeyOnCertStruct(static_cast<LibreSslCert*>(sslCopy.cert), pkey, __func__);
    EVP_PKEY_free_nid_postfix(pkey);
    return result;
}

int APS5_VABI SSL_check_private_key_nid_postfix(const LibreSslSsl* ssl) {
    if (!ssl) {
        PutSslError(ErrPassedNullParameter);
        return 0;
    }
    const LibreSslSsl sslCopy = LoadGuest(ssl, __func__);
    return CheckPrivateKeyOnCertStruct(static_cast<const LibreSslCert*>(sslCopy.cert), __func__);
}

}
