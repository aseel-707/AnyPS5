#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"

namespace {

struct ErrnoGuard {
    int saved{errno};
    ~ErrnoGuard() { errno = saved; }
};

std::mutex g_slice3ReportMutex;
AsanSlice3Report_nid_no_patch g_slice3LastReport{};

void CopyText(char (&destination)[64], const char* source) {
    if (source == nullptr) {
        destination[0] = '\0';
        return;
    }
    const std::size_t length = std::min<std::size_t>(std::strlen(source), sizeof(destination) - 1);
    std::memcpy(destination, source, length);
    destination[length] = '\0';
}

void RecordSlice3Error(std::uintptr_t addr, std::size_t size, std::uint32_t exp, bool isWrite, bool isExperimental, bool aborted, const char* entryPoint, const char* description) {
    std::lock_guard<std::mutex> lock(g_slice3ReportMutex);
    g_slice3LastReport.sequence += 1;
    g_slice3LastReport.address = addr;
    g_slice3LastReport.accessSize = size;
    g_slice3LastReport.exp = exp;
    g_slice3LastReport.isWrite = isWrite;
    g_slice3LastReport.isExperimental = isExperimental;
    g_slice3LastReport.aborted = aborted;
    CopyText(g_slice3LastReport.entryPoint, entryPoint);
    CopyText(g_slice3LastReport.description, description);
}

bool IsGuestRangeReadable(std::uintptr_t addr, std::size_t size) {
    if (size == 0) return true;
    if (addr == 0 || size > UINTPTR_MAX - addr) return false;

    constexpr int MaxAttempts = 8;
    for (int attempt = 0; attempt < MaxAttempts; ++attempt) {
        const std::uint64_t generationBefore = GuestWriteWatch::GuestWriteWatchReadTrapGeneration_nid_postfix();
        if (GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size)) return true;

        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> trappedRuns;
        GuestWriteWatch::GuestWriteWatchReadTraps_nid_postfix(
            addr, size,
            +[](void* context, std::uintptr_t begin, std::uintptr_t end) {
                if (begin < end) {
                    static_cast<std::vector<std::pair<std::uintptr_t, std::uintptr_t>>*>(context)->emplace_back(begin, end);
                }
            },
            &trappedRuns);

        if (trappedRuns.empty()) {
            if (GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size)) return true;
            if (GuestWriteWatch::GuestWriteWatchReadTrapGeneration_nid_postfix() != generationBefore) continue;
            return false;
        }

        std::sort(trappedRuns.begin(), trappedRuns.end());
        const std::uintptr_t limit = addr + size;
        std::uintptr_t cursor = addr;
        bool gapFailed = false;
        for (const auto& [rawBegin, rawEnd] : trappedRuns) {
            const std::uintptr_t runBegin = std::max(rawBegin, addr);
            const std::uintptr_t runEnd = std::min(rawEnd, limit);
            if (runEnd <= cursor) continue;
            if (runBegin > cursor) {
                if (!GuestReadable_nid_no_patch(reinterpret_cast<const void*>(cursor), static_cast<std::size_t>(runBegin - cursor))) {
                    gapFailed = true;
                    break;
                }
            }
            cursor = std::max(cursor, runEnd);
            if (cursor >= limit) return true;
        }
        if (!gapFailed && cursor < limit) {
            if (!GuestReadable_nid_no_patch(reinterpret_cast<const void*>(cursor), static_cast<std::size_t>(limit - cursor))) {
                gapFailed = true;
            }
        }
        if (!gapFailed) return true;

        if (GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size)) return true;
        if (attempt == 0 || GuestWriteWatch::GuestWriteWatchReadTrapGeneration_nid_postfix() != generationBefore) continue;
        return false;
    }
    return GuestReadable_nid_no_patch(reinterpret_cast<const void*>(addr), size);
}

bool IsGuestRangeWritable(std::uintptr_t addr, std::size_t size) {
    if (size == 0) return true;
    if (addr == 0 || size > UINTPTR_MAX - addr) return false;
    return GuestWritable_nid_no_patch(reinterpret_cast<void*>(addr), size);
}

void CheckExperimentalAccess(std::uintptr_t addr, std::size_t size, std::uint32_t exp, bool isWrite, bool abortOnError, const char* funcName) {
    const ErrnoGuard guard;
    if (size == 0) return;
    bool accessible = false;
    try {
        accessible = isWrite ? IsGuestRangeWritable(addr, size) : IsGuestRangeReadable(addr, size);
    } catch (...) {
        if (!abortOnError) return;
        throw;
    }
    if (accessible) return;
    RecordSlice3Error(addr, size, exp, isWrite, true, abortOnError, funcName, isWrite ? "invalid-write" : "invalid-read");
    if (abortOnError) {
        GuestFault_nid_no_patch(funcName);
    }
}

void ReportAccessViolation(std::uintptr_t addr, std::size_t size, bool isWrite, bool abortOnError, const char* funcName) {
    const ErrnoGuard guard;
    RecordSlice3Error(addr, size, 0, isWrite, false, abortOnError, funcName, isWrite ? "reported-write" : "reported-read");
    if (abortOnError) {
        GuestFault_nid_no_patch(funcName);
    }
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

int APS5_VABI __asan_alloca_poison() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_allocas_unpoison() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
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

void APS5_VABI __asan_exp_load1(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 1, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_load16(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 16, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_load16_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 16, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_load1_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 1, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_load2(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 2, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_load2_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 2, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_load4(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 4, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_load4_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 4, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_load8(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 8, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_load8_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 8, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_loadN(std::uintptr_t addr, std::size_t size, std::uint32_t exp) {
    CheckExperimentalAccess(addr, size, exp, false, true, __func__);
}

void APS5_VABI __asan_exp_loadN_noabort(std::uintptr_t addr, std::size_t size, std::uint32_t exp) {
    CheckExperimentalAccess(addr, size, exp, false, false, __func__);
}

void APS5_VABI __asan_exp_store1(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 1, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_store16(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 16, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_store16_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 16, exp, true, false, __func__);
}

void APS5_VABI __asan_exp_store1_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 1, exp, true, false, __func__);
}

void APS5_VABI __asan_exp_store2(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 2, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_store2_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 2, exp, true, false, __func__);
}

void APS5_VABI __asan_exp_store4(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 4, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_store4_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 4, exp, true, false, __func__);
}

void APS5_VABI __asan_exp_store8(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 8, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_store8_noabort(std::uintptr_t addr, std::uint32_t exp) {
    CheckExperimentalAccess(addr, 8, exp, true, false, __func__);
}

void APS5_VABI __asan_exp_storeN(std::uintptr_t addr, std::size_t size, std::uint32_t exp) {
    CheckExperimentalAccess(addr, size, exp, true, true, __func__);
}

void APS5_VABI __asan_exp_storeN_noabort(std::uintptr_t addr, std::size_t size, std::uint32_t exp) {
    CheckExperimentalAccess(addr, size, exp, true, false, __func__);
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

int APS5_VABI __asan_get_shadow_mapping() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_handle_no_return() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_init() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_init_v5() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_load8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_loadN() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_loadN_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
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

void APS5_VABI __asan_report_load1(std::uintptr_t addr) {
    ReportAccessViolation(addr, 1, false, true, __func__);
}

void APS5_VABI __asan_report_load16(std::uintptr_t addr) {
    ReportAccessViolation(addr, 16, false, true, __func__);
}

void APS5_VABI __asan_report_load16_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 16, false, false, __func__);
}

void APS5_VABI __asan_report_load1_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 1, false, false, __func__);
}

void APS5_VABI __asan_report_load2(std::uintptr_t addr) {
    ReportAccessViolation(addr, 2, false, true, __func__);
}

void APS5_VABI __asan_report_load2_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 2, false, false, __func__);
}

void APS5_VABI __asan_report_load4(std::uintptr_t addr) {
    ReportAccessViolation(addr, 4, false, true, __func__);
}

void APS5_VABI __asan_report_load4_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 4, false, false, __func__);
}

void APS5_VABI __asan_report_load8(std::uintptr_t addr) {
    ReportAccessViolation(addr, 8, false, true, __func__);
}

void APS5_VABI __asan_report_load8_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 8, false, false, __func__);
}

void APS5_VABI __asan_report_load_n(std::uintptr_t addr, std::size_t size) {
    ReportAccessViolation(addr, size, false, true, __func__);
}

void APS5_VABI __asan_report_load_n_noabort(std::uintptr_t addr, std::size_t size) {
    ReportAccessViolation(addr, size, false, false, __func__);
}

int APS5_VABI __asan_report_present() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_report_store1(std::uintptr_t addr) {
    ReportAccessViolation(addr, 1, true, true, __func__);
}

void APS5_VABI __asan_report_store16(std::uintptr_t addr) {
    ReportAccessViolation(addr, 16, true, true, __func__);
}

void APS5_VABI __asan_report_store16_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 16, true, false, __func__);
}

void APS5_VABI __asan_report_store1_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 1, true, false, __func__);
}

void APS5_VABI __asan_report_store2(std::uintptr_t addr) {
    ReportAccessViolation(addr, 2, true, true, __func__);
}

void APS5_VABI __asan_report_store2_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 2, true, false, __func__);
}

void APS5_VABI __asan_report_store4(std::uintptr_t addr) {
    ReportAccessViolation(addr, 4, true, true, __func__);
}

void APS5_VABI __asan_report_store4_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 4, true, false, __func__);
}

void APS5_VABI __asan_report_store8(std::uintptr_t addr) {
    ReportAccessViolation(addr, 8, true, true, __func__);
}

void APS5_VABI __asan_report_store8_noabort(std::uintptr_t addr) {
    ReportAccessViolation(addr, 8, true, false, __func__);
}

void APS5_VABI __asan_report_store_n(std::uintptr_t addr, std::size_t size) {
    ReportAccessViolation(addr, size, true, true, __func__);
}

void APS5_VABI __asan_report_store_n_noabort(std::uintptr_t addr, std::size_t size) {
    ReportAccessViolation(addr, size, true, false, __func__);
}

int APS5_VABI __asan_set_error_report_callback() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_00() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_01() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_02() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_03() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_04() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_05() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_06() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_07() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_f1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_f2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_f3() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_f5() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_set_shadow_f8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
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

int APS5_VABI __asan_store1() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store16() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store16_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store1_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store2_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store4() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store4_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_store8_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_storeN() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_storeN_noabort() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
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

int APS5_VABI __asan_version_mismatch_check_v6() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_version_mismatch_check_v7() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI __asan_version_mismatch_check_v8() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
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

bool AsanSlice3LastReport_nid_no_patch(AsanSlice3Report_nid_no_patch* out) {
    if (out == nullptr) return false;
    AsanSlice3Report_nid_no_patch snapshot{};
    {
        std::lock_guard<std::mutex> lock(g_slice3ReportMutex);
        if (g_slice3LastReport.sequence == 0) return false;
        snapshot = g_slice3LastReport;
    }
    if (!GuestCopyOut_nid_no_patch(out, &snapshot, sizeof(snapshot))) {
        GuestFault_nid_no_patch(__func__);
    }
    return true;
}

void AsanSlice3ResetReport_nid_no_patch() {
    std::lock_guard<std::mutex> lock(g_slice3ReportMutex);
    g_slice3LastReport = {};
}

}
