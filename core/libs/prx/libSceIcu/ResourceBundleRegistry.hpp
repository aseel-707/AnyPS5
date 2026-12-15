#pragma once

#include "prx/libc/include/GuestArena.hpp"
#include "unicode/utypes.h"
#include "uresimp.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Icu {

struct SourceBundleState {
    char* version = nullptr;
    std::shared_ptr<std::string> ownedKey;
};

class StagedFillInBundle {
public:
    StagedFillInBundle(UResourceBundle* guestFillIn, const char* caller);
    ~StagedFillInBundle();
    StagedFillInBundle(const StagedFillInBundle&) = delete;
    StagedFillInBundle& operator=(const StagedFillInBundle&) = delete;

    UResourceBundle* Target();
    const UResourceBundle* SourceArg(const UResourceBundle* source);
    UResourceBundle* MutableSourceArg(UResourceBundle* source);
    bool MatchesTarget(const UResourceBundle* result) const;
    UResourceBundle* GuestHandle() const { return guest_; }
    void CommitSuccess(
        const UResourceBundle* source,
        const SourceBundleState& sourceState,
        const char* caller,
        std::shared_ptr<std::string> overrideKey = {},
        std::size_t overrideKeyOffset = 0);
    void CommitFailure(
        const UResourceBundle* source,
        const SourceBundleState& sourceState,
        const char* caller);

private:
    void ReleaseReservation() noexcept;

    UResourceBundle* guest_ = nullptr;
    UResourceBundle before_{};
    UResourceBundle staged_{};
    std::optional<GuestArena::HostWrite> heapFillWrite_;
    bool isStack_ = false;
    bool wasRegistered_ = false;
    bool reserved_ = false;
    std::uint64_t expectedGeneration_ = 0;
};

const char* ResolveResourcePackagePath(
    const char* packageName,
    const std::string& guestPackage,
    std::string& resolvedPackage,
    UErrorCode& status);
const char* ResolveResourceLocaleName(
    const char* locale,
    const std::string& guestLocale,
    bool isDirect,
    std::string& validatedBaseLocale,
    UErrorCode& status);
bool ValidateResourceBundleOpenChain(
    const char* effectivePackage,
    const char* validatedBaseLocale,
    bool isDirect,
    bool allowDefaultFallback,
    UErrorCode& status);

void RegisterAppDataPackage(const std::string& packageName);
bool IsRegisteredAppDataPackage(std::string_view packageName);

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized = true);
void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset);
SourceBundleState CaptureSourceBundleState(const UResourceBundle* source);
void DetachSharedResourceBundleVersion(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const char* sourceVersion);
void FinalizeDerivedResourceBundle(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const SourceBundleState& sourceState);
bool ValidateResourceBundleVersionBeforeGet(const UResourceBundle* bundle, const char* caller);
void RefreshResourceBundleVersion(const UResourceBundle* bundle);
bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle);
bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle);
bool SnapshotValidatedResourceBundle(
    const UResourceBundle* bundle, UResourceBundle& snapshot, bool& isInitialized, const char* caller);
void CloseNativeResourceBundle(UResourceBundle* bundle);

}
