#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#include <execinfo.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr std::size_t MaxBacktraceFrames = 64;
constexpr std::size_t MaxAllocContexts = 4096;
constexpr std::size_t MaxFreeContexts = 4096;
constexpr std::size_t MaxHookedAllocations = 16384;
constexpr std::size_t MaxCoveragePcs = 65536;
constexpr std::size_t MaxGuardsPerInit = 1u << 20;
constexpr std::size_t MaxDumpPcs = 1u << 20;
constexpr std::size_t MaxReportPathLength = 4096;
constexpr std::size_t MaxFormatLength = 4096;
constexpr std::size_t ChunkElements = 256;

struct MallocManagedSizeHeader {
    std::uint16_t size;
    std::uint16_t version;
};
static_assert(sizeof(MallocManagedSizeHeader) == 4);

class ErrnoGuard {
public:
    ErrnoGuard() : savedErrno(errno) {}
    ~ErrnoGuard() { errno = savedErrno; }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;

private:
    int savedErrno;
};

struct StackRecord {
    std::vector<void*> frames;
    std::int32_t threadId = 0;
};

struct ResolvedAddress {
    std::uintptr_t address = 0;
    std::uintptr_t moduleBase = 0;
    std::uintptr_t symbolAddress = 0;
    std::string moduleName;
    std::string symbolName;
    bool hasModule = false;
    bool hasSymbol = false;
};

struct FiberState {
    const void* currentBottom = nullptr;
    std::size_t currentSize = 0;
    const void* nextBottom = nullptr;
    std::size_t nextSize = 0;
    bool switching = false;
    std::uintptr_t token = 0;
};

struct SanitizerRuntimeState {
    std::mutex mutex;
    std::unordered_map<std::uintptr_t, StackRecord> allocStacks;
    std::unordered_map<std::uintptr_t, StackRecord> freeStacks;
    std::unordered_map<std::uintptr_t, std::size_t> hookedAllocations;
    std::unordered_set<std::uint32_t> tracedGuardIds;
    std::vector<std::uintptr_t> tracedPcs;
    std::uint32_t nextGuardId = 1;
    std::uint64_t mallocHookCount = 0;
    std::uint64_t freeHookCount = 0;
    std::uint64_t coverageDumpCount = 0;
    std::uint64_t ptrCompareCount = 0;
    std::uint64_t ptrCompareMismatchCount = 0;
    std::uint64_t ptrSubCount = 0;
    std::uint64_t ptrSubMismatchCount = 0;
    std::uint64_t reportWriteFailureCount = 0;
    std::string reportPath{"stderr"};
};

SanitizerRuntimeState& RuntimeState() {
    static auto* state = new SanitizerRuntimeState();
    return *state;
}

std::atomic<std::int32_t>& NextThreadId() {
    static auto* counter = new std::atomic<std::int32_t>(1);
    return *counter;
}

std::int32_t CurrentThreadId() {
    thread_local std::int32_t tid = NextThreadId().fetch_add(1, std::memory_order_relaxed);
    return tid;
}

thread_local FiberState gFiberState{};

std::vector<void*> CaptureCurrentStack(std::size_t skipFrames) {
    void* rawFrames[MaxBacktraceFrames] = {};
    int captured = 0;
#if defined(__linux__) || defined(__APPLE__)
    captured = backtrace(rawFrames, static_cast<int>(MaxBacktraceFrames));
#elif defined(_WIN32)
    captured = static_cast<int>(CaptureStackBackTrace(0, static_cast<DWORD>(MaxBacktraceFrames), rawFrames, nullptr));
#endif
    std::vector<void*> frames;
    if (captured <= 0) return frames;
    const std::size_t start = std::min(skipFrames, static_cast<std::size_t>(captured));
    frames.reserve(static_cast<std::size_t>(captured) - start);
    for (std::size_t index = start; index < static_cast<std::size_t>(captured); ++index) {
        if (rawFrames[index] != nullptr) frames.push_back(rawFrames[index]);
    }
    return frames;
}

std::string ModuleBasename(const char* path) {
    if (path == nullptr || *path == '\0') return {};
    const std::string_view view(path);
    const std::size_t slash = view.find_last_of("/\\");
    if (slash == std::string_view::npos) return std::string(view);
    return std::string(view.substr(slash + 1));
}

ResolvedAddress ResolveHostAddress(const void* address) {
    ResolvedAddress resolved{};
    resolved.address = reinterpret_cast<std::uintptr_t>(address);
    if (address == nullptr) return resolved;
#if defined(__linux__) || defined(__APPLE__)
    Dl_info info{};
    if (dladdr(address, &info) != 0) {
        if (info.dli_fname != nullptr) {
            resolved.moduleName = ModuleBasename(info.dli_fname);
            resolved.moduleBase = reinterpret_cast<std::uintptr_t>(info.dli_fbase);
            resolved.hasModule = !resolved.moduleName.empty();
        }
        if (info.dli_sname != nullptr) {
            resolved.symbolName = info.dli_sname;
            resolved.symbolAddress = reinterpret_cast<std::uintptr_t>(info.dli_saddr);
            resolved.hasSymbol = true;
        }
    }
#elif defined(_WIN32)
    HMODULE module = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module) != 0 && module != nullptr) {
        char pathBuffer[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameA(module, pathBuffer, MAX_PATH);
        if (length > 0 && length < MAX_PATH) {
            pathBuffer[length] = '\0';
            resolved.moduleName = ModuleBasename(pathBuffer);
            resolved.moduleBase = reinterpret_cast<std::uintptr_t>(module);
            resolved.hasModule = !resolved.moduleName.empty();
        }
    }
#endif
    return resolved;
}

void ReportOutputFailure(const char* detail, const std::string& target) {
    std::fprintf(stderr, "libSceAddressSanitizer: report output failed (%s): %s\n", detail, target.c_str());
    std::fflush(stderr);
}

void WriteReportOutput(const std::string& text) {
    if (text.empty()) return;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        path = RuntimeState().reportPath;
    }
    if (path == "stdout") {
        const bool writeOk = std::fwrite(text.data(), 1, text.size(), stdout) == text.size();
        const bool flushOk = std::fflush(stdout) == 0;
        if (!writeOk || !flushOk) {
            {
                std::lock_guard<std::mutex> lock(RuntimeState().mutex);
                ++RuntimeState().reportWriteFailureCount;
            }
            ReportOutputFailure("stdout write/flush", path);
        }
        return;
    }
    if (path.empty() || path == "stderr") {
        const bool writeOk = std::fwrite(text.data(), 1, text.size(), stderr) == text.size();
        const bool flushOk = std::fflush(stderr) == 0;
        if (!writeOk || !flushOk) {
            std::lock_guard<std::mutex> lock(RuntimeState().mutex);
            ++RuntimeState().reportWriteFailureCount;
        }
        return;
    }
    std::filesystem::path native;
    if (ResolvePathError_nid_no_patch(path.c_str(), native, false, false) != 0) {
        {
            std::lock_guard<std::mutex> lock(RuntimeState().mutex);
            ++RuntimeState().reportWriteFailureCount;
        }
        ReportOutputFailure("resolve guest path", path);
        return;
    }
#if defined(_WIN32)
    std::FILE* file = _wfopen(native.c_str(), L"ab");
#else
    std::FILE* file = std::fopen(native.c_str(), "ab");
#endif
    if (file == nullptr) {
        {
            std::lock_guard<std::mutex> lock(RuntimeState().mutex);
            ++RuntimeState().reportWriteFailureCount;
        }
        ReportOutputFailure("open", path);
        return;
    }
    const bool writeOk = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    const bool flushOk = std::fflush(file) == 0;
    const bool closeOk = std::fclose(file) == 0;
    if (!writeOk || !flushOk || !closeOk) {
        {
            std::lock_guard<std::mutex> lock(RuntimeState().mutex);
            ++RuntimeState().reportWriteFailureCount;
        }
        ReportOutputFailure("write/flush/close", path);
    }
}

std::string FormatHex(std::uintptr_t value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(value));
    return std::string(buffer);
}

std::string FormatSymbolizedPc(const ResolvedAddress& resolved, const std::string& format) {
    std::string output;
    output.reserve(format.size() + 64);
    const std::string moduleName = resolved.hasModule ? resolved.moduleName : "<unknown module>";
    const std::uintptr_t moduleOffset = resolved.hasModule && resolved.address >= resolved.moduleBase
        ? resolved.address - resolved.moduleBase
        : resolved.address;
    const std::string symbolName = resolved.hasSymbol ? resolved.symbolName : "<unknown>";
    const std::uintptr_t symbolOffset = resolved.hasSymbol && resolved.address >= resolved.symbolAddress
        ? resolved.address - resolved.symbolAddress
        : 0;
    for (std::size_t index = 0; index < format.size(); ++index) {
        if (format[index] != '%' || index + 1 >= format.size()) {
            output.push_back(format[index]);
            continue;
        }
        const char spec = format[++index];
        switch (spec) {
            case '%':
                output.push_back('%');
                break;
            case 'p':
                output += FormatHex(resolved.address);
                break;
            case 'm':
                output += moduleName;
                break;
            case 'o':
                output += FormatHex(moduleOffset);
                break;
            case 'f':
                output += symbolName;
                break;
            case 'q':
                output += FormatHex(symbolOffset);
                break;
            case 's':
                output.push_back('?');
                break;
            case 'l':
            case 'c':
                output.push_back('0');
                break;
            case 'F':
                if (resolved.hasSymbol) {
                    output += "in ";
                    output += resolved.symbolName;
                }
                break;
            case 'S':
            case 'L':
            case 'M':
                output.push_back('(');
                output += moduleName;
                output.push_back('+');
                output += FormatHex(moduleOffset);
                output.push_back(')');
                break;
            default:
                output.push_back('%');
                output.push_back(spec);
                break;
        }
    }
    return output;
}

std::string FormatSymbolizedGlobal(const ResolvedAddress& resolved, const std::string& format) {
    std::string output;
    output.reserve(format.size() + 64);
    const std::string moduleName = resolved.hasModule ? resolved.moduleName : "<unknown module>";
    const std::uintptr_t moduleOffset = resolved.hasModule && resolved.address >= resolved.moduleBase
        ? resolved.address - resolved.moduleBase
        : resolved.address;
    const std::string globalName = resolved.hasSymbol ? resolved.symbolName : "<unknown>";
    for (std::size_t index = 0; index < format.size(); ++index) {
        if (format[index] != '%' || index + 1 >= format.size()) {
            output.push_back(format[index]);
            continue;
        }
        const char spec = format[++index];
        switch (spec) {
            case '%':
                output.push_back('%');
                break;
            case 'g':
                output += globalName;
                break;
            case 'p':
                output += FormatHex(resolved.address);
                break;
            case 'm':
                output += moduleName;
                break;
            case 'o':
                output += FormatHex(moduleOffset);
                break;
            case 's':
                output.push_back('?');
                break;
            case 'l':
                output.push_back('0');
                break;
            default:
                output.push_back('%');
                output.push_back(spec);
                break;
        }
    }
    return output;
}

bool TryQueryHeapStatsFast(MallocManagedSize& stats) {
    stats = {};
    stats.size = sizeof(MallocManagedSize);
    stats.version = 1;
    try {
        return ApplicationHeapStatsFast_nid_no_patch(&stats) == 0;
    } catch (...) {
        return false;
    }
}

bool FindTrackedAllocationBase(const std::unordered_map<std::uintptr_t, std::size_t>& allocations,
                               std::uintptr_t address,
                               std::uintptr_t& baseOut) {
    const auto exact = allocations.find(address);
    if (exact != allocations.end()) {
        baseOut = exact->first;
        return true;
    }
    bool hasOnePast = false;
    std::uintptr_t onePastBase = 0;
    for (const auto& entry : allocations) {
        const std::uintptr_t base = entry.first;
        const std::size_t size = entry.second;
        if (address >= base) {
            const std::uintptr_t delta = address - base;
            if (delta < size) {
                baseOut = base;
                return true;
            }
            if (delta == size && !hasOnePast) {
                hasOnePast = true;
                onePastBase = base;
            }
        }
    }
    if (hasOnePast) {
        baseOut = onePastBase;
        return true;
    }
    return false;
}

void CheckPointerPair(const volatile void* a, const volatile void* b, bool isSub) {
    const auto addrA = reinterpret_cast<std::uintptr_t>(a);
    const auto addrB = reinterpret_cast<std::uintptr_t>(b);
    bool mismatch = false;
    std::uintptr_t baseA = 0;
    std::uintptr_t baseB = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        if (isSub) {
            ++RuntimeState().ptrSubCount;
        } else {
            ++RuntimeState().ptrCompareCount;
        }
        if (addrA != addrB && addrA != 0 && addrB != 0) {
            const bool foundA = FindTrackedAllocationBase(RuntimeState().hookedAllocations, addrA, baseA);
            const bool foundB = FindTrackedAllocationBase(RuntimeState().hookedAllocations, addrB, baseB);
            if (foundA && foundB && baseA != baseB) {
                mismatch = true;
                if (isSub) {
                    ++RuntimeState().ptrSubMismatchCount;
                } else {
                    ++RuntimeState().ptrCompareMismatchCount;
                }
            }
        }
    }
    if (mismatch) {
        char buffer[160] = {};
        std::snprintf(buffer, sizeof(buffer),
                      "ERROR: AddressSanitizer: invalid-pointer-pair: 0x%llx 0x%llx\n",
                      static_cast<unsigned long long>(addrA),
                      static_cast<unsigned long long>(addrB));
        WriteReportOutput(buffer);
    }
}

void DumpTracePcGuardCoverageImpl() {
    std::vector<std::uintptr_t> pcs;
    std::uint64_t dumpIndex = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        pcs = RuntimeState().tracedPcs;
        dumpIndex = ++RuntimeState().coverageDumpCount;
    }
    char header[128] = {};
    std::snprintf(header, sizeof(header),
                  "SanitizerCoverage: dump #%llu: %zu PCs\n",
                  static_cast<unsigned long long>(dumpIndex),
                  pcs.size());
    std::string report(header);
    for (std::uintptr_t pc : pcs) {
        report += "  ";
        report += FormatHex(pc);
        report.push_back('\n');
    }
    WriteReportOutput(report);
}

std::size_t QueryStackRecord(const std::unordered_map<std::uintptr_t, StackRecord>& table,
                             void* addr,
                             void** trace,
                             std::size_t size,
                             std::int32_t* threadId,
                             const char* funcName) {
    if (size > 0 && trace == nullptr) GuestFault_nid_no_patch(funcName);
    if (threadId != nullptr && !GuestWritable_nid_no_patch(threadId, sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (size > 0) {
        const std::size_t probeCount = std::min(size, MaxBacktraceFrames);
        if (!GuestWritable_nid_no_patch(trace, probeCount * sizeof(void*))) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    StackRecord record{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        const auto it = table.find(reinterpret_cast<std::uintptr_t>(addr));
        if (it != table.end()) {
            record = it->second;
            found = true;
        }
    }
    if (!found) return 0;
    if (threadId != nullptr) {
        if (!GuestCopyOut_nid_no_patch(threadId, &record.threadId, sizeof(std::int32_t))) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (size == 0 || record.frames.empty()) return 0;
    const std::size_t count = std::min(size, record.frames.size());
    if (!GuestCopyOut_nid_no_patch(trace, record.frames.data(), count * sizeof(void*))) {
        GuestFault_nid_no_patch(funcName);
    }
    return count;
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

std::size_t APS5_VABI __asan_get_alloc_stack(void* addr, void** trace, std::size_t size, std::int32_t* threadId) {
    ErrnoGuard errnoGuard;
    return QueryStackRecord(RuntimeState().allocStacks, addr, trace, size, threadId, __func__);
}

int APS5_VABI __asan_get_current_fake_stack() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

std::size_t APS5_VABI __asan_get_free_stack(void* addr, void** trace, std::size_t size, std::int32_t* threadId) {
    ErrnoGuard errnoGuard;
    return QueryStackRecord(RuntimeState().freeStacks, addr, trace, size, threadId, __func__);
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

int APS5_VABI __asan_malloc_stats(void* stats) {
    ErrnoGuard errnoGuard;
    if (stats == nullptr) GuestFault_nid_no_patch(__func__);
    MallocManagedSizeHeader header{};
    if (!GuestCopyIn_nid_no_patch(&header, stats, sizeof(header))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (header.size != sizeof(MallocManagedSize) || header.version != 1) {
        return 1;
    }
    MallocManagedSize localStats{};
    if (!GuestCopyIn_nid_no_patch(&localStats, stats, sizeof(MallocManagedSize))) {
        GuestFault_nid_no_patch(__func__);
    }
    const int result = ApplicationHeapStats_nid_no_patch(&localStats);
    if (result == 0 && !GuestCopyOut_nid_no_patch(stats, &localStats, sizeof(MallocManagedSize))) {
        GuestFault_nid_no_patch(__func__);
    }
    return result;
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

int __asan_option_detect_stack_use_after_return = 0;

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

void APS5_VABI __asan_print_accumulated_stats() {
    ErrnoGuard errnoGuard;
    MallocManagedSize heapStats{};
    const bool hasHeapStats = TryQueryHeapStatsFast(heapStats);
    std::uint64_t mallocHooks = 0;
    std::uint64_t freeHooks = 0;
    std::size_t trackedAllocs = 0;
    std::size_t tracedPcs = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        mallocHooks = RuntimeState().mallocHookCount;
        freeHooks = RuntimeState().freeHookCount;
        trackedAllocs = RuntimeState().hookedAllocations.size();
        tracedPcs = RuntimeState().tracedPcs.size();
    }
    const std::size_t unmappedBytes = hasHeapStats && heapStats.maxSystemSize > heapStats.currentSystemSize
        ? heapStats.maxSystemSize - heapStats.currentSystemSize
        : 0;
    char buffer[512] = {};
    std::snprintf(buffer, sizeof(buffer),
                  "Stats: %zuM malloced (%zuM system, %zuM unmapped)\n"
                  "Stats: hooks: %llu mallocs, %llu frees, %zu live, %zu coverage PCs\n",
                  hasHeapStats ? heapStats.currentInuseSize / (1024u * 1024u) : 0u,
                  hasHeapStats ? heapStats.currentSystemSize / (1024u * 1024u) : 0u,
                  unmappedBytes / (1024u * 1024u),
                  static_cast<unsigned long long>(mallocHooks),
                  static_cast<unsigned long long>(freeHooks),
                  trackedAllocs,
                  tracedPcs);
    WriteReportOutput(buffer);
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

int APS5_VABI __asan_update_allocation_context(void* addr) {
    ErrnoGuard errnoGuard;
    if (addr == nullptr || !GuestReadable_nid_no_patch(addr, 1)) return 0;
    StackRecord record{};
    record.frames = CaptureCurrentStack(1);
    record.threadId = CurrentThreadId();
    std::lock_guard<std::mutex> lock(RuntimeState().mutex);
    if (RuntimeState().allocStacks.size() >= MaxAllocContexts &&
        RuntimeState().allocStacks.find(reinterpret_cast<std::uintptr_t>(addr)) == RuntimeState().allocStacks.end()) {
        RuntimeState().allocStacks.erase(RuntimeState().allocStacks.begin());
    }
    RuntimeState().allocStacks[reinterpret_cast<std::uintptr_t>(addr)] = std::move(record);
    return 1;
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

const char* APS5_VABI __sancov_default_options() {
    ErrnoGuard errnoGuard;
    return "";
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

void APS5_VABI __sanitizer_cov_dump() {
    ErrnoGuard errnoGuard;
    DumpTracePcGuardCoverageImpl();
}

void APS5_VABI __sanitizer_cov_trace_pc_guard(std::uint32_t* guard) {
    ErrnoGuard errnoGuard;
    if (guard == nullptr) GuestFault_nid_no_patch(__func__);
    std::uint32_t guardId = 0;
    if (!GuestCopyIn_nid_no_patch(&guardId, guard, sizeof(std::uint32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (guardId == 0) return;
    const auto callerPc = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    std::lock_guard<std::mutex> lock(RuntimeState().mutex);
    if (RuntimeState().tracedGuardIds.find(guardId) != RuntimeState().tracedGuardIds.end()) {
        return;
    }
    if (RuntimeState().tracedPcs.size() < MaxCoveragePcs) {
        RuntimeState().tracedGuardIds.insert(guardId);
        RuntimeState().tracedPcs.push_back(callerPc);
    }
}

void APS5_VABI __sanitizer_cov_trace_pc_guard_init(std::uint32_t* start, std::uint32_t* stop) {
    ErrnoGuard errnoGuard;
    if (start == stop) return;
    const auto startAddr = reinterpret_cast<std::uintptr_t>(start);
    const auto stopAddr = reinterpret_cast<std::uintptr_t>(stop);
    if (start == nullptr || stop == nullptr || stopAddr < startAddr ||
        ((stopAddr - startAddr) % sizeof(std::uint32_t)) != 0) {
        GuestFault_nid_no_patch(__func__);
    }
    const std::size_t totalGuards = (stopAddr - startAddr) / sizeof(std::uint32_t);
    if (totalGuards > MaxGuardsPerInit) GuestFault_nid_no_patch(__func__);
    std::uint32_t firstGuard = 0;
    if (!GuestCopyIn_nid_no_patch(&firstGuard, start, sizeof(std::uint32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (firstGuard != 0) return;
    std::uint32_t baseGuardId = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        baseGuardId = RuntimeState().nextGuardId;
        std::uint32_t nextId = baseGuardId;
        for (std::size_t index = 0; index < totalGuards; ++index) {
            if (++nextId == 0) nextId = 1;
        }
        RuntimeState().nextGuardId = nextId;
    }
    const std::uint32_t firstId = baseGuardId == 0 ? 1u : baseGuardId;
    std::uint32_t currentId = firstId + 1;
    if (currentId == 0) currentId = 1;
    std::array<std::uint32_t, ChunkElements> chunk{};
    std::size_t offset = 1;
    while (offset < totalGuards) {
        const std::size_t batch = std::min(ChunkElements, totalGuards - offset);
        for (std::size_t index = 0; index < batch; ++index) {
            if (currentId == 0) currentId = 1;
            chunk[index] = currentId;
            if (++currentId == 0) currentId = 1;
        }
        auto* dest = reinterpret_cast<void*>(startAddr + offset * sizeof(std::uint32_t));
        if (!GuestCopyOut_nid_no_patch(dest, chunk.data(), batch * sizeof(std::uint32_t))) {
            GuestFault_nid_no_patch(__func__);
        }
        offset += batch;
    }
    if (!GuestCopyOut_nid_no_patch(start, &firstId, sizeof(std::uint32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
}

int APS5_VABI __sanitizer_double_ended_contiguous_container_find_bad_address() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __sanitizer_dump_coverage(const std::uintptr_t* pcs, std::uintptr_t len) {
    ErrnoGuard errnoGuard;
    if (len == 0) {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        ++RuntimeState().coverageDumpCount;
        return;
    }
    if (pcs == nullptr || len > MaxDumpPcs ||
        len > std::numeric_limits<std::size_t>::max() / sizeof(std::uintptr_t)) {
        GuestFault_nid_no_patch(__func__);
    }
    const auto baseAddr = reinterpret_cast<std::uintptr_t>(pcs);
    std::array<std::uintptr_t, ChunkElements> chunk{};
    std::vector<std::uintptr_t> nonZeroPcs;
    std::size_t offset = 0;
    const auto total = static_cast<std::size_t>(len);
    while (offset < total) {
        const std::size_t batch = std::min(ChunkElements, total - offset);
        const auto* src = reinterpret_cast<const void*>(baseAddr + offset * sizeof(std::uintptr_t));
        if (!GuestCopyIn_nid_no_patch(chunk.data(), src, batch * sizeof(std::uintptr_t))) {
            GuestFault_nid_no_patch(__func__);
        }
        for (std::size_t index = 0; index < batch; ++index) {
            if (chunk[index] != 0 && nonZeroPcs.size() < MaxCoveragePcs) {
                nonZeroPcs.push_back(chunk[index]);
            }
        }
        offset += batch;
    }
    std::uint64_t dumpIndex = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        dumpIndex = ++RuntimeState().coverageDumpCount;
    }
    char header[128] = {};
    std::snprintf(header, sizeof(header),
                  "SanitizerCoverage: explicit dump #%llu: %zu/%zu PCs\n",
                  static_cast<unsigned long long>(dumpIndex),
                  nonZeroPcs.size(),
                  total);
    std::string report(header);
    for (std::uintptr_t pc : nonZeroPcs) {
        report += "  ";
        report += FormatHex(pc);
        report.push_back('\n');
    }
    WriteReportOutput(report);
}

void APS5_VABI __sanitizer_dump_trace_pc_guard_coverage() {
    ErrnoGuard errnoGuard;
    DumpTracePcGuardCoverageImpl();
}

void APS5_VABI __sanitizer_finish_switch_fiber(void* fakeStackSave, const void** bottomOld, std::size_t* sizeOld) {
    ErrnoGuard errnoGuard;
    (void)fakeStackSave;
    if (bottomOld != nullptr && !GuestWritable_nid_no_patch(bottomOld, sizeof(const void*))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (sizeOld != nullptr && !GuestWritable_nid_no_patch(sizeOld, sizeof(std::size_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    const void* previousBottom = gFiberState.currentBottom;
    const std::size_t previousSize = gFiberState.currentSize;
    if (bottomOld != nullptr && !GuestCopyOut_nid_no_patch(bottomOld, &previousBottom, sizeof(const void*))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (sizeOld != nullptr && !GuestCopyOut_nid_no_patch(sizeOld, &previousSize, sizeof(std::size_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    if (gFiberState.switching) {
        gFiberState.currentBottom = gFiberState.nextBottom;
        gFiberState.currentSize = gFiberState.nextSize;
        gFiberState.nextBottom = nullptr;
        gFiberState.nextSize = 0;
        gFiberState.switching = false;
    }
}

void APS5_VABI __sanitizer_free_hook(const volatile void* ptr) {
    ErrnoGuard errnoGuard;
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    StackRecord freeRecord{};
    if (addr != 0) {
        freeRecord.frames = CaptureCurrentStack(1);
        freeRecord.threadId = CurrentThreadId();
    }
    std::lock_guard<std::mutex> lock(RuntimeState().mutex);
    ++RuntimeState().freeHookCount;
    if (addr == 0) return;
    RuntimeState().hookedAllocations.erase(addr);
    RuntimeState().allocStacks.erase(addr);
    if (RuntimeState().freeStacks.size() >= MaxFreeContexts &&
        RuntimeState().freeStacks.find(addr) == RuntimeState().freeStacks.end()) {
        RuntimeState().freeStacks.erase(RuntimeState().freeStacks.begin());
    }
    RuntimeState().freeStacks[addr] = std::move(freeRecord);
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

const char* APS5_VABI __sanitizer_get_report_path() {
    ErrnoGuard errnoGuard;
    thread_local std::array<char, MaxReportPathLength + 1> snapshot{};
    std::string currentPath;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        currentPath = RuntimeState().reportPath;
    }
    const std::size_t copyLen = std::min(currentPath.size(), MaxReportPathLength);
    std::memcpy(snapshot.data(), currentPath.data(), copyLen);
    snapshot[copyLen] = '\0';
    return snapshot.data();
}

std::size_t APS5_VABI __sanitizer_get_unmapped_bytes() {
    ErrnoGuard errnoGuard;
    MallocManagedSize stats{};
    if (!TryQueryHeapStatsFast(stats)) return 0;
    if (stats.maxSystemSize <= stats.currentSystemSize) return 0;
    return stats.maxSystemSize - stats.currentSystemSize;
}

void APS5_VABI __sanitizer_malloc_hook(const volatile void* ptr, std::size_t size) {
    ErrnoGuard errnoGuard;
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    std::lock_guard<std::mutex> lock(RuntimeState().mutex);
    ++RuntimeState().mallocHookCount;
    if (addr == 0) return;
    RuntimeState().freeStacks.erase(addr);
    if (RuntimeState().hookedAllocations.size() >= MaxHookedAllocations &&
        RuntimeState().hookedAllocations.find(addr) == RuntimeState().hookedAllocations.end()) {
        RuntimeState().hookedAllocations.erase(RuntimeState().hookedAllocations.begin());
    }
    RuntimeState().hookedAllocations[addr] = size;
}

void APS5_VABI __sanitizer_print_stack_trace() {
    ErrnoGuard errnoGuard;
    const std::vector<void*> frames = CaptureCurrentStack(1);
    std::string output;
    if (frames.empty()) {
        output = "    #0 0x0 (<unknown module>)\n";
    } else {
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const ResolvedAddress resolved = ResolveHostAddress(frames[index]);
            char prefix[32] = {};
            std::snprintf(prefix, sizeof(prefix), "    #%zu ", index);
            output += prefix;
            output += FormatSymbolizedPc(resolved, "%p %F %M");
            output.push_back('\n');
        }
    }
    WriteReportOutput(output);
}

void APS5_VABI __sanitizer_ptr_cmp(const volatile void* a, const volatile void* b) {
    ErrnoGuard errnoGuard;
    CheckPointerPair(a, b, false);
}

void APS5_VABI __sanitizer_ptr_sub(const volatile void* a, const volatile void* b) {
    ErrnoGuard errnoGuard;
    CheckPointerPair(a, b, true);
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

void APS5_VABI __sanitizer_set_report_path(const char* path) {
    ErrnoGuard errnoGuard;
    std::string nextPath = "stderr";
    if (path != nullptr) {
        std::string copied;
        if (CopyGuestString_nid_no_patch(path, MaxReportPathLength, copied) != 0) {
            GuestFault_nid_no_patch(__func__);
        }
        nextPath = std::move(copied);
    }
    std::lock_guard<std::mutex> lock(RuntimeState().mutex);
    RuntimeState().reportPath = std::move(nextPath);
}

void APS5_VABI __sanitizer_start_switch_fiber(void** fakeStackSave, const void* bottom, std::size_t size) {
    ErrnoGuard errnoGuard;
    void* savedToken = reinterpret_cast<void*>(gFiberState.token + 1);
    if (fakeStackSave != nullptr) {
        if (!GuestCopyOut_nid_no_patch(fakeStackSave, &savedToken, sizeof(void*))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    ++gFiberState.token;
    gFiberState.nextBottom = bottom;
    gFiberState.nextSize = size;
    gFiberState.switching = true;
}

void APS5_VABI __sanitizer_symbolize_global(void* dataAddr, const char* fmt, char* outBuf, std::size_t outBufSize) {
    ErrnoGuard errnoGuard;
    if (fmt == nullptr) GuestFault_nid_no_patch(__func__);
    std::string format;
    if (CopyGuestString_nid_no_patch(fmt, MaxFormatLength, format) != 0) {
        GuestFault_nid_no_patch(__func__);
    }
    if (outBufSize == 0) return;
    if (outBuf == nullptr) GuestFault_nid_no_patch(__func__);
    const ResolvedAddress resolved = ResolveHostAddress(dataAddr);
    std::string formatted = FormatSymbolizedGlobal(resolved, format);
    if (formatted.size() >= outBufSize) formatted.resize(outBufSize - 1);
    if (!GuestCopyOut_nid_no_patch(outBuf, formatted.c_str(), formatted.size() + 1)) {
        GuestFault_nid_no_patch(__func__);
    }
}

void APS5_VABI __sanitizer_symbolize_pc(void* pc, const char* fmt, char* outBuf, std::size_t outBufSize) {
    ErrnoGuard errnoGuard;
    if (fmt == nullptr) GuestFault_nid_no_patch(__func__);
    std::string format;
    if (CopyGuestString_nid_no_patch(fmt, MaxFormatLength, format) != 0) {
        GuestFault_nid_no_patch(__func__);
    }
    if (outBufSize == 0) return;
    if (outBuf == nullptr) GuestFault_nid_no_patch(__func__);
    const ResolvedAddress resolved = ResolveHostAddress(pc);
    std::string formatted = FormatSymbolizedPc(resolved, format);
    if (formatted.size() >= outBufSize) formatted.resize(outBufSize - 1);
    if (!GuestCopyOut_nid_no_patch(outBuf, formatted.c_str(), formatted.size() + 1)) {
        GuestFault_nid_no_patch(__func__);
    }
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
