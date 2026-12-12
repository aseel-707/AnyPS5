#pragma once

struct UResourceBundle;

namespace Icu {

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject);
bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle);

}
