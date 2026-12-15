#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include "prx/libSceAddressSanitizer/FakeStackInternal.hpp"
#include "prx/libSceAddressSanitizer/UbsanInternal.hpp"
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
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <csignal>
#include <ctime>
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

extern "C" int GuestThreadStackSlotState_nid_no_patch(const void* pointer, std::size_t bytes);

namespace {

constexpr std::size_t kShadowScale = 3;
constexpr std::size_t kShadowGranule = std::size_t{1} << kShadowScale;
constexpr std::size_t kShadowOffset = 0x00007fff8000ULL;
constexpr std::size_t kAllocaRedzoneSize = 32;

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
    ErrnoGuard() noexcept : savedErrno(errno) {}
    ~ErrnoGuard() noexcept { errno = savedErrno; }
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

#if defined(__linux__) || defined(__APPLE__)
class ScopedSigpipeSuppress {
public:
    ScopedSigpipeSuppress() noexcept {
        const int savedErrno = errno;
        sigemptyset(&pipeSet);
        sigaddset(&pipeSet, SIGPIPE);
        if (::pthread_sigmask(SIG_BLOCK, &pipeSet, &oldMask) == 0) {
            maskBlocked = true;
            wasBlocked = sigismember(&oldMask, SIGPIPE) == 1;
            sigset_t pendingBefore{};
            sigemptyset(&pendingBefore);
            if (::sigpending(&pendingBefore) == 0 && sigismember(&pendingBefore, SIGPIPE) == 1) {
                wasPending = true;
            }
        }
        errno = savedErrno;
    }

    ~ScopedSigpipeSuppress() noexcept {
        if (!maskBlocked) return;
        const int savedErrno = errno;
        if (!wasPending) {
#if defined(__linux__)
            timespec zeroTimeout{};
            while (::sigtimedwait(&pipeSet, nullptr, &zeroTimeout) == -1 && errno == EINTR) {}
#else
            sigset_t pendingAfter{};
            sigemptyset(&pendingAfter);
            if (::sigpending(&pendingAfter) == 0 && sigismember(&pendingAfter, SIGPIPE) == 1) {
                int sig = 0;
                while (::sigwait(&pipeSet, &sig) == EINTR) {}
            }
#endif
        }
        if (!wasBlocked) {
            ::pthread_sigmask(SIG_SETMASK, &oldMask, nullptr);
        }
        errno = savedErrno;
    }

    ScopedSigpipeSuppress(const ScopedSigpipeSuppress&) = delete;
    ScopedSigpipeSuppress& operator=(const ScopedSigpipeSuppress&) = delete;

private:
    sigset_t pipeSet{};
    sigset_t oldMask{};
    bool maskBlocked = false;
    bool wasBlocked = false;
    bool wasPending = false;
};

bool WriteAllPosixFd(int fd, const char* data, std::size_t length) {
    if (fd < 0) return false;
    ScopedSigpipeSuppress sigpipeGuard;
    std::size_t written = 0;
    while (written < length) {
        const ssize_t result = ::write(fd, data + written, length - written);
        if (result < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (result == 0) return false;
        written += static_cast<std::size_t>(result);
    }
    return true;
}
#endif

void ReportOutputFailure(const char* detail, const std::string& target) {
#if defined(__linux__) || defined(__APPLE__)
    const std::string message =
        std::string("libSceAddressSanitizer: report output failed (") + detail + "): " + target + "\n";
    WriteAllPosixFd(::fileno(stderr), message.data(), message.size());
#else
    std::fprintf(stderr, "libSceAddressSanitizer: report output failed (%s): %s\n", detail, target.c_str());
    std::fflush(stderr);
#endif
}

void WriteReportOutput(const std::string& text) {
    if (text.empty()) return;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(RuntimeState().mutex);
        path = RuntimeState().reportPath;
    }
    if (path == "stdout") {
#if defined(__linux__) || defined(__APPLE__)
        const bool ok = WriteAllPosixFd(::fileno(stdout), text.data(), text.size());
#else
        const bool writeOk = std::fwrite(text.data(), 1, text.size(), stdout) == text.size();
        const bool flushOk = std::fflush(stdout) == 0;
        const bool ok = writeOk && flushOk;
#endif
        if (!ok) {
            {
                std::lock_guard<std::mutex> lock(RuntimeState().mutex);
                ++RuntimeState().reportWriteFailureCount;
            }
            ReportOutputFailure("stdout write/flush", path);
        }
        return;
    }
    if (path.empty() || path == "stderr") {
#if defined(__linux__) || defined(__APPLE__)
        const bool ok = WriteAllPosixFd(::fileno(stderr), text.data(), text.size());
#else
        const bool writeOk = std::fwrite(text.data(), 1, text.size(), stderr) == text.size();
        const bool flushOk = std::fflush(stderr) == 0;
        const bool ok = writeOk && flushOk;
#endif
        if (!ok) {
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
#if defined(__linux__) || defined(__APPLE__)
    ScopedSigpipeSuppress sigpipeGuard;
#endif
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

struct AccessErrorRecord {
    std::uintptr_t address;
    std::size_t size;
    bool isWrite;
};

class PoisonMap {
public:
    static constexpr unsigned char kFullPoison = 0xFF;

    struct PoisonInterval {
        std::uintptr_t end;
        unsigned char value;
    };

    using IntervalMap = std::map<std::uintptr_t, PoisonInterval>;
    using NodeType = IntervalMap::node_type;

    static NodeType PrepareNode() {
        IntervalMap staging;
        staging.emplace(0, PoisonInterval{0, 0});
        return staging.extract(staging.begin());
    }

    void Poison(std::uintptr_t start, std::size_t size) {
        SetRange(start, size, kFullPoison);
    }

    void PoisonWithNodes(std::uintptr_t start, std::size_t size, NodeType& spare1, NodeType& spare2) noexcept {
        SetRangeWithNodes(start, size, kFullPoison, spare1, spare2);
    }

    void Unpoison(std::uintptr_t start, std::size_t size) {
        SetRange(start, size, 0);
    }

    void UnpoisonWithNode(std::uintptr_t start, std::size_t size, NodeType& spare) noexcept {
        if (size == 0) return;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return;
        ClearRangeWithNode(start, end, spare);
    }

    void SetPartial(std::uintptr_t start, std::size_t size, unsigned char addressableBytes) {
        SetRange(start, size, addressableBytes);
    }

    bool IsPoisoned(std::uintptr_t addr) const {
        auto it = intervals.upper_bound(addr);
        if (it == intervals.begin()) return false;
        auto prev = std::prev(it);
        if (prev->second.end <= addr) return false;
        const unsigned char val = prev->second.value;
        if (val >= kShadowGranule) return true;
        return (addr & (kShadowGranule - 1)) >= val;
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
            if (static_cast<std::size_t>(val - rem) < hi - lo) return lo + (val - rem);
        }
        return std::nullopt;
    }

    std::optional<std::uintptr_t> FirstUnpoisoned(std::uintptr_t start, std::size_t size) const {
        if (size == 0) return std::nullopt;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return std::nullopt;
        std::uintptr_t cur = start;
        auto it = intervals.lower_bound(start);
        if (it != intervals.begin()) {
            auto prev = std::prev(it);
            if (prev->second.end > start) it = prev;
        }
        while (cur < end) {
            if (it == intervals.end() || it->first > cur) return cur;
            const std::uintptr_t segEnd = std::min(end, it->second.end);
            const unsigned char val = it->second.value;
            if (val >= kShadowGranule) {
                cur = segEnd;
                ++it;
                continue;
            }
            const std::size_t rem = static_cast<std::size_t>(cur & (kShadowGranule - 1));
            if (rem < val) return cur;
            const std::size_t toNextGranule = kShadowGranule - rem;
            if (toNextGranule < segEnd - cur) return cur + toNextGranule;
            cur = segEnd;
            ++it;
        }
        return std::nullopt;
    }

private:
    void ClearRangeWithNode(std::uintptr_t start, std::uintptr_t end, NodeType& spare) noexcept {
        auto it = intervals.lower_bound(start);
        if (it != intervals.begin()) {
            auto prev = std::prev(it);
            if (prev->second.end > start) it = prev;
        }
        while (it != intervals.end() && it->first < end) {
            const std::uintptr_t curStart = it->first;
            const std::uintptr_t curEnd = it->second.end;
            const unsigned char curVal = it->second.value;
            if (curStart < start && curEnd > end) {
                if (!spare.empty()) {
                    spare.key() = end;
                    spare.mapped() = PoisonInterval{curEnd, curVal};
                    it->second.end = start;
                    intervals.insert(std::move(spare));
                } else {
                    it->second.end = start;
                }
                break;
            }
            if (curStart < start) {
                it->second.end = start;
                ++it;
            } else if (curEnd > end) {
                NodeType moved = intervals.extract(it);
                moved.key() = end;
                intervals.insert(std::move(moved));
                break;
            } else {
                if (spare.empty()) {
                    spare = intervals.extract(it++);
                } else {
                    it = intervals.erase(it);
                }
            }
        }
    }

    void SetRangeWithNodes(std::uintptr_t start, std::size_t size, unsigned char value, NodeType& spare1, NodeType& spare2) noexcept {
        if (size == 0) return;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return;
        ClearRangeWithNode(start, end, spare1);
        if (value == 0) return;
        auto next = intervals.lower_bound(start);
        if (next != intervals.begin()) {
            auto prev = std::prev(next);
            if (prev->second.end == start && prev->second.value == value) {
                prev->second.end = end;
                if (next != intervals.end() && next->first == end && next->second.value == value) {
                    prev->second.end = next->second.end;
                    if (spare2.empty()) {
                        spare2 = intervals.extract(next);
                    } else {
                        intervals.erase(next);
                    }
                }
                return;
            }
        }
        if (next != intervals.end() && next->first == end && next->second.value == value) {
            NodeType moved = intervals.extract(next);
            moved.key() = start;
            intervals.insert(std::move(moved));
            return;
        }
        if (spare2.empty()) {
            if (!spare1.empty()) {
                spare2 = std::move(spare1);
            } else {
                return;
            }
        }
        spare2.key() = start;
        spare2.mapped() = PoisonInterval{end, value};
        intervals.insert(std::move(spare2));
    }

    void SetRange(std::uintptr_t start, std::size_t size, unsigned char value) {
        if (size == 0) return;
        const std::uintptr_t end = size > UINTPTR_MAX - start ? UINTPTR_MAX : start + size;
        if (end <= start) return;
        NodeType spare1 = PrepareNode();
        NodeType spare2 = value != 0 ? PrepareNode() : NodeType{};
        SetRangeWithNodes(start, size, value, spare1, spare2);
    }

    IntervalMap intervals;
};

struct AllocationRecord {
    std::size_t requestedSize;
    std::size_t usableSize;
    std::size_t highWaterRequested;
    std::uint64_t generation;
    PoisonMap::NodeType retireNode;
    PoisonMap::NodeType resizeNode1;
    PoisonMap::NodeType resizeNode2;
    PoisonMap::NodeType resizeNode3;
};

class SanitizerState {
public:
    using AllocationMap = std::map<std::uintptr_t, AllocationRecord>;
    using AllocationNode = AllocationMap::node_type;

    struct PreparedAllocation {
        AllocationNode allocNode;
        PoisonMap::NodeType poisonNode1;
        PoisonMap::NodeType poisonNode2;
        PoisonMap::NodeType poisonNode3;
        PoisonMap::NodeType retireNode;
        PoisonMap::NodeType resizeNode1;
        PoisonMap::NodeType resizeNode2;
        PoisonMap::NodeType resizeNode3;
    };

    static AllocationNode PrepareAllocationNode() {
        AllocationMap staging;
        staging.emplace(0, AllocationRecord{0, 0, 0, 0, {}, {}, {}, {}});
        return staging.extract(staging.begin());
    }

    static PreparedAllocation PrepareForAllocation() {
        ErrnoGuard guard;
        return PreparedAllocation{
            PrepareAllocationNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::NodeType{},
            PoisonMap::NodeType{},
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode()
        };
    }

    static PreparedAllocation PrepareForResize() {
        ErrnoGuard guard;
        return PreparedAllocation{
            PrepareAllocationNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode(),
            PoisonMap::PrepareNode()
        };
    }

    static PoisonMap::NodeType PrepareForFree() {
        ErrnoGuard guard;
        return PoisonMap::PrepareNode();
    }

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
        auto node1 = PoisonMap::PrepareNode();
        auto node2 = PoisonMap::PrepareNode();
        auto node3 = PoisonMap::PrepareNode();
        auto node4 = PoisonMap::PrepareNode();
        auto node5 = PoisonMap::PrepareNode();
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.PoisonWithNodes(addr - kAllocaRedzoneSize, kAllocaRedzoneSize, node1, node2);
        poisonMap.UnpoisonWithNode(addr, size, node3);
        poisonMap.PoisonWithNodes(end, rightEnd - end, node4, node5);
    }

    void UnpoisonAllocas(std::uintptr_t top, std::uintptr_t bottom) {
        if (top == 0 || top >= bottom) return;
        ErrnoGuard guard;
        auto node = PoisonMap::PrepareNode();
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.UnpoisonWithNode(top, bottom - top, node);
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

    std::optional<std::uint64_t> GetAllocationGeneration(const void* ptr) const {
        if (ptr == nullptr) return std::nullopt;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        auto it = allocations.find(reinterpret_cast<std::uintptr_t>(ptr));
        if (it == allocations.end()) return std::nullopt;
        return it->second.generation;
    }

    std::uint64_t RegisterAllocationPrepared(void* ptr, std::size_t requestedSize, std::size_t usableSize, PreparedAllocation& prepared) {
        if (ptr == nullptr) return 0;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::size_t clearSize = std::max<std::size_t>(std::max(requestedSize, usableSize), 1);
        poisonMap.UnpoisonWithNode(addr, clearSize, prepared.poisonNode1);
        const std::uint64_t generation = nextGeneration++;
        auto it = allocations.find(addr);
        if (it != allocations.end()) {
            currentAllocatedBytes -= it->second.requestedSize;
            it->second = AllocationRecord{
                requestedSize,
                usableSize,
                requestedSize,
                generation,
                std::move(prepared.retireNode),
                std::move(prepared.resizeNode1),
                std::move(prepared.resizeNode2),
                std::move(prepared.resizeNode3)
            };
        } else {
            prepared.allocNode.key() = addr;
            prepared.allocNode.mapped() = AllocationRecord{
                requestedSize,
                usableSize,
                requestedSize,
                generation,
                std::move(prepared.retireNode),
                std::move(prepared.resizeNode1),
                std::move(prepared.resizeNode2),
                std::move(prepared.resizeNode3)
            };
            allocations.insert(std::move(prepared.allocNode));
        }
        currentAllocatedBytes += requestedSize;
        return generation;
    }

    void RetireByAddressNoThrow(const void* ptr) noexcept {
        if (ptr == nullptr) return;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        auto it = allocations.find(addr);
        if (it == allocations.end()) return;
        const std::size_t oldRequested = it->second.requestedSize;
        const std::size_t clearSize = std::max<std::size_t>(
            std::max(oldRequested, std::max(it->second.usableSize, it->second.highWaterRequested)), 1);
        PoisonMap::NodeType retireNode = std::move(it->second.retireNode);
        currentAllocatedBytes -= oldRequested;
        allocations.erase(it);
        if (retireNode.empty()) {
            try {
                retireNode = PoisonMap::PrepareNode();
            } catch (...) {
            }
        }
        poisonMap.UnpoisonWithNode(addr, clearSize, retireNode);
    }

    void PrepareResizeByAddress(const void* ptr) {
        if (ptr == nullptr) return;
        ErrnoGuard guard;
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        bool need1 = false;
        bool need2 = false;
        bool need3 = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = allocations.find(addr);
            if (it == allocations.end()) return;
            need1 = it->second.resizeNode1.empty();
            need2 = it->second.resizeNode2.empty();
            need3 = it->second.resizeNode3.empty();
        }
        if (!need1 && !need2 && !need3) return;
        PoisonMap::NodeType n1 = need1 ? PoisonMap::PrepareNode() : PoisonMap::NodeType{};
        PoisonMap::NodeType n2 = need2 ? PoisonMap::PrepareNode() : PoisonMap::NodeType{};
        PoisonMap::NodeType n3 = need3 ? PoisonMap::PrepareNode() : PoisonMap::NodeType{};
        std::lock_guard<std::mutex> lock(mutex);
        auto it = allocations.find(addr);
        if (it == allocations.end()) return;
        if (it->second.resizeNode1.empty() && !n1.empty()) it->second.resizeNode1 = std::move(n1);
        if (it->second.resizeNode2.empty() && !n2.empty()) it->second.resizeNode2 = std::move(n2);
        if (it->second.resizeNode3.empty() && !n3.empty()) it->second.resizeNode3 = std::move(n3);
    }

    void ResizeByAddressNoThrow(const void* ptr, std::size_t newRequestedSize, std::size_t newUsableSize) noexcept {
        if (ptr == nullptr) return;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        auto it = allocations.find(addr);
        if (it == allocations.end()) return;
        const std::size_t oldRequested = it->second.requestedSize;
        const std::size_t retainedUsable = std::max(newUsableSize, std::max(it->second.usableSize, oldRequested));
        const std::size_t highWater = std::max(it->second.highWaterRequested, newRequestedSize);
        currentAllocatedBytes -= oldRequested;
        it->second.requestedSize = newRequestedSize;
        it->second.usableSize = retainedUsable;
        it->second.highWaterRequested = highWater;
        currentAllocatedBytes += newRequestedSize;
        auto replenish = [](PoisonMap::NodeType& node) noexcept {
            if (node.empty()) {
                try {
                    node = PoisonMap::PrepareNode();
                } catch (...) {
                }
            }
        };
        if (newRequestedSize > oldRequested) {
            replenish(it->second.resizeNode1);
            poisonMap.UnpoisonWithNode(addr + oldRequested, newRequestedSize - oldRequested, it->second.resizeNode1);
        } else if (newRequestedSize < oldRequested) {
            replenish(it->second.resizeNode2);
            replenish(it->second.resizeNode3);
            poisonMap.PoisonWithNodes(addr + newRequestedSize, oldRequested - newRequestedSize, it->second.resizeNode2, it->second.resizeNode3);
        }
        replenish(it->second.resizeNode1);
        replenish(it->second.resizeNode2);
        replenish(it->second.resizeNode3);
    }

    void UnregisterAllocationIfGenerationPrepared(void* ptr, std::optional<std::uint64_t> expectedGeneration, PoisonMap::NodeType& poisonNode) {
        if (ptr == nullptr || !expectedGeneration.has_value()) return;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        auto it = allocations.find(addr);
        if (it == allocations.end() || it->second.generation != *expectedGeneration) return;
        const std::size_t oldRequested = it->second.requestedSize;
        const std::size_t clearSize = std::max<std::size_t>(
            std::max(oldRequested, std::max(it->second.usableSize, it->second.highWaterRequested)), 1);
        currentAllocatedBytes -= oldRequested;
        allocations.erase(it);
        poisonMap.UnpoisonWithNode(addr, clearSize, poisonNode);
    }

    void UpdateAllocationPrepared(void* oldPtr, std::optional<std::uint64_t> oldGeneration, void* newPtr, std::size_t newRequestedSize, std::size_t newUsableSize, PreparedAllocation& prepared) {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        if (newPtr == oldPtr) {
            if (newPtr == nullptr) return;
            const auto addr = reinterpret_cast<std::uintptr_t>(newPtr);
            auto it = allocations.find(addr);
            if (it != allocations.end()) {
                const std::size_t oldRequested = it->second.requestedSize;
                const std::size_t retainedUsable = std::max(newUsableSize, std::max(it->second.usableSize, oldRequested));
                const std::size_t highWater = std::max(it->second.highWaterRequested, newRequestedSize);
                currentAllocatedBytes -= oldRequested;
                it->second.requestedSize = newRequestedSize;
                it->second.usableSize = retainedUsable;
                it->second.highWaterRequested = highWater;
                if (it->second.retireNode.empty()) it->second.retireNode = std::move(prepared.retireNode);
                if (it->second.resizeNode1.empty()) it->second.resizeNode1 = std::move(prepared.resizeNode1);
                if (it->second.resizeNode2.empty()) it->second.resizeNode2 = std::move(prepared.resizeNode2);
                if (it->second.resizeNode3.empty()) it->second.resizeNode3 = std::move(prepared.resizeNode3);
                currentAllocatedBytes += newRequestedSize;
                if (newRequestedSize > oldRequested) {
                    poisonMap.UnpoisonWithNode(addr + oldRequested, newRequestedSize - oldRequested, prepared.poisonNode1);
                } else if (newRequestedSize < oldRequested) {
                    poisonMap.PoisonWithNodes(addr + newRequestedSize, oldRequested - newRequestedSize, prepared.poisonNode2, prepared.poisonNode3);
                }
            } else {
                prepared.allocNode.key() = addr;
                prepared.allocNode.mapped() = AllocationRecord{
                    newRequestedSize,
                    newUsableSize,
                    newRequestedSize,
                    nextGeneration++,
                    std::move(prepared.retireNode),
                    std::move(prepared.resizeNode1),
                    std::move(prepared.resizeNode2),
                    std::move(prepared.resizeNode3)
                };
                allocations.insert(std::move(prepared.allocNode));
                currentAllocatedBytes += newRequestedSize;
                const std::size_t clearSize = std::max<std::size_t>(std::max(newRequestedSize, newUsableSize), 1);
                poisonMap.UnpoisonWithNode(addr, clearSize, prepared.poisonNode1);
            }
            return;
        }
        if (oldPtr != nullptr && oldGeneration.has_value()) {
            const auto oldAddr = reinterpret_cast<std::uintptr_t>(oldPtr);
            auto it = allocations.find(oldAddr);
            if (it != allocations.end() && it->second.generation == *oldGeneration) {
                const std::size_t oldRequested = it->second.requestedSize;
                const std::size_t clearSize = std::max<std::size_t>(
                    std::max(oldRequested, std::max(it->second.usableSize, it->second.highWaterRequested)), 1);
                currentAllocatedBytes -= oldRequested;
                allocations.erase(it);
                poisonMap.UnpoisonWithNode(oldAddr, clearSize, prepared.poisonNode1);
            }
        }
        if (newPtr != nullptr) {
            const auto newAddr = reinterpret_cast<std::uintptr_t>(newPtr);
            const std::size_t clearSize = std::max<std::size_t>(std::max(newRequestedSize, newUsableSize), 1);
            poisonMap.UnpoisonWithNode(newAddr, clearSize, prepared.poisonNode2);
            const std::uint64_t generation = nextGeneration++;
            auto it = allocations.find(newAddr);
            if (it != allocations.end()) {
                currentAllocatedBytes -= it->second.requestedSize;
                it->second = AllocationRecord{
                    newRequestedSize,
                    newUsableSize,
                    newRequestedSize,
                    generation,
                    std::move(prepared.retireNode),
                    std::move(prepared.resizeNode1),
                    std::move(prepared.resizeNode2),
                    std::move(prepared.resizeNode3)
                };
            } else {
                prepared.allocNode.key() = newAddr;
                prepared.allocNode.mapped() = AllocationRecord{
                    newRequestedSize,
                    newUsableSize,
                    newRequestedSize,
                    generation,
                    std::move(prepared.retireNode),
                    std::move(prepared.resizeNode1),
                    std::move(prepared.resizeNode2),
                    std::move(prepared.resizeNode3)
                };
                allocations.insert(std::move(prepared.allocNode));
            }
            currentAllocatedBytes += newRequestedSize;
        }
    }

    bool HasOwnership(const void* ptr) const {
        if (ptr == nullptr) return false;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        return allocations.find(reinterpret_cast<std::uintptr_t>(ptr)) != allocations.end();
    }

    std::size_t GetAllocatedSize(const void* ptr) const {
        if (ptr == nullptr) return 0;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        auto it = allocations.find(reinterpret_cast<std::uintptr_t>(ptr));
        if (it == allocations.end()) return 0;
        return it->second.requestedSize;
    }

    const void* GetAllocatedBegin(const void* ptr) const {
        if (ptr == nullptr) return nullptr;
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        auto it = allocations.upper_bound(addr);
        if (it == allocations.begin()) return nullptr;
        auto prev = std::prev(it);
        const std::size_t span = std::max<std::size_t>(prev->second.requestedSize, 1);
        if (addr - prev->first < span) {
            return reinterpret_cast<const void*>(prev->first);
        }
        return nullptr;
    }

    std::size_t GetCurrentAllocatedBytes() const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        return currentAllocatedBytes;
    }

    void Poison(std::uintptr_t start, std::size_t size) {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.Poison(start, size);
    }

    void Unpoison(std::uintptr_t start, std::size_t size) {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.Unpoison(start, size);
    }

    bool IsPoisoned(std::uintptr_t addr) const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        return poisonMap.IsPoisoned(addr);
    }

    std::optional<std::uintptr_t> FirstPoisoned(std::uintptr_t start, std::size_t size) const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        return poisonMap.FirstPoisoned(start, size);
    }

    void AnnotateContiguous(std::uintptr_t beg, std::uintptr_t end, std::uintptr_t newMid) {
        ErrnoGuard guard;
        auto node1 = PoisonMap::PrepareNode();
        auto node2 = PoisonMap::PrepareNode();
        auto node3 = PoisonMap::PrepareNode();
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.UnpoisonWithNode(beg, newMid - beg, node1);
        poisonMap.PoisonWithNodes(newMid, end - newMid, node2, node3);
    }

    void AnnotateDoubleEnded(std::uintptr_t storageBeg, std::uintptr_t storageEnd, std::uintptr_t newBeg, std::uintptr_t newEnd) {
        ErrnoGuard guard;
        auto node1 = PoisonMap::PrepareNode();
        auto node2 = PoisonMap::PrepareNode();
        auto node3 = PoisonMap::PrepareNode();
        auto node4 = PoisonMap::PrepareNode();
        auto node5 = PoisonMap::PrepareNode();
        std::lock_guard<std::mutex> lock(mutex);
        poisonMap.PoisonWithNodes(storageBeg, newBeg - storageBeg, node1, node2);
        poisonMap.UnpoisonWithNode(newBeg, newEnd - newBeg, node3);
        poisonMap.PoisonWithNodes(newEnd, storageEnd - newEnd, node4, node5);
    }

    std::optional<std::uintptr_t> FindBadContiguous(std::uintptr_t beg, std::uintptr_t mid, std::uintptr_t end) const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        if (auto bad = poisonMap.FirstPoisoned(beg, mid - beg); bad.has_value()) return bad;
        return poisonMap.FirstUnpoisoned(mid, end - mid);
    }

    std::optional<std::uintptr_t> FindBadDoubleEnded(std::uintptr_t storageBeg, std::uintptr_t containerBeg, std::uintptr_t containerEnd, std::uintptr_t storageEnd) const {
        ErrnoGuard guard;
        std::lock_guard<std::mutex> lock(mutex);
        if (auto bad = poisonMap.FirstUnpoisoned(storageBeg, containerBeg - storageBeg); bad.has_value()) return bad;
        if (auto bad = poisonMap.FirstPoisoned(containerBeg, containerEnd - containerBeg); bad.has_value()) return bad;
        return poisonMap.FirstUnpoisoned(containerEnd, storageEnd - containerEnd);
    }

    SanitizerState() {
        GuestHeap::GuestHeapSetFreeObserver_nid_no_patch(&OnGuestHeapFree);
        GuestHeap::GuestHeapSetResizeObserver_nid_no_patch(&OnGuestHeapResize);
        GuestHeap::GuestHeapSetResizePrepareObserver_nid_no_patch(&OnGuestHeapResizePrepare);
    }

    ~SanitizerState() noexcept {
        GuestHeap::GuestHeapSetFreeObserver_nid_no_patch(nullptr);
        GuestHeap::GuestHeapSetResizeObserver_nid_no_patch(nullptr);
        GuestHeap::GuestHeapSetResizePrepareObserver_nid_no_patch(nullptr);
    }

    SanitizerState(const SanitizerState&) = delete;
    SanitizerState& operator=(const SanitizerState&) = delete;

private:
    static void OnGuestHeapFree(const void* ptr) noexcept;
    static void OnGuestHeapResize(const void* ptr, std::size_t newRequestedSize, std::size_t newUsableSize) noexcept;
    static void OnGuestHeapResizePrepare(const void* ptr);

    std::atomic<bool> initialized{false};
    mutable std::mutex mutex;
    std::map<std::uintptr_t, AllocationRecord> allocations;
    std::size_t currentAllocatedBytes = 0;
    std::uint64_t nextGeneration = 1;
    PoisonMap poisonMap;
    std::optional<AccessErrorRecord> lastError;
    std::uint64_t errorCount = 0;
};

SanitizerState& GetState() {
    static SanitizerState state;
    return state;
}

void SanitizerState::OnGuestHeapFree(const void* ptr) noexcept {
    GetState().RetireByAddressNoThrow(ptr);
}

void SanitizerState::OnGuestHeapResize(const void* ptr, std::size_t newRequestedSize, std::size_t newUsableSize) noexcept {
    GetState().ResizeByAddressNoThrow(ptr, newRequestedSize, newUsableSize);
}

void SanitizerState::OnGuestHeapResizePrepare(const void* ptr) {
    GetState().PrepareResizeByAddress(ptr);
}

class AllocationRollbackGuard {
public:
    explicit AllocationRollbackGuard(void* ptr, PoisonMap::NodeType rollbackPoisonNode = PoisonMap::NodeType{}) noexcept
        : ptr(ptr), rollbackPoisonNode(std::move(rollbackPoisonNode)) {}
    ~AllocationRollbackGuard() noexcept {
        if (ptr != nullptr) {
            ErrnoGuard guard;
            try {
                free_nid_postfix(ptr);
            } catch (...) {
                GuestHeap::GuestHeapDeferFree_nid_no_patch(ptr);
            }
            if (registeredGeneration.has_value()) {
                try {
                    GetState().UnregisterAllocationIfGenerationPrepared(ptr, registeredGeneration, rollbackPoisonNode);
                } catch (...) {
                }
            }
        }
    }
    void SetGeneration(std::uint64_t generation) noexcept { registeredGeneration = generation; }
    void Dismiss() noexcept { ptr = nullptr; }
    AllocationRollbackGuard(const AllocationRollbackGuard&) = delete;
    AllocationRollbackGuard& operator=(const AllocationRollbackGuard&) = delete;

private:
    void* ptr;
    std::optional<std::uint64_t> registeredGeneration;
    PoisonMap::NodeType rollbackPoisonNode;
};

std::size_t SafeUsableSize(void* ptr, std::size_t requestedSize) {
    if (ptr == nullptr) return 0;
    ErrnoGuard guard;
    try {
        return std::max(requestedSize, malloc_usable_size_nid_postfix(ptr));
    } catch (...) {
        return requestedSize;
    }
}

bool TryQueryHeapStats(MallocManagedSize& stats) {
    ErrnoGuard guard;
    stats = {};
    stats.size = static_cast<std::uint16_t>(sizeof(MallocManagedSize));
    stats.version = 1;
    try {
        return ApplicationHeapStatsFast_nid_no_patch(&stats) == 0;
    } catch (...) {
        return false;
    }
}

void CheckRangeNotPoisoned(const void* ptr, std::size_t size, const char* funcName) {
    if (size == 0) return;
    if (ptr == nullptr) GuestFault_nid_no_patch(funcName);
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    if (size > UINTPTR_MAX - addr) GuestFault_nid_no_patch(funcName);
    if (GetState().FirstPoisoned(addr, size).has_value()) {
        GuestFault_nid_no_patch(funcName);
    }
}

std::uintptr_t HostPageSize() noexcept {
    static const std::uintptr_t pageSize = []() noexcept -> std::uintptr_t {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        return info.dwPageSize != 0 ? static_cast<std::uintptr_t>(info.dwPageSize) : 4096;
#else
        const long value = sysconf(_SC_PAGESIZE);
        return value > 0 ? static_cast<std::uintptr_t>(value) : 4096;
#endif
    }();
    return pageSize;
}

bool SpansPages(const void* ptr, std::size_t size) noexcept {
    if (size <= 1) return false;
    const auto page = HostPageSize();
    const auto start = reinterpret_cast<std::uintptr_t>(ptr);
    if (size - 1 > UINTPTR_MAX - start) return true;
    return (start / page) != ((start + size - 1) / page);
}

bool IsGuestRangeReadable(std::uintptr_t addr, std::size_t size) {
    return GuestWriteWatch::GuestWriteWatchCheckReadable_nid_postfix(
        addr, size,
        [](void*, std::uintptr_t begin, std::size_t bytes) {
            return GuestReadable_nid_no_patch(reinterpret_cast<const void*>(begin), bytes);
        },
        nullptr);
}

bool ProbeGuestReadablePages(const void* src, std::size_t size) {
    const auto page = HostPageSize();
    const auto start = reinterpret_cast<std::uintptr_t>(src);
    if (size - 1 > UINTPTR_MAX - start) return false;
    const auto lastByte = start + size - 1;
    unsigned char probe = 0;
    std::uintptr_t cursor = start;
    while (true) {
        if (!GuestCopyIn_nid_no_patch(&probe, reinterpret_cast<const void*>(cursor), 1)) {
            return false;
        }
        const std::uintptr_t step = page - (cursor % page);
        if (step > lastByte - cursor) break;
        cursor += step;
    }
    if (cursor != lastByte) {
        if (!GuestCopyIn_nid_no_patch(&probe, reinterpret_cast<const void*>(lastByte), 1)) {
            return false;
        }
    }
    return true;
}

bool ProbeGuestWritablePages(void* dst, std::size_t size) {
    if (!GuestWritable_nid_no_patch(dst, size)) return false;
    const auto page = HostPageSize();
    const auto start = reinterpret_cast<std::uintptr_t>(dst);
    if (size - 1 > UINTPTR_MAX - start) return false;
    const auto lastByte = start + size - 1;
    unsigned char probe = 0;
    std::uintptr_t cursor = start;
    while (true) {
        if (!GuestCopyIn_nid_no_patch(&probe, reinterpret_cast<const void*>(cursor), 1)) {
            return false;
        }
        const std::uintptr_t step = page - (cursor % page);
        if (step > lastByte - cursor) break;
        cursor += step;
    }
    if (cursor != lastByte) {
        if (!GuestCopyIn_nid_no_patch(&probe, reinterpret_cast<const void*>(lastByte), 1)) {
            return false;
        }
    }
    return true;
}

bool IsGuestAccessibleMemory(const void* pointer, std::size_t bytes, bool requireWritable) noexcept {
    if (pointer == nullptr || bytes == 0) return false;
    const auto start = reinterpret_cast<std::uintptr_t>(pointer);
    if (bytes > UINTPTR_MAX - start) return false;
    try {
        const int stackState = GuestThreadStackSlotState_nid_no_patch(pointer, bytes);
        if (stackState == 1) return true;
        if (stackState == 2) return false;
    } catch (...) {
        return false;
    }
    if (AsanFakeStack::IsGuestOwned(pointer, bytes)) return true;
    const auto end = start + bytes;
    std::uintptr_t cursor = start;
    try {
        while (cursor < end) {
            const auto range = GuestAllocations::GuestAllocationsLookup_nid_postfix(cursor, false);
            if (!range) return false;
            if (requireWritable ? !range->writable : !range->readable) return false;
            if (range->bytes == 0 || range->address > cursor) return false;
            const auto rangeAddress = static_cast<std::uintptr_t>(range->address);
            const auto rangeEnd = range->bytes > UINTPTR_MAX - rangeAddress ? UINTPTR_MAX : rangeAddress + range->bytes;
            if (rangeEnd <= cursor) return false;
            cursor = rangeEnd >= end ? end : rangeEnd;
        }
    } catch (...) {
        return false;
    }
    return true;
}

void CopyGuestMemoryForward(void* dst, const void* src, std::size_t size, const char* funcName) {
    ErrnoGuard guard;
    if (!IsGuestAccessibleMemory(src, size, false) ||
        !IsGuestAccessibleMemory(dst, size, true)) {
        GuestFault_nid_no_patch(funcName);
    }
    if ((SpansPages(src, size) && !ProbeGuestReadablePages(src, size)) ||
        (SpansPages(dst, size) && !ProbeGuestWritablePages(dst, size))) {
        GuestFault_nid_no_patch(funcName);
    }
    const auto dstAddr = reinterpret_cast<std::uintptr_t>(dst);
    const auto srcAddr = reinterpret_cast<std::uintptr_t>(src);
    std::array<unsigned char, 4096> buffer{};
    std::size_t offset = 0;
    while (offset < size) {
        const std::size_t step = std::min<std::size_t>(buffer.size(), size - offset);
        if (!GuestCopyIn_nid_no_patch(buffer.data(), reinterpret_cast<const void*>(srcAddr + offset), step)) {
            GuestFault_nid_no_patch(funcName);
        }
        if (!GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(dstAddr + offset), buffer.data(), step)) {
            GuestFault_nid_no_patch(funcName);
        }
        offset += step;
    }
}

void CopyGuestMemoryBackward(void* dst, const void* src, std::size_t size, const char* funcName) {
    ErrnoGuard guard;
    if (!IsGuestAccessibleMemory(src, size, false) ||
        !IsGuestAccessibleMemory(dst, size, true)) {
        GuestFault_nid_no_patch(funcName);
    }
    if ((SpansPages(src, size) && !ProbeGuestReadablePages(src, size)) ||
        (SpansPages(dst, size) && !ProbeGuestWritablePages(dst, size))) {
        GuestFault_nid_no_patch(funcName);
    }
    const auto dstAddr = reinterpret_cast<std::uintptr_t>(dst);
    const auto srcAddr = reinterpret_cast<std::uintptr_t>(src);
    std::array<unsigned char, 4096> buffer{};
    std::size_t remaining = size;
    while (remaining > 0) {
        const std::size_t step = std::min<std::size_t>(buffer.size(), remaining);
        const std::size_t offset = remaining - step;
        if (!GuestCopyIn_nid_no_patch(buffer.data(), reinterpret_cast<const void*>(srcAddr + offset), step)) {
            GuestFault_nid_no_patch(funcName);
        }
        if (!GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(dstAddr + offset), buffer.data(), step)) {
            GuestFault_nid_no_patch(funcName);
        }
        remaining = offset;
    }
}

template <typename TValue>
TValue UnalignedLoad(const void* ptr, const char* funcName) {
    if (ptr == nullptr) GuestFault_nid_no_patch(funcName);
    ErrnoGuard guard;
    if (!IsGuestAccessibleMemory(ptr, sizeof(TValue), false)) {
        GuestFault_nid_no_patch(funcName);
    }
    TValue value{};
    if (!GuestCopyIn_nid_no_patch(&value, ptr, sizeof(TValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    return value;
}

template <typename TValue>
void UnalignedStore(void* ptr, TValue value, const char* funcName) {
    if (ptr == nullptr) GuestFault_nid_no_patch(funcName);
    ErrnoGuard guard;
    if (!IsGuestAccessibleMemory(ptr, sizeof(TValue), true)) {
        GuestFault_nid_no_patch(funcName);
    }
    if (SpansPages(ptr, sizeof(TValue)) && !ProbeGuestWritablePages(ptr, sizeof(TValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (!GuestCopyOut_nid_no_patch(ptr, &value, sizeof(TValue))) {
        GuestFault_nid_no_patch(funcName);
    }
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

void* APS5_VABI __asan_addr_is_in_fake_stack(void* fake_stack, void* addr, void** beg, void** end) {
    return AsanFakeStack::AddrIsInFakeStack(fake_stack, addr, beg, end, __func__);
}

int APS5_VABI __asan_address_is_poisoned(const volatile void* addr) {
    return GetState().IsPoisoned(reinterpret_cast<std::uintptr_t>(addr)) ? 1 : 0;
}

int APS5_VABI __asan_after_dynamic_init() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void* APS5_VABI __asan_aligned_alloc(std::size_t alignment, std::size_t size) {
    auto prepared = SanitizerState::PrepareForAllocation();
    void* result = aligned_alloc_nid_postfix(alignment, size);
    if (result != nullptr) {
        AllocationRollbackGuard rollback(result);
        GetState().RegisterAllocationPrepared(result, size, SafeUsableSize(result, size), prepared);
        rollback.Dismiss();
    }
    return result;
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

void* APS5_VABI __asan_calloc(std::size_t nmemb, std::size_t size) {
    if (size != 0 && nmemb > std::numeric_limits<std::size_t>::max() / size) {
        errno = ENOMEM;
        return nullptr;
    }
    auto prepared = SanitizerState::PrepareForAllocation();
    void* result = calloc_nid_postfix(nmemb, size);
    if (result != nullptr) {
        const std::size_t totalBytes = nmemb * size;
        AllocationRollbackGuard rollback(result);
        GetState().RegisterAllocationPrepared(result, totalBytes, SafeUsableSize(result, totalBytes), prepared);
        rollback.Dismiss();
    }
    return result;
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

void APS5_VABI __asan_destroy_fake_stack() {
    AsanFakeStack::DestroyCurrentFakeStack();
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

void APS5_VABI __asan_free(void* ptr) {
    if (ptr == nullptr) return;
    auto poisonNode = SanitizerState::PrepareForFree();
    const auto generation = GetState().GetAllocationGeneration(ptr);
    free_nid_postfix(ptr);
    GetState().UnregisterAllocationIfGenerationPrepared(ptr, generation, poisonNode);
}

std::size_t APS5_VABI __asan_get_alloc_stack(void* addr, void** trace, std::size_t size, std::int32_t* threadId) {
    ErrnoGuard errnoGuard;
    return QueryStackRecord(RuntimeState().allocStacks, addr, trace, size, threadId, __func__);
}

void* APS5_VABI __asan_get_current_fake_stack() {
    return AsanFakeStack::GetCurrentFakeStack();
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

void* APS5_VABI __asan_malloc(std::size_t size) {
    auto prepared = SanitizerState::PrepareForAllocation();
    void* result = malloc_nid_postfix(size);
    if (result != nullptr) {
        AllocationRollbackGuard rollback(result);
        GetState().RegisterAllocationPrepared(result, size, SafeUsableSize(result, size), prepared);
        rollback.Dismiss();
    }
    return result;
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

std::size_t APS5_VABI __asan_malloc_usable_size(const void* ptr) {
    return GetState().GetAllocatedSize(ptr);
}

void* APS5_VABI __asan_memalign(std::size_t alignment, std::size_t size) {
    auto prepared = SanitizerState::PrepareForAllocation();
    void* result = memalign_nid_postfix(alignment, size);
    if (result != nullptr) {
        AllocationRollbackGuard rollback(result);
        GetState().RegisterAllocationPrepared(result, size, SafeUsableSize(result, size), prepared);
        rollback.Dismiss();
    }
    return result;
}

void* APS5_VABI __asan_memcpy(void* dst, const void* src, std::size_t size) {
    if (size == 0) return dst;
    CheckRangeNotPoisoned(src, size, __func__);
    CheckRangeNotPoisoned(dst, size, __func__);
    CopyGuestMemoryForward(dst, src, size, __func__);
    return dst;
}

void* APS5_VABI __asan_memmove(void* dst, const void* src, std::size_t size) {
    if (size == 0) return dst;
    CheckRangeNotPoisoned(src, size, __func__);
    CheckRangeNotPoisoned(dst, size, __func__);
    const auto dstAddr = reinterpret_cast<std::uintptr_t>(dst);
    const auto srcAddr = reinterpret_cast<std::uintptr_t>(src);
    if (dstAddr > srcAddr && dstAddr - srcAddr < size) {
        CopyGuestMemoryBackward(dst, src, size, __func__);
    } else {
        CopyGuestMemoryForward(dst, src, size, __func__);
    }
    return dst;
}

void* APS5_VABI __asan_memset(void* dst, int value, std::size_t size) {
    if (size == 0) return dst;
    CheckRangeNotPoisoned(dst, size, __func__);
    ErrnoGuard guard;
    if (!IsGuestAccessibleMemory(dst, size, true)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (SpansPages(dst, size) && !ProbeGuestWritablePages(dst, size)) {
        GuestFault_nid_no_patch(__func__);
    }
    const auto dstAddr = reinterpret_cast<std::uintptr_t>(dst);
    std::array<unsigned char, 4096> buffer{};
    buffer.fill(static_cast<unsigned char>(value));
    std::size_t offset = 0;
    while (offset < size) {
        const std::size_t step = std::min<std::size_t>(buffer.size(), size - offset);
        if (!GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(dstAddr + offset), buffer.data(), step)) {
            GuestFault_nid_no_patch(__func__);
        }
        offset += step;
    }
    return dst;
}

int __asan_option_detect_stack_use_after_return = 0;

int APS5_VABI __asan_poison_cxx_array_cookie() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void APS5_VABI __asan_poison_intra_object_redzone(std::uintptr_t ptr, std::size_t size) {
    GetState().Poison(ptr, size);
}

void APS5_VABI __asan_poison_memory_region(const volatile void* addr, std::size_t size) {
    GetState().Poison(reinterpret_cast<std::uintptr_t>(addr), size);
}

void APS5_VABI __asan_poison_stack_memory(std::uintptr_t addr, std::size_t size) {
    GetState().Poison(addr, size);
}

int APS5_VABI __asan_posix_memalign(void** memptr, std::size_t alignment, std::size_t size) {
    if (memptr == nullptr || alignment < sizeof(void*) || (alignment & (alignment - 1)) != 0) {
        return EINVAL;
    }
    {
        ErrnoGuard guard;
        void* previous = nullptr;
        if (!IsGuestAccessibleMemory(memptr, sizeof(void*), true) ||
            !GuestWritable_nid_no_patch(memptr, sizeof(void*)) ||
            !GuestCopyIn_nid_no_patch(&previous, memptr, sizeof(previous))) {
            GuestFault_nid_no_patch(__func__);
        }
    }
    auto prepared = SanitizerState::PrepareForAllocation();
    auto rollbackPoison = SanitizerState::PrepareForFree();
    void* allocated = nullptr;
    const int result = posix_memalign_nid_postfix(&allocated, alignment, size);
    if (result != 0) return result;
    AllocationRollbackGuard rollback(allocated, std::move(rollbackPoison));
    const std::uint64_t generation =
        GetState().RegisterAllocationPrepared(allocated, size, SafeUsableSize(allocated, size), prepared);
    rollback.SetGeneration(generation);
    bool copied = false;
    {
        ErrnoGuard guard;
        copied = GuestCopyOut_nid_no_patch(memptr, &allocated, sizeof(allocated));
    }
    if (!copied) {
        GuestFault_nid_no_patch(__func__);
    }
    rollback.Dismiss();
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

void* APS5_VABI __asan_realloc(void* ptr, std::size_t size) {
    if (ptr == nullptr) return __asan_malloc(size);
    auto prepared = SanitizerState::PrepareForResize();
    const auto oldGeneration = GetState().GetAllocationGeneration(ptr);
    void* result = realloc_nid_postfix(ptr, size);
    if (result != nullptr) {
        GetState().UpdateAllocationPrepared(ptr, oldGeneration, result, size, SafeUsableSize(result, size), prepared);
    } else if (size == 0 && !ApplicationHeapDefault_nid_no_patch()) {
        GetState().UnregisterAllocationIfGenerationPrepared(ptr, oldGeneration, prepared.poisonNode1);
    }
    return result;
}

void* APS5_VABI __asan_reallocalign(void* ptr, std::size_t size, std::size_t alignment) {
    if (ptr == nullptr) {
        auto prepared = SanitizerState::PrepareForAllocation();
        void* result = reallocalign_nid_postfix(nullptr, size, alignment);
        if (result != nullptr) {
            AllocationRollbackGuard rollback(result);
            GetState().RegisterAllocationPrepared(result, size, SafeUsableSize(result, size), prepared);
            rollback.Dismiss();
        }
        return result;
    }
    auto prepared = SanitizerState::PrepareForResize();
    const bool defaultHeap = ApplicationHeapDefault_nid_no_patch();
    const auto oldGeneration = GetState().GetAllocationGeneration(ptr);
    void* result = reallocalign_nid_postfix(ptr, size, alignment);
    if (result != nullptr) {
        if (defaultHeap && size == 0 && result != ptr) {
            GetState().RegisterAllocationPrepared(result, size, SafeUsableSize(result, size), prepared);
        } else {
            GetState().UpdateAllocationPrepared(ptr, oldGeneration, result, size, SafeUsableSize(result, size), prepared);
        }
    } else if (size == 0 && !defaultHeap) {
        GetState().UnregisterAllocationIfGenerationPrepared(ptr, oldGeneration, prepared.poisonNode1);
    }
    return result;
}

void* APS5_VABI __asan_region_is_poisoned(void* beg, std::size_t size) {
    if (size == 0) return nullptr;
    const auto found = GetState().FirstPoisoned(reinterpret_cast<std::uintptr_t>(beg), size);
    if (!found.has_value()) return nullptr;
    return reinterpret_cast<void*>(*found);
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

void APS5_VABI __asan_stack_free_0(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(0, ptr, size);
}

void APS5_VABI __asan_stack_free_1(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(1, ptr, size);
}

void APS5_VABI __asan_stack_free_10(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(10, ptr, size);
}

void APS5_VABI __asan_stack_free_2(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(2, ptr, size);
}

void APS5_VABI __asan_stack_free_3(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(3, ptr, size);
}

void APS5_VABI __asan_stack_free_4(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(4, ptr, size);
}

void APS5_VABI __asan_stack_free_5(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(5, ptr, size);
}

void APS5_VABI __asan_stack_free_6(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(6, ptr, size);
}

void APS5_VABI __asan_stack_free_7(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(7, ptr, size);
}

void APS5_VABI __asan_stack_free_8(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(8, ptr, size);
}

void APS5_VABI __asan_stack_free_9(std::uintptr_t ptr, std::size_t size) {
    AsanFakeStack::FreeFrame(9, ptr, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_0(std::size_t size) {
    return AsanFakeStack::AllocateFrame(0, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_1(std::size_t size) {
    return AsanFakeStack::AllocateFrame(1, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_10(std::size_t size) {
    return AsanFakeStack::AllocateFrame(10, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_2(std::size_t size) {
    return AsanFakeStack::AllocateFrame(2, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_3(std::size_t size) {
    return AsanFakeStack::AllocateFrame(3, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_4(std::size_t size) {
    return AsanFakeStack::AllocateFrame(4, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_5(std::size_t size) {
    return AsanFakeStack::AllocateFrame(5, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_6(std::size_t size) {
    return AsanFakeStack::AllocateFrame(6, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_7(std::size_t size) {
    return AsanFakeStack::AllocateFrame(7, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_8(std::size_t size) {
    return AsanFakeStack::AllocateFrame(8, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_9(std::size_t size) {
    return AsanFakeStack::AllocateFrame(9, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_0(std::size_t size) {
    return AsanFakeStack::AllocateFrame(0, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_1(std::size_t size) {
    return AsanFakeStack::AllocateFrame(1, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_10(std::size_t size) {
    return AsanFakeStack::AllocateFrame(10, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_2(std::size_t size) {
    return AsanFakeStack::AllocateFrame(2, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_3(std::size_t size) {
    return AsanFakeStack::AllocateFrame(3, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_4(std::size_t size) {
    return AsanFakeStack::AllocateFrame(4, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_5(std::size_t size) {
    return AsanFakeStack::AllocateFrame(5, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_6(std::size_t size) {
    return AsanFakeStack::AllocateFrame(6, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_7(std::size_t size) {
    return AsanFakeStack::AllocateFrame(7, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_8(std::size_t size) {
    return AsanFakeStack::AllocateFrame(8, size);
}

std::uintptr_t APS5_VABI __asan_stack_malloc_always_9(std::size_t size) {
    return AsanFakeStack::AllocateFrame(9, size);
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

void APS5_VABI __asan_unpoison_intra_object_redzone(std::uintptr_t ptr, std::size_t size) {
    GetState().Unpoison(ptr, size);
}

void APS5_VABI __asan_unpoison_memory_region(const volatile void* addr, std::size_t size) {
    GetState().Unpoison(reinterpret_cast<std::uintptr_t>(addr), size);
}

void APS5_VABI __asan_unpoison_stack_memory(std::uintptr_t addr, std::size_t size) {
    GetState().Unpoison(addr, size);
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

void APS5_VABI __asan_version_mismatch_check_v6() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_version_mismatch_check_v7() {
    GetState().MarkInitialized();
}

void APS5_VABI __asan_version_mismatch_check_v8() {
    GetState().MarkInitialized();
}

const char* APS5_VABI __sancov_default_options() {
    ErrnoGuard errnoGuard;
    return "";
}

void APS5_VABI __sanitizer_annotate_contiguous_container(const void* beg, const void* end, const void* oldMid, const void* newMid) {
    const auto begAddr = reinterpret_cast<std::uintptr_t>(beg);
    const auto endAddr = reinterpret_cast<std::uintptr_t>(end);
    const auto oldMidAddr = reinterpret_cast<std::uintptr_t>(oldMid);
    const auto newMidAddr = reinterpret_cast<std::uintptr_t>(newMid);
    if (begAddr > oldMidAddr || oldMidAddr > endAddr || begAddr > newMidAddr || newMidAddr > endAddr) {
        GuestFault_nid_no_patch(__func__);
    }
    GetState().AnnotateContiguous(begAddr, endAddr, newMidAddr);
}

void APS5_VABI __sanitizer_annotate_double_ended_contiguous_container(const void* storageBeg, const void* storageEnd, const void* oldContainerBeg, const void* oldContainerEnd, const void* newContainerBeg, const void* newContainerEnd) {
    const auto sBeg = reinterpret_cast<std::uintptr_t>(storageBeg);
    const auto sEnd = reinterpret_cast<std::uintptr_t>(storageEnd);
    const auto oBeg = reinterpret_cast<std::uintptr_t>(oldContainerBeg);
    const auto oEnd = reinterpret_cast<std::uintptr_t>(oldContainerEnd);
    const auto nBeg = reinterpret_cast<std::uintptr_t>(newContainerBeg);
    const auto nEnd = reinterpret_cast<std::uintptr_t>(newContainerEnd);
    if (sBeg > oBeg || oBeg > oEnd || oEnd > sEnd || sBeg > nBeg || nBeg > nEnd || nEnd > sEnd) {
        GuestFault_nid_no_patch(__func__);
    }
    GetState().AnnotateDoubleEnded(sBeg, sEnd, nBeg, nEnd);
}

const void* APS5_VABI __sanitizer_contiguous_container_find_bad_address(const void* beg, const void* mid, const void* end) {
    const auto begAddr = reinterpret_cast<std::uintptr_t>(beg);
    const auto midAddr = reinterpret_cast<std::uintptr_t>(mid);
    const auto endAddr = reinterpret_cast<std::uintptr_t>(end);
    if (begAddr > midAddr) return beg;
    if (midAddr > endAddr) return mid;
    const auto bad = GetState().FindBadContiguous(begAddr, midAddr, endAddr);
    if (!bad.has_value()) return nullptr;
    return reinterpret_cast<const void*>(*bad);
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

const void* APS5_VABI __sanitizer_double_ended_contiguous_container_find_bad_address(const void* storageBeg, const void* containerBeg, const void* containerEnd, const void* storageEnd) {
    const auto sBeg = reinterpret_cast<std::uintptr_t>(storageBeg);
    const auto cBeg = reinterpret_cast<std::uintptr_t>(containerBeg);
    const auto cEnd = reinterpret_cast<std::uintptr_t>(containerEnd);
    const auto sEnd = reinterpret_cast<std::uintptr_t>(storageEnd);
    if (sBeg > cBeg) return storageBeg;
    if (cBeg > cEnd) return containerBeg;
    if (cEnd > sEnd) return containerEnd;
    const auto bad = GetState().FindBadDoubleEnded(sBeg, cBeg, cEnd, sEnd);
    if (!bad.has_value()) return nullptr;
    return reinterpret_cast<const void*>(*bad);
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

const void* APS5_VABI __sanitizer_get_allocated_begin(const void* ptr) {
    return GetState().GetAllocatedBegin(ptr);
}

std::size_t APS5_VABI __sanitizer_get_allocated_size(const void* ptr) {
    return GetState().GetAllocatedSize(ptr);
}

std::size_t APS5_VABI __sanitizer_get_allocated_size_fast(const void* ptr) {
    return GetState().GetAllocatedSize(ptr);
}

std::size_t APS5_VABI __sanitizer_get_current_allocated_bytes() {
    return GetState().GetCurrentAllocatedBytes();
}

std::size_t APS5_VABI __sanitizer_get_estimated_allocated_size(std::size_t size) {
    if (size == 0) return 16;
    constexpr std::size_t alignment = 16;
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1)) {
        return size;
    }
    return (size + (alignment - 1)) & ~(alignment - 1);
}

std::size_t APS5_VABI __sanitizer_get_free_bytes() {
    MallocManagedSize stats{};
    if (TryQueryHeapStats(stats) && stats.currentSystemSize > stats.currentInuseSize) {
        return stats.currentSystemSize - stats.currentInuseSize;
    }
    return 0;
}

std::size_t APS5_VABI __sanitizer_get_heap_size() {
    const std::size_t currentAllocated = GetState().GetCurrentAllocatedBytes();
    MallocManagedSize stats{};
    if (TryQueryHeapStats(stats) && stats.currentSystemSize >= currentAllocated) {
        return stats.currentSystemSize;
    }
    return currentAllocated;
}

int APS5_VABI __sanitizer_get_ownership(const void* ptr) {
    return GetState().HasOwnership(ptr) ? 1 : 0;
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

std::uint16_t APS5_VABI __sanitizer_unaligned_load16(const void* ptr) {
    return UnalignedLoad<std::uint16_t>(ptr, __func__);
}

std::uint32_t APS5_VABI __sanitizer_unaligned_load32(const void* ptr) {
    return UnalignedLoad<std::uint32_t>(ptr, __func__);
}

std::uint64_t APS5_VABI __sanitizer_unaligned_load64(const void* ptr) {
    return UnalignedLoad<std::uint64_t>(ptr, __func__);
}

void APS5_VABI __sanitizer_unaligned_store16(void* ptr, std::uint16_t value) {
    UnalignedStore<std::uint16_t>(ptr, value, __func__);
}

void APS5_VABI __sanitizer_unaligned_store32(void* ptr, std::uint32_t value) {
    UnalignedStore<std::uint32_t>(ptr, value, __func__);
}

void APS5_VABI __sanitizer_unaligned_store64(void* ptr, std::uint64_t value) {
    UnalignedStore<std::uint64_t>(ptr, value, __func__);
}

int APS5_VABI __sanitizer_verify_contiguous_container(const void* beg, const void* mid, const void* end) {
    return __sanitizer_contiguous_container_find_bad_address(beg, mid, end) == nullptr ? 1 : 0;
}

int APS5_VABI __sanitizer_verify_double_ended_contiguous_container(const void* storageBeg, const void* containerBeg, const void* containerEnd, const void* storageEnd) {
    return __sanitizer_double_ended_contiguous_container_find_bad_address(storageBeg, containerBeg, containerEnd, storageEnd) == nullptr ? 1 : 0;
}

const char* APS5_VABI __ubsan_current_error_report() {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    return UbsanRuntime::SnapshotCurrentReportText();
}

std::size_t APS5_VABI __ubsan_current_error_report_size() {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    auto& state = UbsanRuntime::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.reportLength;
}

const char* APS5_VABI __ubsan_default_options() {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    return "";
}

void APS5_VABI __ubsan_get_current_report_data(const char** outIssueKind,
                                               const char** outMessage,
                                               const char** outFilename,
                                               unsigned* outLine,
                                               unsigned* outCol,
                                               char** outMemoryAddr) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    if ((outIssueKind != nullptr && !GuestWritable_nid_no_patch(outIssueKind, sizeof(const char*))) ||
        (outMessage != nullptr && !GuestWritable_nid_no_patch(outMessage, sizeof(const char*))) ||
        (outFilename != nullptr && !GuestWritable_nid_no_patch(outFilename, sizeof(const char*))) ||
        (outLine != nullptr && !GuestWritable_nid_no_patch(outLine, sizeof(unsigned))) ||
        (outCol != nullptr && !GuestWritable_nid_no_patch(outCol, sizeof(unsigned))) ||
        (outMemoryAddr != nullptr && !GuestWritable_nid_no_patch(outMemoryAddr, sizeof(char*)))) {
        GuestFault_nid_no_patch(__func__);
    }
    const auto& snapshot = UbsanRuntime::SnapshotCurrentReportData();
    const char* issueKindPtr = snapshot.issueKind;
    const char* messagePtr = snapshot.message;
    const char* filenamePtr = snapshot.filename;
    unsigned lineVal = snapshot.line;
    unsigned colVal = snapshot.col;
    char* memoryAddrVal = snapshot.memoryAddr;
    if ((outIssueKind != nullptr && !GuestCopyOut_nid_no_patch(outIssueKind, &issueKindPtr, sizeof(const char*))) ||
        (outMessage != nullptr && !GuestCopyOut_nid_no_patch(outMessage, &messagePtr, sizeof(const char*))) ||
        (outFilename != nullptr && !GuestCopyOut_nid_no_patch(outFilename, &filenamePtr, sizeof(const char*))) ||
        (outLine != nullptr && !GuestCopyOut_nid_no_patch(outLine, &lineVal, sizeof(unsigned))) ||
        (outCol != nullptr && !GuestCopyOut_nid_no_patch(outCol, &colVal, sizeof(unsigned))) ||
        (outMemoryAddr != nullptr && !GuestCopyOut_nid_no_patch(outMemoryAddr, &memoryAddrVal, sizeof(char*)))) {
        GuestFault_nid_no_patch(__func__);
    }
}

void APS5_VABI __ubsan_handle_add_overflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "+", false, __func__);
}

void APS5_VABI __ubsan_handle_add_overflow_abort(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "+", true, __func__);
}

void APS5_VABI __ubsan_handle_alignment_assumption(void* data, std::uintptr_t pointer, std::uintptr_t alignment, std::uintptr_t offset) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleAlignmentAssumption(data, pointer, alignment, offset, false, __func__);
}

void APS5_VABI __ubsan_handle_alignment_assumption_abort(void* data, std::uintptr_t pointer, std::uintptr_t alignment, std::uintptr_t offset) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleAlignmentAssumption(data, pointer, alignment, offset, true, __func__);
}

void APS5_VABI __ubsan_handle_builtin_unreachable(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleUnreachable(data, "unreachable-call", "execution reached an unreachable program point", __func__);
}

void APS5_VABI __ubsan_handle_divrem_overflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleDivremOverflow(data, lhs, rhs, false, __func__);
}

void APS5_VABI __ubsan_handle_divrem_overflow_abort(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleDivremOverflow(data, lhs, rhs, true, __func__);
}

void APS5_VABI __ubsan_handle_dynamic_type_cache_miss(void* data, std::uintptr_t pointer, std::uintptr_t hash) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleDynamicTypeCacheMiss(data, pointer, hash, false, __func__);
}

void APS5_VABI __ubsan_handle_dynamic_type_cache_miss_abort(void* data, std::uintptr_t pointer, std::uintptr_t hash) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleDynamicTypeCacheMiss(data, pointer, hash, true, __func__);
}

void APS5_VABI __ubsan_handle_float_cast_overflow(void* data, std::uintptr_t from) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFloatCastOverflow(data, from, false, __func__);
}

void APS5_VABI __ubsan_handle_float_cast_overflow_abort(void* data, std::uintptr_t from) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFloatCastOverflow(data, from, true, __func__);
}

void APS5_VABI __ubsan_handle_function_type_mismatch(void* data, std::uintptr_t function) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFunctionTypeMismatch(data, function, false, __func__);
}

void APS5_VABI __ubsan_handle_function_type_mismatch_abort(void* data, std::uintptr_t function) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFunctionTypeMismatch(data, function, true, __func__);
}

void APS5_VABI __ubsan_handle_function_type_mismatch_v1(void* data, std::uintptr_t function, std::uintptr_t calleeRtti, std::uintptr_t fnRtti) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFunctionTypeMismatchV1(data, function, calleeRtti, fnRtti, false, __func__);
}

void APS5_VABI __ubsan_handle_function_type_mismatch_v1_abort(void* data, std::uintptr_t function, std::uintptr_t calleeRtti, std::uintptr_t fnRtti) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleFunctionTypeMismatchV1(data, function, calleeRtti, fnRtti, true, __func__);
}

void APS5_VABI __ubsan_handle_implicit_conversion(void* data, std::uintptr_t src, std::uintptr_t dst) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleImplicitConversion(data, src, dst, false, __func__);
}

void APS5_VABI __ubsan_handle_implicit_conversion_abort(void* data, std::uintptr_t src, std::uintptr_t dst) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleImplicitConversion(data, src, dst, true, __func__);
}

void APS5_VABI __ubsan_handle_invalid_builtin(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleInvalidBuiltin(data, false, __func__);
}

void APS5_VABI __ubsan_handle_invalid_builtin_abort(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleInvalidBuiltin(data, true, __func__);
}

void APS5_VABI __ubsan_handle_load_invalid_value(void* data, std::uintptr_t val) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleLoadInvalidValue(data, val, false, __func__);
}

void APS5_VABI __ubsan_handle_load_invalid_value_abort(void* data, std::uintptr_t val) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleLoadInvalidValue(data, val, true, __func__);
}

void APS5_VABI __ubsan_handle_missing_return(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleUnreachable(data, "missing-return", "execution reached the end of a value-returning function without returning a value", __func__);
}

void APS5_VABI __ubsan_handle_mul_overflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "*", false, __func__);
}

void APS5_VABI __ubsan_handle_mul_overflow_abort(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "*", true, __func__);
}

void APS5_VABI __ubsan_handle_negate_overflow(void* data, std::uintptr_t oldVal) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNegateOverflow(data, oldVal, false, __func__);
}

void APS5_VABI __ubsan_handle_negate_overflow_abort(void* data, std::uintptr_t oldVal) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNegateOverflow(data, oldVal, true, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_arg(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullArg(data, false, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_arg_abort(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullArg(data, true, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_return(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturn(data, false, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_return_abort(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturn(data, true, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_return_v1(void* data, void* loc) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturnV1(data, loc, false, __func__);
}

void APS5_VABI __ubsan_handle_nonnull_return_v1_abort(void* data, void* loc) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturnV1(data, loc, true, __func__);
}

void APS5_VABI __ubsan_handle_nullability_arg(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullArg(data, false, __func__);
}

void APS5_VABI __ubsan_handle_nullability_arg_abort(void* data) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullArg(data, true, __func__);
}

void APS5_VABI __ubsan_handle_nullability_return_v1(void* data, void* loc) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturnV1(data, loc, false, __func__);
}

void APS5_VABI __ubsan_handle_nullability_return_v1_abort(void* data, void* loc) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleNonNullReturnV1(data, loc, true, __func__);
}

void APS5_VABI __ubsan_handle_out_of_bounds(void* data, std::uintptr_t index) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleOutOfBounds(data, index, false, __func__);
}

void APS5_VABI __ubsan_handle_out_of_bounds_abort(void* data, std::uintptr_t index) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleOutOfBounds(data, index, true, __func__);
}

void APS5_VABI __ubsan_handle_pointer_overflow(void* data, std::uintptr_t base, std::uintptr_t result) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandlePointerOverflow(data, base, result, false, __func__);
}

void APS5_VABI __ubsan_handle_pointer_overflow_abort(void* data, std::uintptr_t base, std::uintptr_t result) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandlePointerOverflow(data, base, result, true, __func__);
}

void APS5_VABI __ubsan_handle_shift_out_of_bounds(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleShiftOutOfBounds(data, lhs, rhs, false, __func__);
}

void APS5_VABI __ubsan_handle_shift_out_of_bounds_abort(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleShiftOutOfBounds(data, lhs, rhs, true, __func__);
}

void APS5_VABI __ubsan_handle_sub_overflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "-", false, __func__);
}

void APS5_VABI __ubsan_handle_sub_overflow_abort(void* data, std::uintptr_t lhs, std::uintptr_t rhs) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleBinaryOverflow(data, lhs, rhs, "-", true, __func__);
}

void APS5_VABI __ubsan_handle_type_mismatch(void* data, std::uintptr_t pointer) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleTypeMismatch(data, pointer, false, __func__);
}

void APS5_VABI __ubsan_handle_type_mismatch_abort(void* data, std::uintptr_t pointer) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleTypeMismatch(data, pointer, true, __func__);
}

void APS5_VABI __ubsan_handle_type_mismatch_v1(void* data, std::uintptr_t pointer) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleTypeMismatchV1(data, pointer, false, __func__);
}

void APS5_VABI __ubsan_handle_type_mismatch_v1_abort(void* data, std::uintptr_t pointer) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleTypeMismatchV1(data, pointer, true, __func__);
}

void APS5_VABI __ubsan_handle_vla_bound_not_positive(void* data, std::uintptr_t bound) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleVlaBoundNotPositive(data, bound, false, __func__);
}

void APS5_VABI __ubsan_handle_vla_bound_not_positive_abort(void* data, std::uintptr_t bound) {
    const UbsanRuntime::ErrnoGuard errnoGuard;
    UbsanRuntime::HandleVlaBoundNotPositive(data, bound, true, __func__);
}

int APS5_VABI __ubsan_vptr_type_cache() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

}
