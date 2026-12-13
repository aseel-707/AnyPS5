#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <vector>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/mman.h>
#endif
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"

namespace {

constexpr std::size_t kShadowScale = 3;
constexpr std::size_t kShadowGranule = std::size_t{1} << kShadowScale;
constexpr std::size_t kShadowOffset = 0x00007fff8000ULL;
constexpr std::size_t kAllocaRedzoneSize = 32;

class ErrnoGuard {
public:
    ErrnoGuard() noexcept : savedErrno(errno) {}
    ~ErrnoGuard() noexcept { errno = savedErrno; }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;

private:
    int savedErrno;
};

struct AccessErrorRecord {
    std::uintptr_t address;
    std::size_t size;
    bool isWrite;
};

class PoisonMap {
public:
    static constexpr unsigned char kFullPoison = 0xFF;

    void Poison(std::uintptr_t start, std::size_t size) {
        SetRange(start, size, kFullPoison);
    }

    void Unpoison(std::uintptr_t start, std::size_t size) {
        SetRange(start, size, 0);
    }

    void SetPartial(std::uintptr_t start, std::size_t size, unsigned char addressableBytes) {
        SetRange(start, size, addressableBytes);
    }

    std::optional<std::uintptr_t> FirstPoisoned(std::uintptr_t start, std::size_t size) const {
        if (size == 0) return std::nullopt;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return std::nullopt;
        auto it = intervals.lower_bound(start);
        if (it != intervals.begin()) {
            auto prev = std::prev(it);
            if (prev->second.end > start) it = prev;
        }
        for (; it != intervals.end() && it->first < end; ++it) {
            const std::uintptr_t lo = std::max(start, it->first);
            const std::uintptr_t hi = std::min(end, it->second.end);
            if (lo >= hi) continue;
            const unsigned char val = it->second.value;
            if (val >= kShadowGranule) return lo;
            const std::size_t rem = static_cast<std::size_t>(lo & (kShadowGranule - 1));
            if (rem >= val) return lo;
            const std::uintptr_t candidate = lo + (val - rem);
            if (candidate < hi) return candidate;
        }
        return std::nullopt;
    }

private:
    struct PoisonInterval {
        std::uintptr_t end;
        unsigned char value;
    };

    void ClearRange(std::uintptr_t start, std::uintptr_t end) {
        auto it = intervals.lower_bound(start);
        if (it != intervals.begin()) {
            auto prev = std::prev(it);
            if (prev->second.end > start) it = prev;
        }
        while (it != intervals.end() && it->first < end) {
            const std::uintptr_t curStart = it->first;
            const std::uintptr_t curEnd = it->second.end;
            const unsigned char curVal = it->second.value;
            it = intervals.erase(it);
            if (curStart < start) {
                intervals.emplace(curStart, PoisonInterval{start, curVal});
            }
            if (curEnd > end) {
                intervals.emplace(end, PoisonInterval{curEnd, curVal});
                break;
            }
        }
    }

    void SetRange(std::uintptr_t start, std::size_t size, unsigned char value) {
        if (size == 0) return;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return;
        ClearRange(start, end);
        if (value == 0) return;
        std::uintptr_t mergedStart = start;
        std::uintptr_t mergedEnd = end;
        auto it = intervals.lower_bound(mergedStart);
        if (it != intervals.begin()) {
            auto prev = std::prev(it);
            if (prev->second.end == mergedStart && prev->second.value == value) {
                mergedStart = prev->first;
                intervals.erase(prev);
            }
        }
        it = intervals.lower_bound(mergedEnd);
        if (it != intervals.end() && it->first == mergedEnd && it->second.value == value) {
            mergedEnd = it->second.end;
            intervals.erase(it);
        }
        intervals.emplace(mergedStart, PoisonInterval{mergedEnd, value});
    }

    std::map<std::uintptr_t, PoisonInterval> intervals;
};

class RuntimeState {
public:
    void MarkInitialized() noexcept {
        initialized.store(true, std::memory_order_release);
    }

    void PoisonAlloca(std::uintptr_t addr, std::size_t size, const char* funcName) {
        if (addr < kAllocaRedzoneSize || size > UINTPTR_MAX - addr) {
            GuestFault_nid_no_patch(funcName);
        }
        const std::uintptr_t end = addr + size;
        if (end > UINTPTR_MAX - (kAllocaRedzoneSize - 1)) {
            GuestFault_nid_no_patch(funcName);
        }
        const std::uintptr_t alignedEnd =
            (end + (kAllocaRedzoneSize - 1)) & ~static_cast<std::uintptr_t>(kAllocaRedzoneSize - 1);
        if (alignedEnd > UINTPTR_MAX - kAllocaRedzoneSize) {
            GuestFault_nid_no_patch(funcName);
        }
        const std::uintptr_t rightEnd = alignedEnd + kAllocaRedzoneSize;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.Poison(addr - kAllocaRedzoneSize, kAllocaRedzoneSize);
        poisonMap.Unpoison(addr, size);
        poisonMap.Poison(end, rightEnd - end);
    }

    void UnpoisonAllocas(std::uintptr_t top, std::uintptr_t bottom) {
        if (top == 0 || top >= bottom) return;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.Unpoison(top, bottom - top);
    }

    void ApplyShadowBytes(std::uintptr_t shadowAddr, std::size_t shadowSize, unsigned char value, const char* funcName) {
        if (shadowSize == 0) return;
        if (shadowAddr < kShadowOffset || shadowSize > UINTPTR_MAX - shadowAddr) {
            GuestFault_nid_no_patch(funcName);
        }
        const std::uintptr_t shadowRel = shadowAddr - kShadowOffset;
        constexpr std::uintptr_t kMaxShadowRel = UINTPTR_MAX >> kShadowScale;
        if (shadowRel > kMaxShadowRel || shadowSize > kMaxShadowRel - shadowRel) {
            GuestFault_nid_no_patch(funcName);
        }
        const std::uintptr_t appStart = shadowRel << kShadowScale;
        const std::size_t appSize = shadowSize << kShadowScale;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        if (value == 0) {
            poisonMap.Unpoison(appStart, appSize);
        } else if (value < kShadowGranule) {
            poisonMap.SetPartial(appStart, appSize, value);
        } else {
            poisonMap.Poison(appStart, appSize);
        }
    }

    bool IsRangePoisoned(std::uintptr_t addr, std::size_t size) const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        return poisonMap.FirstPoisoned(addr, size).has_value();
    }

    void RecordAccessError(std::uintptr_t addr, std::size_t size, bool isWrite) {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        lastError = AccessErrorRecord{addr, size, isWrite};
        ++errorCount;
    }

private:
    std::atomic<bool> initialized{false};
    mutable std::mutex mutex;
    PoisonMap poisonMap;
    std::optional<AccessErrorRecord> lastError;
    std::uint64_t errorCount = 0;
};

RuntimeState& GetState() {
    static RuntimeState state;
    return state;
}

bool IsGuestRangeReadable(std::uintptr_t addr, std::size_t size) {
    if (GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size)) {
        return true;
    }
    struct TrapRange {
        std::uintptr_t begin;
        std::uintptr_t end;
    };
    std::vector<TrapRange> trappedRuns;
    GuestWriteWatch::GuestWriteWatchReadTraps_nid_postfix(
        addr, size,
        [](void* context, std::uintptr_t runBegin, std::uintptr_t runEnd) {
            static_cast<std::vector<TrapRange>*>(context)->push_back(TrapRange{runBegin, runEnd});
        },
        &trappedRuns);
    if (trappedRuns.empty()) {
        return GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size);
    }
    std::sort(trappedRuns.begin(), trappedRuns.end(),
        [](const TrapRange& lhs, const TrapRange& rhs) { return lhs.begin < rhs.begin; });
    std::uintptr_t cursor = addr;
    const std::uintptr_t end = addr + size;
    for (const auto& run : trappedRuns) {
        if (run.end <= cursor) continue;
        if (run.begin >= end) break;
        if (run.begin > cursor) {
            if (!GuestReadable_nid_no_patch(reinterpret_cast<const void*>(cursor), run.begin - cursor)) {
                return false;
            }
            cursor = run.begin;
        }
        const std::uintptr_t trappedEnd = std::min(end, run.end);
#if defined(__APPLE__) || defined(__linux__)
        while (cursor < trappedEnd) {
            std::uintptr_t protEnd = trappedEnd;
            const int protection = GuestWriteWatch::GuestWriteWatchProtection_nid_postfix(cursor, trappedEnd, &protEnd);
            const std::uintptr_t spanEnd = (protEnd > cursor && protEnd <= trappedEnd) ? protEnd : trappedEnd;
            if (protection < 0 || (protection & PROT_READ) == 0) {
                if (!GuestReadable_nid_no_patch(reinterpret_cast<const void*>(cursor), spanEnd - cursor)) {
                    return false;
                }
            }
            cursor = spanEnd;
        }
#else
        cursor = trappedEnd;
#endif
        if (cursor >= end) return true;
    }
    if (cursor < end) {
        return GuestReadable_nid_no_patch(reinterpret_cast<const void*>(cursor), end - cursor);
    }
    return true;
}

void CheckMemoryAccess(std::uintptr_t addr, std::size_t size, bool isWrite, bool abortOnError, const char* funcName) {
    if (size == 0) return;
    bool valid = addr != 0 && size <= UINTPTR_MAX - addr && !GetState().IsRangePoisoned(addr, size);
    if (valid) {
        ErrnoGuard guard;
        valid = isWrite
            ? GuestWritable_nid_no_patch(reinterpret_cast<void*>(addr), size)
            : IsGuestRangeReadable(addr, size);
    }
    if (!valid) {
        GetState().RecordAccessError(addr, size, isWrite);
        if (abortOnError) {
            GuestFault_nid_no_patch(funcName);
        }
    }
}

void SetShadowBytes(std::uintptr_t addr, std::size_t size, unsigned char value, const char* funcName) {
    GetState().ApplyShadowBytes(addr, size, value, funcName);
}

}

extern "C" {

int APS5_VABI __asan_addr_is_in_fake_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_address_is_poisoned() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_after_dynamic_init() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_aligned_alloc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_alloca_poison(std::uintptr_t addr, std::size_t size) {
    GetState().PoisonAlloca(addr, size, __func__);
}

void APS5_VABI __asan_allocas_unpoison(std::uintptr_t top, std::uintptr_t bottom) {
    GetState().UnpoisonAllocas(top, bottom);
}

int APS5_VABI __asan_before_dynamic_init() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_calloc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_current_error_report() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_current_error_report_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_describe_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_destroy_fake_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_load8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_loadN() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_loadN_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_store8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_storeN() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_exp_storeN_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_free() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_alloc_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_current_fake_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_free_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_access_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_access_type() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_bp() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_description() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_pc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_get_report_sp() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_get_shadow_mapping(std::size_t* shadowScale, std::size_t* shadowOffset) {
    if (shadowScale == nullptr || shadowOffset == nullptr) {
        GuestFault_nid_no_patch(__func__);
    }
    ErrnoGuard guard;
    if (!GuestWritable_nid_no_patch(shadowScale, sizeof(std::size_t)) ||
        !GuestWritable_nid_no_patch(shadowOffset, sizeof(std::size_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    const std::size_t scale = kShadowScale;
    const std::size_t offset = kShadowOffset;
    if (!GuestCopyOut_nid_no_patch(shadowScale, &scale, sizeof(scale)) ||
        !GuestCopyOut_nid_no_patch(shadowOffset, &offset, sizeof(offset))) {
        GuestFault_nid_no_patch(__func__);
    }
}

int APS5_VABI __asan_handle_no_return() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_init() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_init_v5() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_load1(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 1, false, true, __func__);
}

void APS5_VABI __asan_load16(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 16, false, true, __func__);
}

void APS5_VABI __asan_load16_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 16, false, false, __func__);
}

void APS5_VABI __asan_load1_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 1, false, false, __func__);
}

void APS5_VABI __asan_load2(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 2, false, true, __func__);
}

void APS5_VABI __asan_load2_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 2, false, false, __func__);
}

void APS5_VABI __asan_load4(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 4, false, true, __func__);
}

void APS5_VABI __asan_load4_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 4, false, false, __func__);
}

void APS5_VABI __asan_load8(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 8, false, true, __func__);
}

void APS5_VABI __asan_load8_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 8, false, false, __func__);
}

void APS5_VABI __asan_loadN(std::uintptr_t addr, std::size_t size) {
    CheckMemoryAccess(addr, size, false, true, __func__);
}

void APS5_VABI __asan_loadN_noabort(std::uintptr_t addr, std::size_t size) {
    CheckMemoryAccess(addr, size, false, false, __func__);
}

int APS5_VABI __asan_load_cxx_array_cookie() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_locate_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_malloc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_malloc_stats() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_malloc_usable_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_memalign() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_memcpy() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_memmove() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_memset() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_option_detect_stack_use_after_return() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_poison_cxx_array_cookie() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_poison_intra_object_redzone() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_poison_memory_region() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_poison_stack_memory() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_posix_memalign() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_print_accumulated_stats() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_realloc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_reallocalign() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_region_is_poisoned() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_register_elf_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_register_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_register_image_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_error() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load_n() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_load_n_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store_n() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_exp_store_n_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load_n() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_load_n_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_present() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store_n() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_report_store_n_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_error_report_callback() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_set_shadow_00(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x00, __func__);
}

void APS5_VABI __asan_set_shadow_01(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x01, __func__);
}

void APS5_VABI __asan_set_shadow_02(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x02, __func__);
}

void APS5_VABI __asan_set_shadow_03(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x03, __func__);
}

void APS5_VABI __asan_set_shadow_04(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x04, __func__);
}

void APS5_VABI __asan_set_shadow_05(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x05, __func__);
}

void APS5_VABI __asan_set_shadow_06(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x06, __func__);
}

void APS5_VABI __asan_set_shadow_07(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0x07, __func__);
}

void APS5_VABI __asan_set_shadow_f1(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0xf1, __func__);
}

void APS5_VABI __asan_set_shadow_f2(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0xf2, __func__);
}

void APS5_VABI __asan_set_shadow_f3(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0xf3, __func__);
}

void APS5_VABI __asan_set_shadow_f5(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0xf5, __func__);
}

void APS5_VABI __asan_set_shadow_f8(std::uintptr_t addr, std::size_t size) {
    SetShadowBytes(addr, size, 0xf8, __func__);
}

int APS5_VABI __asan_stack_free_0() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_10() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_3() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_5() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_6() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_7() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_free_9() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_0() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_10() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_3() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_5() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_6() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_7() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_9() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_0() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_10() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_3() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_5() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_6() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_7() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_stack_malloc_always_9() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_store1(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 1, true, true, __func__);
}

void APS5_VABI __asan_store16(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 16, true, true, __func__);
}

void APS5_VABI __asan_store16_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 16, true, false, __func__);
}

void APS5_VABI __asan_store1_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 1, true, false, __func__);
}

void APS5_VABI __asan_store2(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 2, true, true, __func__);
}

void APS5_VABI __asan_store2_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 2, true, false, __func__);
}

void APS5_VABI __asan_store4(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 4, true, true, __func__);
}

void APS5_VABI __asan_store4_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 4, true, false, __func__);
}

void APS5_VABI __asan_store8(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 8, true, true, __func__);
}

void APS5_VABI __asan_store8_noabort(std::uintptr_t addr) {
    CheckMemoryAccess(addr, 8, true, false, __func__);
}

void APS5_VABI __asan_storeN(std::uintptr_t addr, std::size_t size) {
    CheckMemoryAccess(addr, size, true, true, __func__);
}

void APS5_VABI __asan_storeN_noabort(std::uintptr_t addr, std::size_t size) {
    CheckMemoryAccess(addr, size, true, false, __func__);
}

int APS5_VABI __asan_unpoison_intra_object_redzone() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_unpoison_memory_region() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_unpoison_stack_memory() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_unregister_elf_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_unregister_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_unregister_image_globals() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_update_allocation_context() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_version_mismatch_check_v6() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_version_mismatch_check_v7() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_version_mismatch_check_v8() {
    GetState().MarkInitialized();
}

int APS5_VABI __sancov_default_options() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_annotate_contiguous_container() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_annotate_double_ended_contiguous_container() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_contiguous_container_find_bad_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_cov_dump() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_cov_trace_pc_guard() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_cov_trace_pc_guard_init() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_double_ended_contiguous_container_find_bad_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_dump_coverage() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_dump_trace_pc_guard_coverage() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_finish_switch_fiber() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_free_hook() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_allocated_begin() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_allocated_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_allocated_size_fast() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_current_allocated_bytes() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_estimated_allocated_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_free_bytes() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_heap_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_ownership() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_report_path() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_get_unmapped_bytes() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_malloc_hook() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_print_stack_trace() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_ptr_cmp() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_ptr_sub() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_purge_allocator() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_sandbox_on_notify() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_set_death_callback() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_set_report_fd() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_set_report_path() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_start_switch_fiber() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_symbolize_global() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_symbolize_pc() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_load16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_load32() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_load64() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_store16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_store32() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_unaligned_store64() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_verify_contiguous_container() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __sanitizer_verify_double_ended_contiguous_container() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_current_error_report() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_current_error_report_size() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_default_options() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_get_current_report_data() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_add_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_add_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_alignment_assumption() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_alignment_assumption_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_builtin_unreachable() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_divrem_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_divrem_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_dynamic_type_cache_miss() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_dynamic_type_cache_miss_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_float_cast_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_float_cast_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_function_type_mismatch() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_function_type_mismatch_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_function_type_mismatch_v1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_function_type_mismatch_v1_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_implicit_conversion() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_implicit_conversion_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_invalid_builtin() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_invalid_builtin_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_load_invalid_value() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_load_invalid_value_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_missing_return() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_mul_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_mul_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_negate_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_negate_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_arg() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_arg_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_return() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_return_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_return_v1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nonnull_return_v1_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nullability_arg() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nullability_arg_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nullability_return_v1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_nullability_return_v1_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_out_of_bounds() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_out_of_bounds_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_pointer_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_pointer_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_shift_out_of_bounds() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_shift_out_of_bounds_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_sub_overflow() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_sub_overflow_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_type_mismatch() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_type_mismatch_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_type_mismatch_v1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_type_mismatch_v1_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_vla_bound_not_positive() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_handle_vla_bound_not_positive_abort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __ubsan_vptr_type_cache() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

}
