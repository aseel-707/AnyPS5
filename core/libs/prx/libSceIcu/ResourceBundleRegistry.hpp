#pragma once

struct UResourceBundle;

namespace Icu {

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject);
bool UnregisterResourceBundleHandle(UResourceBundle* bundle, bool& isStackObject);

}
