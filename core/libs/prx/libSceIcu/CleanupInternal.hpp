#pragma once

#include <cstdint>

namespace Icu {

void RunGlobalCleanup(void (*resetConfiguration)());
std::uintptr_t ResolveGuestCodeTarget(std::uintptr_t address);
void RequireGuestCodeCallback(std::uintptr_t address, const char* caller);

}
