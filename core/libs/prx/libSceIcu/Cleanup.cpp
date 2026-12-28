#include "prx/libSceIcu/CleanupInternal.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "ucln.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace {

using GuestCleanupFunc = std::int8_t (APS5_VABI*)();

constexpr std::size_t PageBytes = 4096;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() noexcept : saved(errno) {}
    ~ErrnoGuard() noexcept {
        errno = saved;
    }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
};

struct CleanupSlot {
    GuestCleanupFunc func = nullptr;
    std::size_t activeCount = 0;
    std::uint64_t generation = 0;
    std::uint64_t pendingGeneration = 0;
    std::uint64_t selfRegisteredGeneration = 0;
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

std::uintptr_t ResolveCodeTarget(std::uintptr_t address) {
#if defined(__x86_64__) || defined(_M_X64)
    for (int hop = 0; hop < 4; ++hop) {
        std::size_t toRead = 10;
        std::array<std::uint8_t, 10> bytes{};
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(bytes.data(), reinterpret_cast<const void*>(address), toRead)) {
                toRead = std::min<std::size_t>(10, PageBytes - (address % PageBytes));
                if (toRead < 5 || !GuestCopyIn_nid_no_patch(bytes.data(), reinterpret_cast<const void*>(address), toRead)) {
                    break;
                }
            }
        }
        std::size_t offset = 0;
        if (toRead >= 4 && bytes[0] == 0xf3 && bytes[1] == 0x0f && bytes[2] == 0x1e && bytes[3] == 0xfa) {
            offset = 4;
        }
        if (offset + 6 <= toRead && bytes[offset] == 0xff && bytes[offset + 1] == 0x25) {
            std::int32_t disp = 0;
            std::memcpy(&disp, bytes.data() + offset + 2, sizeof(disp));
            const std::uintptr_t slotAddr = address + offset + 6 + static_cast<std::ptrdiff_t>(disp);
            std::uintptr_t target = 0;
            {
                ErrnoGuard guard;
                if (!GuestCopyIn_nid_no_patch(&target, reinterpret_cast<const void*>(slotAddr), sizeof(target))) {
                    break;
                }
            }
            if (target == 0 || target == address) break;
            address = target;
            continue;
        }
        if (offset + 5 <= toRead && bytes[offset] == 0xe9) {
            std::int32_t disp = 0;
            std::memcpy(&disp, bytes.data() + offset + 1, sizeof(disp));
            const std::uintptr_t target = address + offset + 5 + static_cast<std::ptrdiff_t>(disp);
            if (target == 0 || target == address) break;
            address = target;
            continue;
        }
        break;
    }
#endif
    return address;
}

bool IsDisallowedHostCodeAddress(std::uintptr_t address) {
#if defined(__linux__) || defined(__APPLE__)
    Dl_info targetInfo{};
    if (::dladdr(reinterpret_cast<const void*>(address), &targetInfo) == 0 || targetInfo.dli_fbase == nullptr) {
        return true;
    }
    const auto baseOf = [](const void* sym) -> void* {
        const std::uintptr_t symAddr = ResolveCodeTarget(reinterpret_cast<std::uintptr_t>(sym));
        Dl_info info{};
        return (::dladdr(reinterpret_cast<const void*>(symAddr), &info) != 0) ? info.dli_fbase : nullptr;
    };
    static void* const selfBase = baseOf(reinterpret_cast<const void*>(&ValidLibraryType));
    static void* const libcBase = baseOf(reinterpret_cast<const void*>(&GuestExecutableAddress_nid_no_patch));
    static void* const hostCBase = baseOf(reinterpret_cast<const void*>(&std::malloc));
    static void* const hostCxxBase = baseOf(reinterpret_cast<const void*>(&std::terminate));
    if (selfBase != nullptr && targetInfo.dli_fbase == selfBase) return true;
    if (libcBase != nullptr && targetInfo.dli_fbase == libcBase) return true;
    if (hostCBase != nullptr && targetInfo.dli_fbase == hostCBase) return true;
    if (hostCxxBase != nullptr && targetInfo.dli_fbase == hostCxxBase) return true;
    return false;
#elif defined(_WIN32)
    const auto moduleOf = [](std::uintptr_t symAddr) -> HMODULE {
        HMODULE mod = nullptr;
        if (!::GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(symAddr), &mod)) {
            return nullptr;
        }
        return mod;
    };
    const auto resolvedModuleOf = [&](const void* sym) -> HMODULE {
        return moduleOf(ResolveCodeTarget(reinterpret_cast<std::uintptr_t>(sym)));
    };
    const HMODULE targetMod = moduleOf(address);
    if (targetMod == nullptr) return true;
    static const HMODULE mainMod = ::GetModuleHandleA(nullptr);
    static const HMODULE selfMod = resolvedModuleOf(reinterpret_cast<const void*>(&ValidLibraryType));
    static const HMODULE libcMod = resolvedModuleOf(reinterpret_cast<const void*>(&GuestExecutableAddress_nid_no_patch));
    static const HMODULE hostCMod = resolvedModuleOf(reinterpret_cast<const void*>(&std::malloc));
    static const HMODULE hostCxxMod = resolvedModuleOf(reinterpret_cast<const void*>(&std::terminate));
    static const HMODULE kernel32Mod = ::GetModuleHandleA("kernel32.dll");
    static const HMODULE ntdllMod = ::GetModuleHandleA("ntdll.dll");
    if (selfMod != nullptr && targetMod == selfMod) return true;
    if (libcMod != nullptr && targetMod == libcMod) return true;
    if (kernel32Mod != nullptr && targetMod == kernel32Mod) return true;
    if (ntdllMod != nullptr && targetMod == ntdllMod) return true;
    if (hostCMod != nullptr && hostCMod != mainMod && targetMod == hostCMod) return true;
    if (hostCxxMod != nullptr && hostCxxMod != mainMod && targetMod == hostCxxMod) return true;
    return false;
#else
    (void)address;
    return false;
#endif
}

void RequireGuestCleanupCallback(GuestCleanupFunc func, const char* caller) {
    if (!func) return;
    Icu::RequireGuestCodeCallback(reinterpret_cast<std::uintptr_t>(func), caller);
}

void CleanupOneInternal(std::int32_t type, bool runDeferredGlobal, const char* caller) {
    if (!ValidLibraryType(type)) return;
    const auto index = static_cast<std::size_t>(type);
    GuestCleanupFunc callback = nullptr;
    {
        std::unique_lock lock(CleanupMutex);
        if (ThreadTotalActive > 0) {
            auto& slot = RegisteredCleanups[index];
            if (slot.activeCount != ThreadSlotActive[index]) {
                if (slot.func != nullptr) {
                    slot.pendingGeneration = slot.generation;
                }
                return;
            }
            if (!slot.func) return;
            callback = slot.func;
            slot.func = nullptr;
            slot.pendingGeneration = 0;
            ++slot.activeCount;
            ++TotalActiveCleanups;
        } else {
            CleanupCv.wait(lock, [&] {
                return !GlobalResetInProgress &&
                    RegisteredCleanups[index].activeCount == ThreadSlotActive[index];
            });
            auto& slot = RegisteredCleanups[index];
            if (!slot.func) return;
            callback = slot.func;
            slot.func = nullptr;
            slot.pendingGeneration = 0;
            ++slot.activeCount;
            ++TotalActiveCleanups;
        }
    }
    ++ThreadSlotActive[index];
    ++ThreadTotalActive;
    std::exception_ptr callbackException;
    {
        struct SlotGuard {
            std::size_t slotIndex;
            bool released = false;
            ~SlotGuard() {
                if (released) return;
                --ThreadSlotActive[slotIndex];
                --ThreadTotalActive;
                {
                    const std::lock_guard lock(CleanupMutex);
                    auto& slot = RegisteredCleanups[slotIndex];
                    --slot.activeCount;
                    --TotalActiveCleanups;
                    if (slot.activeCount == 0) {
                        slot.pendingGeneration = 0;
                    }
                }
                CleanupCv.notify_all();
            }
        } guard{index};
        for (;;) {
            try {
                RequireGuestCleanupCallback(callback, caller);
                callback();
            } catch (...) {
                if (!callbackException) callbackException = std::current_exception();
            }
            callback = nullptr;
            bool finished = false;
            {
                const std::lock_guard lock(CleanupMutex);
                auto& slot = RegisteredCleanups[index];
                if (slot.pendingGeneration != 0 &&
                    slot.pendingGeneration == slot.generation &&
                    slot.func != nullptr &&
                    slot.activeCount == ThreadSlotActive[index]) {
                    callback = slot.func;
                    slot.func = nullptr;
                    slot.pendingGeneration = 0;
                } else {
                    // ICU's ucln_cleanupOne clears the slot after its callback, so a callback that registers
                    // its own slot again does not survive; a registration from another thread still does.
                    if (slot.selfRegisteredGeneration != 0 && slot.selfRegisteredGeneration == slot.generation) slot.func = nullptr;
                    slot.selfRegisteredGeneration = 0;
                    --slot.activeCount;
                    --TotalActiveCleanups;
                    if (slot.activeCount == 0) {
                        slot.pendingGeneration = 0;
                    }
                    finished = true;
                }
            }
            if (finished) {
                --ThreadSlotActive[index];
                --ThreadTotalActive;
                guard.released = true;
                CleanupCv.notify_all();
                break;
            }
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

std::uintptr_t ResolveGuestCodeTarget(std::uintptr_t address) {
    return ResolveCodeTarget(address);
}

void RequireGuestCodeCallback(std::uintptr_t address, const char* caller) {
    {
        ErrnoGuard guard;
        if (!GuestExecutableAddress_nid_no_patch(address)) GuestFault_nid_no_patch(caller);
    }
    if (IsDisallowedHostCodeAddress(address)) GuestFault_nid_no_patch(caller);
    const std::uintptr_t resolved = ResolveCodeTarget(address);
    if (resolved != address) {
        {
            ErrnoGuard guard;
            if (!GuestExecutableAddress_nid_no_patch(resolved)) GuestFault_nid_no_patch(caller);
        }
        if (IsDisallowedHostCodeAddress(resolved)) GuestFault_nid_no_patch(caller);
    }
}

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
    for (;;) {
        for (std::int32_t type = UCLN_START + 1; type < UCLN_COMMON; ++type) {
            try {
                CleanupOneInternal(type, false, "u_cleanup_nid_postfix");
            } catch (...) {
                if (!firstException) firstException = std::current_exception();
            }
        }
        std::unique_lock lock(CleanupMutex);
        CleanupCv.wait(lock, [] {
            return !GlobalResetInProgress && TotalActiveCleanups == 0;
        });
        GlobalResetInProgress = true;
        PendingConfigurationReset = false;
        PendingResetCallback = nullptr;
        break;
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
    RequireGuestCleanupCallback(func, __func__);
    const std::lock_guard lock(CleanupMutex);
    auto& slot = RegisteredCleanups[static_cast<std::size_t>(type)];
    slot.func = func;
    ++slot.generation;
    slot.pendingGeneration = 0;
    slot.selfRegisteredGeneration = ThreadSlotActive[static_cast<std::size_t>(type)] > 0 ? slot.generation : 0;
}

void APS5_VABI ucln_cleanupOne_nid_postfix(std::int32_t type) {
    if (!ValidLibraryType(type)) APS5_INVALID_ARG_EX;
    CleanupOneInternal(type, true, __func__);
}

}
