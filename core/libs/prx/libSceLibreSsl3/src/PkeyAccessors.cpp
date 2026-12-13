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

void PutError(int reason) {
    LibreSslPutError_nid_no_patch(EvpLibrary, AnyFunction, reason);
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

struct PreparedRelease {
    LibreSsl3EvpPkey oldValue{};
    void (APS5_VABI* keyFree)(LibreSsl3EvpPkey*) = nullptr;
    bool hasMethod = false;
};

PreparedRelease PrepareReleaseExisting_nid_no_patch(const LibreSsl3EvpPkey& value, const char* function) {
    PreparedRelease prepared{value, nullptr, value.method != nullptr};
    if (value.method) {
        const auto* method = static_cast<const LibreSsl3PkeyAsn1Method*>(value.method);
        if (IsNativePkeyMethod_nid_no_patch(method)) {
            prepared.keyFree = method->keyFree;
        } else {
            LibreSsl3PkeyAsn1Method guestMethod{};
            const int savedErrno = errno;
            const bool ok = GuestCopyIn_nid_no_patch(&guestMethod, method, sizeof(guestMethod));
            errno = savedErrno;
            if (!ok) throw std::invalid_argument(std::string(function) + ": unreadable key method");
            prepared.keyFree = guestMethod.keyFree;
        }
    }
    return prepared;
}

void ReleasePrepared_nid_no_patch(PreparedRelease& prepared) {
    if (!prepared.oldValue.key) return;
    if (prepared.hasMethod) {
        if (prepared.keyFree) prepared.keyFree(&prepared.oldValue);
    } else if (prepared.oldValue.type == RsaType || prepared.oldValue.type == RsaPssType) {
        RSA_free_nid_disambig1_nid_postfix(static_cast<LibreSsl3Rsa*>(prepared.oldValue.key));
    } else if (prepared.oldValue.type == EcType) {
        EC_KEY_free_nid_postfix(static_cast<EcKey*>(prepared.oldValue.key));
    }
    prepared.oldValue.method = nullptr;
    prepared.oldValue.key = nullptr;
    prepared.oldValue.type = 0;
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
    if (!ec)
        return 0;
    EnsureWritableKey_nid_no_patch(key, __func__);
    PreparedRelease oldRelease = PrepareReleaseExisting_nid_no_patch(value, __func__);
    if (EC_KEY_up_ref_nid_postfix(ec) != 1)
        return 0;
    struct EcKeyGuard {
        LibreSsl3EcKey* ec;
        ~EcKeyGuard() {
            if (ec) EC_KEY_free_nid_postfix(reinterpret_cast<EcKey*>(ec));
        }
    } ecGuard{ec};
    value.method = nullptr;
    value.type = EcType;
    value.key = ec;
    WriteKey_nid_no_patch(key, value, __func__);
    ecGuard.ec = nullptr;
    ReleasePrepared_nid_no_patch(oldRelease);
    return 1;
}

int APS5_VABI EVP_PKEY_assign_nid_postfix(LibreSsl3EvpPkey* key, int type, void* data) {
    LibreSsl3EvpPkey value = ReadKey_nid_no_patch(key, __func__);
    if (!data)
        return 0;
    EnsureWritableKey_nid_no_patch(key, __func__);
    if (type != RsaType && type != RsaPssType && type != EcType)
        throw std::invalid_argument("EVP_PKEY_assign: unsupported key type");
    PreparedRelease oldRelease = PrepareReleaseExisting_nid_no_patch(value, __func__);
    value.method = nullptr;
    value.type = type;
    value.key = data;
    WriteKey_nid_no_patch(key, value, __func__);
    ReleasePrepared_nid_no_patch(oldRelease);
    return 1;
}

}
