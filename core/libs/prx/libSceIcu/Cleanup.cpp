#include "prx/libSceIcu/CleanupInternal.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "ucln.h"
#include <array>
#include <condition_variable>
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
    std::size_t activeCount = 0;
};

std::mutex CleanupMutex;
std::condition_variable CleanupCv;
std::array<CleanupSlot, UCLN_COMMON> RegisteredCleanups{};
std::size_t TotalActiveCleanups = 0;
bool GlobalResetInProgress = false;
bool PendingConfigurationReset = false;
void (*PendingResetCallback)() = nullptr;

thread_local std::array<std::size_t, UCLN_COMMON> ThreadSlotActive{};
thread_local std::size_t ThreadTotalActive = 0;
thread_local std::size_t ThreadGlobalCleanupDepth = 0;

bool ValidLibraryType(std::int32_t type) {
    return type > UCLN_START && type < UCLN_COMMON;
}

void RequireExecutableCallback(GuestCleanupFunc func, const char* caller) {
    if (!func) return;
    if (!GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(func))) {
        throw std::invalid_argument(std::string(caller) + ": non-executable cleanup callback");
    }
}

void CleanupOneInternal(std::int32_t type, bool runDeferredGlobal) {
    if (!ValidLibraryType(type)) return;
    const auto index = static_cast<std::size_t>(type);
    GuestCleanupFunc callback = nullptr;
    {
        std::unique_lock lock(CleanupMutex);
        CleanupCv.wait(lock, [&] {
            return !GlobalResetInProgress &&
                RegisteredCleanups[index].activeCount == ThreadSlotActive[index];
        });
        auto& slot = RegisteredCleanups[index];
        if (!slot.func) return;
        callback = slot.func;
        slot.func = nullptr;
        ++slot.activeCount;
        ++TotalActiveCleanups;
    }
    ++ThreadSlotActive[index];
    ++ThreadTotalActive;
    std::exception_ptr callbackException;
    {
        struct SlotGuard {
            std::size_t slotIndex;
            ~SlotGuard() {
                --ThreadSlotActive[slotIndex];
                --ThreadTotalActive;
                {
                    const std::lock_guard lock(CleanupMutex);
                    --RegisteredCleanups[slotIndex].activeCount;
                    --TotalActiveCleanups;
                }
                CleanupCv.notify_all();
            }
        } guard{index};
        try {
            RequireExecutableCallback(callback, "ucln_cleanupOne_nid_postfix");
            callback();
        } catch (...) {
            callbackException = std::current_exception();
        }
    }
    if (runDeferredGlobal && ThreadTotalActive == 0 && ThreadGlobalCleanupDepth == 0) {
        void (*deferredReset)() = nullptr;
        {
            const std::lock_guard lock(CleanupMutex);
            if (PendingConfigurationReset) {
                PendingConfigurationReset = false;
                deferredReset = PendingResetCallback;
                PendingResetCallback = nullptr;
            }
        }
        if (deferredReset) {
            try {
                Icu::RunGlobalCleanup(deferredReset);
            } catch (...) {
                if (!callbackException) callbackException = std::current_exception();
            }
        }
    }
    if (callbackException) std::rethrow_exception(callbackException);
}

}

namespace Icu {

void RunGlobalCleanup(void (*resetConfiguration)()) {
    if (ThreadTotalActive > 0) {
        const std::lock_guard lock(CleanupMutex);
        PendingConfigurationReset = true;
        PendingResetCallback = resetConfiguration;
        return;
    }
    struct DepthGuard {
        DepthGuard() { ++ThreadGlobalCleanupDepth; }
        ~DepthGuard() { --ThreadGlobalCleanupDepth; }
    } depthGuard;
    std::exception_ptr firstException;
    for (std::int32_t type = UCLN_START + 1; type < UCLN_COMMON; ++type) {
        try {
            CleanupOneInternal(type, false);
        } catch (...) {
            if (!firstException) firstException = std::current_exception();
        }
    }
    {
        std::unique_lock lock(CleanupMutex);
        CleanupCv.wait(lock, [] {
            return !GlobalResetInProgress && TotalActiveCleanups == 0;
        });
        GlobalResetInProgress = true;
        PendingConfigurationReset = false;
        PendingResetCallback = nullptr;
    }
    struct ResetGuard {
        ~ResetGuard() {
            {
                const std::lock_guard lock(CleanupMutex);
                GlobalResetInProgress = false;
            }
            CleanupCv.notify_all();
        }
    } resetGuard;
    if (resetConfiguration) {
        resetConfiguration();
    }
    if (firstException) std::rethrow_exception(firstException);
}

}

extern "C" {

void APS5_VABI ucln_registerCleanup_nid_postfix(std::int32_t type, std::int8_t (APS5_VABI* func)()) {
    if (!ValidLibraryType(type)) return;
    RequireExecutableCallback(func, __func__);
    const std::lock_guard lock(CleanupMutex);
    RegisteredCleanups[static_cast<std::size_t>(type)].func = func;
}

void APS5_VABI ucln_cleanupOne_nid_postfix(std::int32_t type) {
    CleanupOneInternal(type, true);
}

}
