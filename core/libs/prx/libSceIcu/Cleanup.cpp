#include "prx/libSceIcu/CleanupInternal.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "ucln.h"
#include <array>
#include <cstdint>
#include <mutex>

namespace {

using GuestCleanupFunc = std::int8_t (APS5_VABI*)();

std::mutex CleanupMutex;
std::array<GuestCleanupFunc, UCLN_COMMON> RegisteredCleanups{};

bool ValidLibraryType(std::int32_t type) {
    return type > UCLN_START && type < UCLN_COMMON;
}

}

namespace Icu {

void RunRegisteredLibraryCleanups() {
    for (std::int32_t type = UCLN_START + 1; type < UCLN_COMMON; ++type) {
        ucln_cleanupOne_nid_postfix(type);
    }
}

}

extern "C" {

void APS5_VABI ucln_registerCleanup_nid_postfix(std::int32_t type, std::int8_t (APS5_VABI* func)()) {
    if (!ValidLibraryType(type)) return;
    const std::lock_guard lock(CleanupMutex);
    RegisteredCleanups[static_cast<std::size_t>(type)] = func;
}

void APS5_VABI ucln_cleanupOne_nid_postfix(std::int32_t type) {
    if (!ValidLibraryType(type)) return;
    GuestCleanupFunc callback = nullptr;
    {
        const std::lock_guard lock(CleanupMutex);
        callback = RegisteredCleanups[static_cast<std::size_t>(type)];
        RegisteredCleanups[static_cast<std::size_t>(type)] = nullptr;
    }
    if (callback) callback();
}

}
