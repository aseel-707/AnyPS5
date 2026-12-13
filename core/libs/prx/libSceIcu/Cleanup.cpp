#include "prx/libSceIcu/CleanupInternal.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "ucln.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>

namespace {

using GuestCleanupFunc = std::int8_t (APS5_VABI*)();

struct CleanupSlot {
    GuestCleanupFunc func = nullptr;
    std::uint64_t generation = 0;
    bool inProgress = false;
};

std::mutex CleanupMutex;
std::array<CleanupSlot, UCLN_COMMON> RegisteredCleanups{};

bool ValidLibraryType(std::int32_t type) {
    return type > UCLN_START && type < UCLN_COMMON;
}

void RequireExecutableCallback(GuestCleanupFunc func, const char* caller) {
    if (!func) return;
    if (!GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(func))) {
        throw std::invalid_argument(std::string(caller) + ": non-executable cleanup callback");
    }
}

}

namespace Icu {

void RunRegisteredLibraryCleanups() {
    std::exception_ptr firstException;
    for (std::int32_t type = UCLN_START + 1; type < UCLN_COMMON; ++type) {
        try {
            ucln_cleanupOne_nid_postfix(type);
        } catch (...) {
            if (!firstException) firstException = std::current_exception();
        }
    }
    if (firstException) std::rethrow_exception(firstException);
}

}

extern "C" {

void APS5_VABI ucln_registerCleanup_nid_postfix(std::int32_t type, std::int8_t (APS5_VABI* func)()) {
    if (!ValidLibraryType(type)) return;
    RequireExecutableCallback(func, __func__);
    const std::lock_guard lock(CleanupMutex);
    auto& slot = RegisteredCleanups[static_cast<std::size_t>(type)];
    slot.func = func;
    slot.inProgress = false;
    ++slot.generation;
}

void APS5_VABI ucln_cleanupOne_nid_postfix(std::int32_t type) {
    if (!ValidLibraryType(type)) return;
    GuestCleanupFunc callback = nullptr;
    std::uint64_t claimedGeneration = 0;
    {
        const std::lock_guard lock(CleanupMutex);
        auto& slot = RegisteredCleanups[static_cast<std::size_t>(type)];
        if (slot.inProgress || !slot.func) return;
        callback = slot.func;
        slot.inProgress = true;
        claimedGeneration = ++slot.generation;
    }
    struct SlotGuard {
        std::size_t index;
        std::uint64_t generation;
        ~SlotGuard() {
            const std::lock_guard lock(CleanupMutex);
            auto& slot = RegisteredCleanups[index];
            if (slot.generation == generation) {
                slot.func = nullptr;
                slot.inProgress = false;
            }
        }
    } guard{static_cast<std::size_t>(type), claimedGeneration};
    RequireExecutableCallback(callback, __func__);
    callback();
}

}
