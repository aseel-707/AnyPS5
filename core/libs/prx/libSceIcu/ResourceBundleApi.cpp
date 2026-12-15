#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/ResourceBundleRegistry.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ures.h"
#include "uresimp.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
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
    Icu::EnsureNoFileAccess();
    const std::string hostPackage = CopyOptionalString(packageName, __func__);
    const std::string hostLocale = CopyOptionalString(locale, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    std::string resolvedPackage;
    std::string validatedBaseLocale;
    const char* effectivePackage = Icu::ResolveResourcePackagePath(packageName, hostPackage, resolvedPackage, localStatus);
    const char* effectiveLocale = Icu::ResolveResourceLocaleName(locale, hostLocale, false, validatedBaseLocale, localStatus);
    if (U_SUCCESS(localStatus)) {
        Icu::ValidateResourceBundleOpenChain(
            effectivePackage,
            validatedBaseLocale.c_str(),
            false,
            true,
            localStatus);
    }
    OwnedBundleGuard guard(
        U_SUCCESS(localStatus)
            ? IcuUresOpen(effectivePackage, effectiveLocale, &localStatus)
            : nullptr);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (guard.bundle && U_SUCCESS(localStatus)) {
        return Icu::RegisterNewHeapBundle(guard.release());
    }
    return nullptr;
}

UResourceBundle* APS5_VABI ures_openDirect_nid_postfix(
    const char* packageName, const char* locale, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    Icu::EnsureNoFileAccess();
    const std::string hostPackage = CopyOptionalString(packageName, __func__);
    const std::string hostLocale = CopyOptionalString(locale, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    std::string resolvedPackage;
    std::string validatedBaseLocale;
    const char* effectivePackage = Icu::ResolveResourcePackagePath(packageName, hostPackage, resolvedPackage, localStatus);
    const char* effectiveLocale = Icu::ResolveResourceLocaleName(locale, hostLocale, true, validatedBaseLocale, localStatus);
    if (U_SUCCESS(localStatus)) {
        Icu::ValidateResourceBundleOpenChain(
            effectivePackage,
            validatedBaseLocale.c_str(),
            true,
            false,
            localStatus);
    }
    OwnedBundleGuard guard(
        U_SUCCESS(localStatus)
            ? IcuUresOpenDirect(effectivePackage, effectiveLocale, &localStatus)
            : nullptr);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (guard.bundle && U_SUCCESS(localStatus)) {
        return Icu::RegisterNewHeapBundle(guard.release());
    }
    return nullptr;
}

UResourceBundle* APS5_VABI ures_getByKey(
    const UResourceBundle* resourceBundle, const char* key, UResourceBundle* fillIn, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return fillIn;
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const std::string hostKey = CopyOptionalString(key, __func__);
    Icu::HostBundleCall call(resourceBundle, fillIn, false, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    UResourceBundle* result = IcuUresGetByKey(
        call.SourceArg(),
        key ? hostKey.c_str() : nullptr,
        call.Target(),
        &localStatus);
    const bool returnedFillIn = call.MatchesTarget(result);
    OwnedBundleGuard guard(result && !returnedFillIn ? result : nullptr);
    if (returnedFillIn && U_SUCCESS(localStatus)) {
        call.CommitFillInSuccess();
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        call.CommitFillInFailure();
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (!returnedFillIn) return call.WrapNewResult(guard.release());
        return fillIn;
    }
    return returnedFillIn ? fillIn : nullptr;
}

const char16_t* APS5_VABI ures_getStringByKey(
    const UResourceBundle* resB, const char* key, std::int32_t* len, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    RequireWritable(len, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleReadLease lease(resB, __func__);
    const std::string hostKey = CopyOptionalString(key, __func__);
    std::int32_t localLen = 0;
    if (len) ReadGuest(&localLen, len, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const char16_t* result = reinterpret_cast<const char16_t*>(IcuUresGetStringByKey(
        lease.HostBundle(),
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
    RequireWritable(status, sizeof(std::int32_t), __func__);
    const std::string hostKey = CopyOptionalString(inKey, __func__);
    Icu::HostBundleCall call(resB, fillIn, false, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    UResourceBundle* result = IcuUresGetByKeyWithFallback(
        call.SourceArg(),
        inKey ? hostKey.c_str() : nullptr,
        call.Target(),
        &localStatus);
    const bool returnedFillIn = call.MatchesTarget(result);
    OwnedBundleGuard guard(result && !returnedFillIn ? result : nullptr);
    auto extractKeyOverride = [&](const UResourceBundle* target, std::shared_ptr<std::string>& ownedOut, std::size_t& offsetOut) {
        if (!inKey || !target || !target->fKey) return;
        const auto keyAddr = reinterpret_cast<std::uintptr_t>(target->fKey);
        const auto bufStart = reinterpret_cast<std::uintptr_t>(hostKey.data());
        const auto bufEnd = bufStart + hostKey.size();
        if (keyAddr >= bufStart && keyAddr <= bufEnd) {
            ownedOut = std::make_shared<std::string>(hostKey);
            offsetOut = keyAddr - bufStart;
        }
    };
    if (returnedFillIn && U_SUCCESS(localStatus)) {
        std::shared_ptr<std::string> overrideKey;
        std::size_t overrideOffset = 0;
        extractKeyOverride(call.Target(), overrideKey, overrideOffset);
        call.CommitFillInSuccess(std::move(overrideKey), overrideOffset);
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        call.CommitFillInFailure();
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (!returnedFillIn) {
            std::shared_ptr<std::string> overrideKey;
            std::size_t overrideOffset = 0;
            extractKeyOverride(result, overrideKey, overrideOffset);
            return call.WrapNewResult(guard.release(), std::move(overrideKey), overrideOffset);
        }
        return fillIn;
    }
    return returnedFillIn ? fillIn : nullptr;
}

UResourceBundle* APS5_VABI ures_getNextResource_nid_postfix(
    UResourceBundle* resourceBundle, UResourceBundle* fillIn, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return fillIn;
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleCall call(resourceBundle, fillIn, true, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    UResourceBundle* result = IcuUresGetNextResource(
        call.MutableSourceArg(), call.Target(), &localStatus);
    const bool returnedFillIn = call.MatchesTarget(result);
    OwnedBundleGuard guard(result && !returnedFillIn ? result : nullptr);
    if (returnedFillIn && U_SUCCESS(localStatus)) {
        call.CommitFillInSuccess();
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        call.CommitFillInFailure();
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (!returnedFillIn) return call.WrapNewResult(guard.release());
        return fillIn;
    }
    return returnedFillIn ? fillIn : nullptr;
}

const char16_t* APS5_VABI ures_getNextString_nid_postfix(
    UResourceBundle* resourceBundle, std::int32_t* len, const char** key, std::int32_t* status) {
    std::int32_t incoming = 0;
    if (!ReadStatusAndCheckSuccess(status, incoming, __func__)) return nullptr;
    RequireWritable(len, sizeof(std::int32_t), __func__);
    RequireWritable(key, sizeof(const char*), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleWriteLease lease(resourceBundle, __func__);
    std::int32_t localLen = 0;
    if (len) ReadGuest(&localLen, len, sizeof(localLen), __func__);
    const char* localKey = nullptr;
    if (key) ReadGuest(&localKey, key, sizeof(localKey), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const char16_t* result = reinterpret_cast<const char16_t*>(IcuUresGetNextString(
        lease.HostBundle(),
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
    Icu::HostBundleWriteLease lease(resourceBundle, __func__);
    IcuUresResetIterator(lease.HostBundle());
}

void APS5_VABI ures_getVersion_nid_postfix(const UResourceBundle* resB, std::uint8_t* versionInfo) {
    if (!resB || !versionInfo) return;
    RequireWritable(versionInfo, sizeof(UVersionInfo), __func__);
    Icu::HostBundleWriteLease lease(const_cast<UResourceBundle*>(resB), __func__);
    UVersionInfo localVersion{};
    IcuUresGetVersion(lease.HostBundle(), localVersion);
    WriteGuest(versionInfo, localVersion, sizeof(localVersion), __func__);
}

const char* APS5_VABI ures_getVersionNumber_nid_postfix(const UResourceBundle* resourceBundle) {
    if (!resourceBundle) return nullptr;
    Icu::HostBundleWriteLease lease(const_cast<UResourceBundle*>(resourceBundle), __func__);
    return IcuUresGetVersionNumber(lease.HostBundle());
}

}
