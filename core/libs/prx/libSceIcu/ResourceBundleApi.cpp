#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/ResourceBundleRegistry.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "unicode/ures.h"
#include "uresimp.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace {

constexpr auto& IcuUresOpen = ures_open;
constexpr auto& IcuUresOpenDirect = ures_openDirect;
constexpr auto& IcuUresClose = ures_close;
constexpr auto& IcuUresGetByKey = ures_getByKey;
constexpr auto& IcuUresGetStringByKey = ures_getStringByKey;
constexpr auto& IcuUresGetByKeyWithFallback = ures_getByKeyWithFallback;
constexpr auto& IcuUresGetNextResource = ures_getNextResource;
constexpr auto& IcuUresGetNextString = ures_getNextString;
constexpr auto& IcuUresResetIterator = ures_resetIterator;
constexpr auto& IcuUresGetVersion = ures_getVersion;
constexpr auto& IcuUresGetVersionNumber = ures_getVersionNumber;

constexpr std::size_t MaximumGuestStringLength = 0x10000;

struct OwnedBundleGuard {
    explicit OwnedBundleGuard(UResourceBundle* b) : bundle(b) {}
    ~OwnedBundleGuard() {
        if (bundle) IcuUresClose(bundle);
    }
    UResourceBundle* release() {
        UResourceBundle* out = bundle;
        bundle = nullptr;
        return out;
    }
    OwnedBundleGuard(const OwnedBundleGuard&) = delete;
    OwnedBundleGuard& operator=(const OwnedBundleGuard&) = delete;
    UResourceBundle* bundle;
};

void ReadGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

void WriteGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool writable = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

void RequireWritable(void* address, std::size_t bytes, const char* caller) {
    if (!address) return;
    const int savedErrno = errno;
    const bool writable = GuestWritable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest output");
}

void RequireBundleReadable(const UResourceBundle* bundle, const char* caller) {
    if (!bundle) return;
    const int savedErrno = errno;
    const bool readable = GuestReadable_nid_no_patch(bundle, sizeof(UResourceBundle));
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

std::string CopyOptionalString(const char* source, const char* caller) {
    if (!source) return {};
    std::string copy;
    const int savedErrno = errno;
    const int error = CopyGuestString_nid_no_patch(source, MaximumGuestStringLength, copy);
    errno = savedErrno;
    if (error != 0) throw std::invalid_argument(std::string(caller) + ": unreadable guest string");
    return copy;
}

bool ReadStatusAndCheckSuccess(const std::int32_t* status, std::int32_t& incoming, const char* caller) {
    if (!status) return false;
    ReadGuest(&incoming, status, sizeof(incoming), caller);
    return incoming <= 0;
}

}

#undef ures_open
#undef ures_close
#undef ures_getByKey
#undef ures_getStringByKey

#include "prx/libSceIcu/include/LegacyExports.hpp"

extern "C" {

UResourceBundle* APS5_VABI ures_open(const char* packageName, const char* locale, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    const std::string hostPackage = CopyOptionalString(packageName, __func__);
    const std::string hostLocale = CopyOptionalString(locale, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    OwnedBundleGuard guard(IcuUresOpen(
        packageName ? hostPackage.c_str() : nullptr,
        locale ? hostLocale.c_str() : Icu::DefaultLocaleName(),
        &localStatus));
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (guard.bundle && U_SUCCESS(localStatus)) {
        Icu::RegisterResourceBundleHandle(guard.bundle, false);
        return guard.release();
    }
    return nullptr;
}

UResourceBundle* APS5_VABI ures_openDirect_nid_postfix(
    const char* packageName, const char* locale, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    const std::string hostPackage = CopyOptionalString(packageName, __func__);
    const std::string hostLocale = CopyOptionalString(locale, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    OwnedBundleGuard guard(IcuUresOpenDirect(
        packageName ? hostPackage.c_str() : nullptr,
        locale ? hostLocale.c_str() : Icu::DefaultLocaleName(),
        &localStatus));
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (guard.bundle && U_SUCCESS(localStatus)) {
        Icu::RegisterResourceBundleHandle(guard.bundle, false);
        return guard.release();
    }
    return nullptr;
}

UResourceBundle* APS5_VABI ures_getByKey(
    const UResourceBundle* resourceBundle, const char* key, UResourceBundle* fillIn, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return fillIn;
    RequireBundleReadable(resourceBundle, __func__);
    RequireBundleReadable(fillIn, __func__);
    RequireWritable(fillIn, sizeof(UResourceBundle), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const std::string hostKey = CopyOptionalString(key, __func__);
    const Icu::SourceBundleState sourceState = Icu::CaptureSourceBundleState(resourceBundle);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const GuestArena::HostWrite fillWrite(fillIn, fillIn ? sizeof(UResourceBundle) : 0u);
    if (fillIn && !fillWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    UResourceBundle* result = IcuUresGetByKey(
        resourceBundle,
        key ? hostKey.c_str() : nullptr,
        fillIn,
        &localStatus);
    if (result && result != fillIn) {
        Icu::DetachSharedResourceBundleVersion(result, false, resourceBundle, sourceState.version);
    }
    OwnedBundleGuard guard(result && result != fillIn ? result : nullptr);
    if (result && result == fillIn && U_SUCCESS(localStatus)) {
        Icu::FinalizeDerivedResourceBundle(result, true, resourceBundle, sourceState);
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        Icu::RefreshFailedFillInBundle(fillIn, resourceBundle, sourceState);
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (result != fillIn) {
            Icu::FinalizeDerivedResourceBundle(result, false, resourceBundle, sourceState);
            return guard.release();
        }
        return result;
    }
    return result == fillIn ? fillIn : nullptr;
}

const char16_t* APS5_VABI ures_getStringByKey(
    const UResourceBundle* resB, const char* key, std::int32_t* len, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    RequireBundleReadable(resB, __func__);
    RequireWritable(len, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const std::string hostKey = CopyOptionalString(key, __func__);
    std::int32_t localLen = 0;
    if (len) ReadGuest(&localLen, len, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const char16_t* result = reinterpret_cast<const char16_t*>(IcuUresGetStringByKey(
        resB,
        key ? hostKey.c_str() : nullptr,
        len ? &localLen : nullptr,
        &localStatus));
    if (len) WriteGuest(len, &localLen, sizeof(localLen), __func__);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    return result;
}

UResourceBundle* APS5_VABI ures_getByKeyWithFallback_nid_postfix(
    const UResourceBundle* resB, const char* inKey, UResourceBundle* fillIn, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return fillIn;
    RequireBundleReadable(resB, __func__);
    RequireBundleReadable(fillIn, __func__);
    RequireWritable(fillIn, sizeof(UResourceBundle), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const std::string hostKey = CopyOptionalString(inKey, __func__);
    const Icu::SourceBundleState sourceState = Icu::CaptureSourceBundleState(resB);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const GuestArena::HostWrite fillWrite(fillIn, fillIn ? sizeof(UResourceBundle) : 0u);
    if (fillIn && !fillWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    UResourceBundle* result = IcuUresGetByKeyWithFallback(
        resB,
        inKey ? hostKey.c_str() : nullptr,
        fillIn,
        &localStatus);
    if (result && result != fillIn) {
        Icu::DetachSharedResourceBundleVersion(result, false, resB, sourceState.version);
    }
    OwnedBundleGuard guard(result && result != fillIn ? result : nullptr);
    auto registerWithLifetime = [&](UResourceBundle* target, bool isStack) {
        Icu::DetachSharedResourceBundleVersion(target, isStack, resB, sourceState.version);
        UResourceBundle snapshot{};
        if (isStack) {
            ReadGuest(&snapshot, target, sizeof(snapshot), __func__);
        } else {
            snapshot = *target;
        }
        const auto keyAddr = reinterpret_cast<std::uintptr_t>(snapshot.fKey);
        const auto bufStart = reinterpret_cast<std::uintptr_t>(hostKey.data());
        const auto bufEnd = bufStart + hostKey.size();
        if (inKey && keyAddr >= bufStart && keyAddr <= bufEnd) {
            Icu::RegisterResourceBundleHandleWithKey(target, isStack, hostKey, keyAddr - bufStart);
        } else {
            Icu::FinalizeDerivedResourceBundle(target, isStack, resB, sourceState);
        }
    };
    if (result && result == fillIn && U_SUCCESS(localStatus)) {
        registerWithLifetime(result, true);
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        Icu::RefreshFailedFillInBundle(fillIn, resB, sourceState);
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (result != fillIn) {
            registerWithLifetime(result, false);
            return guard.release();
        }
        return result;
    }
    return result == fillIn ? fillIn : nullptr;
}

UResourceBundle* APS5_VABI ures_getNextResource_nid_postfix(
    UResourceBundle* resourceBundle, UResourceBundle* fillIn, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return fillIn;
    RequireBundleReadable(resourceBundle, __func__);
    RequireWritable(resourceBundle, sizeof(UResourceBundle), __func__);
    RequireBundleReadable(fillIn, __func__);
    RequireWritable(fillIn, sizeof(UResourceBundle), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const Icu::SourceBundleState sourceState = Icu::CaptureSourceBundleState(resourceBundle);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const GuestArena::HostWrite bundleWrite(resourceBundle, resourceBundle ? sizeof(UResourceBundle) : 0u);
    if (resourceBundle && !bundleWrite.Open()) {
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    }
    const GuestArena::HostWrite fillWrite(fillIn, fillIn ? sizeof(UResourceBundle) : 0u);
    if (fillIn && !fillWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    UResourceBundle* result = IcuUresGetNextResource(resourceBundle, fillIn, &localStatus);
    if (result && result != fillIn) {
        Icu::DetachSharedResourceBundleVersion(result, false, resourceBundle, sourceState.version);
    }
    OwnedBundleGuard guard(result && result != fillIn ? result : nullptr);
    if (result && result == fillIn && U_SUCCESS(localStatus)) {
        Icu::FinalizeDerivedResourceBundle(result, true, resourceBundle, sourceState);
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        Icu::RefreshFailedFillInBundle(fillIn, resourceBundle, sourceState);
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (result != fillIn) {
            Icu::FinalizeDerivedResourceBundle(result, false, resourceBundle, sourceState);
            return guard.release();
        }
        return result;
    }
    return result == fillIn ? fillIn : nullptr;
}

const char16_t* APS5_VABI ures_getNextString_nid_postfix(
    UResourceBundle* resourceBundle, std::int32_t* len, const char** key, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    RequireBundleReadable(resourceBundle, __func__);
    RequireWritable(resourceBundle, sizeof(UResourceBundle), __func__);
    RequireWritable(len, sizeof(std::int32_t), __func__);
    RequireWritable(key, sizeof(const char*), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    std::int32_t localLen = 0;
    if (len) ReadGuest(&localLen, len, sizeof(localLen), __func__);
    const char* localKey = nullptr;
    if (key) ReadGuest(&localKey, key, sizeof(localKey), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const GuestArena::HostWrite bundleWrite(resourceBundle, resourceBundle ? sizeof(UResourceBundle) : 0u);
    if (resourceBundle && !bundleWrite.Open()) {
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    }
    const char16_t* result = reinterpret_cast<const char16_t*>(IcuUresGetNextString(
        resourceBundle,
        len ? &localLen : nullptr,
        key ? &localKey : nullptr,
        &localStatus));
    if (len) WriteGuest(len, &localLen, sizeof(localLen), __func__);
    if (key) WriteGuest(key, &localKey, sizeof(localKey), __func__);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    return result;
}

void APS5_VABI ures_resetIterator_nid_postfix(UResourceBundle* resourceBundle) {
    if (!resourceBundle) return;
    RequireBundleReadable(resourceBundle, __func__);
    RequireWritable(resourceBundle, sizeof(UResourceBundle), __func__);
    const GuestArena::HostWrite bundleWrite(resourceBundle, sizeof(UResourceBundle));
    if (!bundleWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    IcuUresResetIterator(resourceBundle);
}

void APS5_VABI ures_getVersion_nid_postfix(const UResourceBundle* resB, std::uint8_t* versionInfo) {
    RequireBundleReadable(resB, __func__);
    if (!resB || !versionInfo) return;
    RequireWritable(versionInfo, sizeof(UVersionInfo), __func__);
    const bool shouldAdoptVersion = Icu::ValidateResourceBundleVersionBeforeGet(resB, __func__);
    UResourceBundle snapshot{};
    ReadGuest(&snapshot, resB, sizeof(snapshot), __func__);
    if (!snapshot.fVersion) RequireWritable(const_cast<UResourceBundle*>(resB), sizeof(UResourceBundle), __func__);
    const GuestArena::HostWrite bundleWrite(const_cast<UResourceBundle*>(resB), sizeof(UResourceBundle));
    if (!snapshot.fVersion && !bundleWrite.Open()) {
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    }
    UVersionInfo localVersion{};
    IcuUresGetVersion(resB, localVersion);
    if (shouldAdoptVersion) Icu::RefreshResourceBundleVersion(resB);
    WriteGuest(versionInfo, localVersion, sizeof(localVersion), __func__);
}

const char* APS5_VABI ures_getVersionNumber_nid_postfix(const UResourceBundle* resourceBundle) {
    if (!resourceBundle) return nullptr;
    const bool shouldAdoptVersion = Icu::ValidateResourceBundleVersionBeforeGet(resourceBundle, __func__);
    UResourceBundle snapshot{};
    ReadGuest(&snapshot, resourceBundle, sizeof(snapshot), __func__);
    if (!snapshot.fVersion) RequireWritable(const_cast<UResourceBundle*>(resourceBundle), sizeof(UResourceBundle), __func__);
    const GuestArena::HostWrite bundleWrite(const_cast<UResourceBundle*>(resourceBundle), sizeof(UResourceBundle));
    if (!snapshot.fVersion && !bundleWrite.Open()) {
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest output");
    }
    const char* result = IcuUresGetVersionNumber(resourceBundle);
    if (shouldAdoptVersion) Icu::RefreshResourceBundleVersion(resourceBundle);
    return result;
}

}
