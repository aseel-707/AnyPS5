#pragma once

namespace Icu {

void RegisterFormattedValue(const void* value);
void UnregisterFormattedValue(const void* value);
bool IsRegisteredFormattedValue(const void* value);

}
