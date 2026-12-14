#pragma once

#include <cstddef>
#include <memory>
#include <string>

struct UResourceBundle;

namespace Icu {

struct SourceBundleState {
    char* version = nullptr;
    std::shared_ptr<std::string> ownedKey;
};

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized = true);
void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset);
SourceBundleState CaptureSourceBundleState(const UResourceBundle* source);
void DetachSharedResourceBundleVersion(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const char* sourceVersion);
void FinalizeDerivedResourceBundle(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const SourceBundleState& sourceState);
void RefreshFailedFillInBundle(
    UResourceBundle* fillIn, const UResourceBundle* source, const SourceBundleState& sourceState);
bool ValidateResourceBundleVersionBeforeGet(const UResourceBundle* bundle, const char* caller);
void RefreshResourceBundleVersion(const UResourceBundle* bundle);
bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle);
bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle);
void CloseNativeResourceBundle(UResourceBundle* bundle);

}
