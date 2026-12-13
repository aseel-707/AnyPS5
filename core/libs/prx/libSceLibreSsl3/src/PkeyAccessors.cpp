#include "prx/libSceLibreSsl3/libSceLibreSsl3.hpp"
#include "prx/libSceLibreSsl3/include/PkeyMethod.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <cerrno>
#include <stdexcept>
#include <string>

namespace {

constexpr int RsaType = 6;
constexpr int RsaPssType = 912;
constexpr int EcType = 408;
constexpr int EvpLibrary = 6;
constexpr int AnyFunction = 0xfff;
constexpr int ExpectingRsaKey = 127;
constexpr int UnsupportedAlgorithm = 156;

void PutError(int reason) {
    LibreSslPutError_nid_no_patch(EvpLibrary, AnyFunction, reason);
}

int Asn1BaseType(int type) {
    switch (type) {
    case 6:
    case 19:
        return RsaType;
    case 66:
    case 67:
    case 70:
    case 113:
    case 116:
        return 116;
    case 28:
    case 408:
    case 855:
    case 894:
    case 912:
    case 950:
    case 952:
        return type;
    default:
        return 0;
    }
}

LibreSsl3EvpPkey ReadKey_nid_no_patch(const LibreSsl3EvpPkey* key, const char* function) {
    if (!key)
        throw std::invalid_argument(std::string(function) + ": null EVP_PKEY");
    LibreSsl3EvpPkey guestKey{};
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(&guestKey, key, sizeof(guestKey));
    errno = savedErrno;
    if (!ok)
        throw std::invalid_argument(std::string(function) + ": unreadable EVP_PKEY");
    return guestKey;
}

void EnsureWritableKey_nid_no_patch(LibreSsl3EvpPkey* key, const char* function) {
    const int savedErrno = errno;
    bool writable = false;
    {
        const GuestArena::HostWrite guard(key, sizeof(*key));
        writable = guard.Open() && GuestWritable_nid_no_patch(key, sizeof(*key));
    }
    errno = savedErrno;
    if (!writable)
        throw std::invalid_argument(std::string(function) + ": unwritable EVP_PKEY");
}

void WriteKey_nid_no_patch(LibreSsl3EvpPkey* key, const LibreSsl3EvpPkey& value, const char* function) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(key, &value, sizeof(value));
    errno = savedErrno;
    if (!ok)
        throw std::invalid_argument(std::string(function) + ": unwritable EVP_PKEY");
}

void ReleaseExisting_nid_no_patch(LibreSsl3EvpPkey* key, LibreSsl3EvpPkey& value, const char* function) {
    if (!value.key && !value.method) return;
    if (value.method) {
        const auto* method = static_cast<const LibreSsl3PkeyAsn1Method*>(value.method);
        void (APS5_VABI* keyFree)(LibreSsl3EvpPkey*) = nullptr;
        if (IsNativePkeyMethod_nid_no_patch(method)) {
            keyFree = method->keyFree;
        } else {
            LibreSsl3PkeyAsn1Method guestMethod{};
            const int savedErrno = errno;
            const bool ok = GuestCopyIn_nid_no_patch(&guestMethod, method, sizeof(guestMethod));
            errno = savedErrno;
            if (!ok) throw std::invalid_argument(std::string(function) + ": unreadable key method");
            keyFree = guestMethod.keyFree;
        }
        if (keyFree && value.key) keyFree(key);
    } else if (value.key) {
        if (value.type == RsaType || value.type == RsaPssType) {
            RSA_free_nid_disambig1_nid_postfix(static_cast<LibreSsl3Rsa*>(value.key));
        } else if (value.type == EcType) {
            EC_KEY_free_nid_postfix(static_cast<EcKey*>(value.key));
        }
    }
    value.method = nullptr;
    value.key = nullptr;
    value.type = 0;
}

}

extern "C" {

LibreSsl3Rsa* APS5_VABI EVP_PKEY_get1_RSA_nid_disambig1_nid_postfix(LibreSsl3EvpPkey* key) {
    const LibreSsl3EvpPkey value = ReadKey_nid_no_patch(key, __func__);
    if (value.type != RsaType && value.type != RsaPssType) {
        PutError(ExpectingRsaKey);
        return nullptr;
    }
    auto* rsa = static_cast<LibreSsl3Rsa*>(value.key);
    if (!rsa) return nullptr;
    RSA_up_ref_nid_postfix(rsa);
    return rsa;
}

int APS5_VABI EVP_PKEY_set1_EC_KEY_nid_postfix(LibreSsl3EvpPkey* key, LibreSsl3EcKey* ec) {
    LibreSsl3EvpPkey value = ReadKey_nid_no_patch(key, __func__);
    if (!ec) {
        // LibreSSL assigns the EC type before it reports the missing key.
        EnsureWritableKey_nid_no_patch(key, __func__);
        ReleaseExisting_nid_no_patch(key, value, __func__);
        value.type = EcType;
        WriteKey_nid_no_patch(key, value, __func__);
        return 0;
    }
    EnsureWritableKey_nid_no_patch(key, __func__);
    if (EC_KEY_up_ref_nid_postfix(ec) != 1)
        return 0;
    struct EcKeyGuard {
        LibreSsl3EcKey* ec;
        ~EcKeyGuard() {
            if (ec) EC_KEY_free_nid_postfix(reinterpret_cast<EcKey*>(ec));
        }
    } ecGuard{ec};
    ReleaseExisting_nid_no_patch(key, value, __func__);
    value.type = EcType;
    value.key = ec;
    WriteKey_nid_no_patch(key, value, __func__);
    ecGuard.ec = nullptr;
    return 1;
}

int APS5_VABI EVP_PKEY_assign_nid_postfix(LibreSsl3EvpPkey* key, int type, void* data) {
    LibreSsl3EvpPkey value = ReadKey_nid_no_patch(key, __func__);
    const int baseType = Asn1BaseType(type);
    if (!baseType) {
        if (!value.method && !value.key) {
            PutError(UnsupportedAlgorithm);
            return 0;
        }
        NotImplemented_nid_no_patch("EVP_PKEY_assign of an unknown key type over existing native key data");
    }
    EnsureWritableKey_nid_no_patch(key, __func__);
    if (data && baseType != RsaType && baseType != RsaPssType && baseType != EcType)
        NotImplemented_nid_no_patch("EVP_PKEY_assign of a key type other than RSA, RSA-PSS and EC");
    ReleaseExisting_nid_no_patch(key, value, __func__);
    value.type = baseType;
    value.key = data;
    WriteKey_nid_no_patch(key, value, __func__);
    return data ? 1 : 0;
}

}
