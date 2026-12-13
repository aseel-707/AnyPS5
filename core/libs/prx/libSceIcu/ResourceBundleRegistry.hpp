#pragma once

#include <cstddef>
#include <string>

struct UResourceBundle;

namespace Icu {

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized = true);
void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset);
void RefreshResourceBundleVersion(const UResourceBundle* bundle);
bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle);
bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle);
void CloseNativeResourceBundle(UResourceBundle* bundle);

}
