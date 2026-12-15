#pragma once

#include "unicode/utypes.h"
#include "uresimp.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Icu {

class HostBundleReadLease {
public:
    HostBundleReadLease() = default;
    HostBundleReadLease(const UResourceBundle* guestHandle, const char* caller);
    ~HostBundleReadLease() noexcept;
    HostBundleReadLease(const HostBundleReadLease&) = delete;
    HostBundleReadLease& operator=(const HostBundleReadLease&) = delete;

    bool TryAcquire(const UResourceBundle* guestHandle, bool& isInitialized, const char* caller);
    const UResourceBundle* HostBundle() const { return host_; }
    bool IsInitialized() const { return initialized_; }

private:
    void Release() noexcept;

    const UResourceBundle* guest_ = nullptr;
    const UResourceBundle* host_ = nullptr;
    bool initialized_ = false;
    bool active_ = false;
};

class HostBundleWriteLease {
public:
    HostBundleWriteLease(UResourceBundle* guestHandle, const char* caller);
    ~HostBundleWriteLease() noexcept;
    HostBundleWriteLease(const HostBundleWriteLease&) = delete;
    HostBundleWriteLease& operator=(const HostBundleWriteLease&) = delete;

    UResourceBundle* HostBundle() const { return host_; }

private:
    void Release() noexcept;

    const UResourceBundle* guest_ = nullptr;
    UResourceBundle* host_ = nullptr;
    bool active_ = false;
};

class HostBundleCall {
public:
    HostBundleCall(
        const UResourceBundle* sourceHandle,
        UResourceBundle* fillInHandle,
        bool sourceMutates,
        const char* caller);
    ~HostBundleCall() noexcept;
    HostBundleCall(const HostBundleCall&) = delete;
    HostBundleCall& operator=(const HostBundleCall&) = delete;

    const UResourceBundle* SourceArg() const { return sourceHost_; }
    UResourceBundle* MutableSourceArg() const { return sourceHost_; }
    UResourceBundle* Target() const { return fillInHost_; }
    bool MatchesTarget(const UResourceBundle* result) const { return fillInHost_ != nullptr && result == fillInHost_; }
    UResourceBundle* GuestFillIn() const { return fillInGuest_; }

    void CommitFillInSuccess(
        std::shared_ptr<std::string> overrideKey = {},
        std::size_t overrideKeyOffset = 0);
    void CommitFillInFailure();
    UResourceBundle* WrapNewResult(
        UResourceBundle* nativeResult,
        std::shared_ptr<std::string> overrideKey = {},
        std::size_t overrideKeyOffset = 0);

private:
    void Release() noexcept;

    const UResourceBundle* sourceGuest_ = nullptr;
    UResourceBundle* sourceHost_ = nullptr;
    UResourceBundle* fillInGuest_ = nullptr;
    UResourceBundle* fillInHost_ = nullptr;
    char* sourceVersion_ = nullptr;
    std::shared_ptr<std::string> sourceOwnedKey_;
    bool sameHandle_ = false;
    bool sourceMutates_ = false;
    bool sourceActive_ = false;
    bool fillInActive_ = false;
    bool fillInCommitted_ = false;
    bool fillInPlaceholder_ = false;
};

void EnsureNoFileAccess();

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

class ScopedRetainedDatBudgetForTest {
public:
    explicit ScopedRetainedDatBudgetForTest(std::size_t additionalBudgetBytes);
    ~ScopedRetainedDatBudgetForTest() noexcept;
    ScopedRetainedDatBudgetForTest(const ScopedRetainedDatBudgetForTest&) = delete;
    ScopedRetainedDatBudgetForTest& operator=(const ScopedRetainedDatBudgetForTest&) = delete;

private:
    std::size_t previousBudget_ = 0;
};

UResourceBundle* RegisterNewHeapBundle(UResourceBundle* nativeBundle, std::shared_ptr<std::string> ownedKey = {});
bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle);
bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle);
void CloseNativeResourceBundle(UResourceBundle* bundle);

}
