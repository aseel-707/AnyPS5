#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <csignal>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

template<typename TAction>
void ExpectFault(const char* expectedExport, TAction action) {
    bool faulted = false;
    try {
        action();
    } catch (const std::runtime_error& error) {
        const std::string what = error.what();
        const std::string expectedPrefix = std::string(expectedExport) + " called with an input the console module faults on";
        Require(what.rfind(expectedPrefix, 0) == 0);
        Require(what.find("not implemented") == std::string::npos);
        faulted = true;
    }
    Require(faulted);
}

template<typename TAction>
void ExpectNotImplemented(const char* expectedExport, TAction action) {
    bool threw = false;
    try {
        action();
    } catch (const std::runtime_error& error) {
        const std::string what = error.what();
        Require(what == std::string(expectedExport) + " not implemented");
        threw = true;
    }
    Require(threw);
}

int gSymbolizeTargetGlobal = 42;

void SymbolizeTargetFunction() {}

class MountedReportCapture {
public:
    explicit MountedReportCapture(const std::string& filename) {
        const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        hostRoot = std::filesystem::temp_directory_path() / ("anyps5_asan_slice7_" + stamp);
        hostMount = hostRoot / "mount";
        Require(std::filesystem::create_directories(hostMount));
        guestMount = "/asan-slice7-" + stamp;
        guestFile = guestMount + "/" + filename;
        hostFile = hostMount / filename;
        AddPathAlias_nid_no_patch(guestMount.c_str(), hostMount.string().c_str());
        __sanitizer_set_report_path(guestFile.c_str());
    }

    ~MountedReportCapture() {
        __sanitizer_set_report_path(nullptr);
        RemovePathAlias_nid_no_patch(guestMount.c_str());
        std::error_code ec;
        std::filesystem::remove_all(hostRoot, ec);
    }

    std::string ReadAll() const {
        std::ifstream input(hostFile, std::ios::binary);
        if (!input) return {};
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    }

    const std::string& GuestMount() const { return guestMount; }
    const std::string& GuestFile() const { return guestFile; }
    const std::filesystem::path& HostRoot() const { return hostRoot; }
    const std::filesystem::path& HostFile() const { return hostFile; }

private:
    std::filesystem::path hostRoot;
    std::filesystem::path hostMount;
    std::filesystem::path hostFile;
    std::string guestMount;
    std::string guestFile;
};

void TestErrnoPreservedAndRevertedExports() {
    errno = 17;
    Require(__sancov_default_options() != nullptr);
    Require(std::strcmp(__sancov_default_options(), "") == 0);
    Require(errno == 17);

    const char* defaultPath = __sanitizer_get_report_path();
    Require(defaultPath != nullptr && std::strcmp(defaultPath, "stderr") == 0);
    Require(errno == 17);

    ExpectNotImplemented("__asan_poison_cxx_array_cookie", [] { __asan_poison_cxx_array_cookie(); });
    ExpectNotImplemented("__sanitizer_purge_allocator", [] { __sanitizer_purge_allocator(); });
    ExpectNotImplemented("__sanitizer_sandbox_on_notify", [] { __sanitizer_sandbox_on_notify(); });
    ExpectNotImplemented("__sanitizer_set_death_callback", [] { __sanitizer_set_death_callback(); });
    ExpectNotImplemented("__sanitizer_set_report_fd", [] { __sanitizer_set_report_fd(); });
}

void TestOptionDataExport() {
    Require(__asan_option_detect_stack_use_after_return == 0);
    __asan_option_detect_stack_use_after_return = 1;
    Require(__asan_option_detect_stack_use_after_return == 1);
    __asan_option_detect_stack_use_after_return = 0;
}

void TestFiberSwitching() {
    errno = 23;
    std::array<std::uint8_t, 256> fiberStackA{};
    std::array<std::uint8_t, 512> fiberStackB{};

    void* savedA = nullptr;
    __sanitizer_start_switch_fiber(&savedA, fiberStackA.data(), fiberStackA.size());
    Require(savedA != nullptr);
    Require(errno == 23);

    const void* oldBottom = reinterpret_cast<const void*>(0x1234);
    std::size_t oldSize = 999;
    __sanitizer_finish_switch_fiber(savedA, &oldBottom, &oldSize);
    Require(oldBottom == nullptr);
    Require(oldSize == 0);
    Require(errno == 23);

    void* savedB = nullptr;
    __sanitizer_start_switch_fiber(&savedB, fiberStackB.data(), fiberStackB.size());
    Require(savedB != nullptr && savedB != savedA);
    __sanitizer_finish_switch_fiber(savedB, &oldBottom, &oldSize);
    Require(oldBottom == fiberStackA.data());
    Require(oldSize == fiberStackA.size());
    Require(errno == 23);

    auto* badPtr = reinterpret_cast<void**>(0x1000);
    ExpectFault("__sanitizer_start_switch_fiber", [&] { __sanitizer_start_switch_fiber(badPtr, fiberStackA.data(), fiberStackA.size()); });
    ExpectFault("__sanitizer_finish_switch_fiber", [&] { __sanitizer_finish_switch_fiber(nullptr, reinterpret_cast<const void**>(0x1000), &oldSize); });
    ExpectFault("__sanitizer_finish_switch_fiber", [&] { __sanitizer_finish_switch_fiber(nullptr, &oldBottom, reinterpret_cast<std::size_t*>(0x1000)); });
    Require(errno == 23);
}

void TestCoverageExports() {
    errno = 29;
    std::array<std::uint32_t, 4> guards{0, 0, 0, 0};
    __sanitizer_cov_trace_pc_guard_init(guards.data(), guards.data() + guards.size());
    Require(guards[0] != 0);
    Require(guards[1] == guards[0] + 1);
    Require(guards[2] == guards[0] + 2);
    Require(guards[3] == guards[0] + 3);
    Require(errno == 29);

    const std::uint32_t firstId = guards[0];
    __sanitizer_cov_trace_pc_guard_init(guards.data(), guards.data() + guards.size());
    Require(guards[0] == firstId);

    __sanitizer_cov_trace_pc_guard_init(guards.data(), guards.data());

    for (std::size_t i = 0; i < 70000; ++i) {
        __sanitizer_cov_trace_pc_guard(&guards[0]);
    }
    __sanitizer_cov_trace_pc_guard(&guards[2]);
    std::uint32_t zeroGuard = 0;
    __sanitizer_cov_trace_pc_guard(&zeroGuard);
    Require(errno == 29);

    {
        MountedReportCapture capture("cov_guard.log");
        __sanitizer_dump_trace_pc_guard_coverage();
        const std::string output = capture.ReadAll();
        Require(output.find("SanitizerCoverage: dump") != std::string::npos);
        Require(output.find(": 2 PCs\n") != std::string::npos);
    }
    {
        MountedReportCapture capture("cov_dump.log");
        __sanitizer_cov_dump();
        const std::string output = capture.ReadAll();
        Require(output.find("SanitizerCoverage: dump") != std::string::npos);
    }
    {
        MountedReportCapture capture("cov_explicit.log");
        std::array<std::uintptr_t, 3> pcs{0x1000, 0, 0x2000};
        __sanitizer_dump_coverage(pcs.data(), pcs.size());
        const std::string output = capture.ReadAll();
        Require(output.find("explicit dump") != std::string::npos);
        Require(output.find("2/3 PCs") != std::string::npos);
        Require(output.find("0x1000") != std::string::npos);
        Require(output.find("0x2000") != std::string::npos);
    }
    __sanitizer_dump_coverage(nullptr, 0);

#if defined(__linux__) || defined(__APPLE__)
    {
        const long pageSizeRaw = ::sysconf(_SC_PAGESIZE);
        Require(pageSizeRaw > 0);
        const auto pageSize = static_cast<std::size_t>(pageSizeRaw);
        void* region = ::mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(region != MAP_FAILED);
        std::memset(region, 0, pageSize * 2);
        auto* partialGuards = static_cast<std::uint32_t*>(region);
        const std::size_t guardCount = (pageSize * 2) / sizeof(std::uint32_t);
        Require(::mprotect(static_cast<std::uint8_t*>(region) + pageSize, pageSize, PROT_READ) == 0);
        ExpectFault("__sanitizer_cov_trace_pc_guard_init", [&] {
            __sanitizer_cov_trace_pc_guard_init(partialGuards, partialGuards + guardCount);
        });
        Require(partialGuards[0] == 0);
        Require(::mprotect(static_cast<std::uint8_t*>(region) + pageSize, pageSize, PROT_READ | PROT_WRITE) == 0);
        __sanitizer_cov_trace_pc_guard_init(partialGuards, partialGuards + guardCount);
        Require(partialGuards[0] != 0);
        Require(partialGuards[guardCount - 1] != 0);
        const std::uint32_t retryFirst = partialGuards[0];
        __sanitizer_cov_trace_pc_guard_init(partialGuards, partialGuards + guardCount);
        Require(partialGuards[0] == retryFirst);
        ::munmap(region, pageSize * 2);
    }
#endif

    errno = 29;
    ExpectFault("__sanitizer_cov_trace_pc_guard", [&] { __sanitizer_cov_trace_pc_guard(nullptr); });
    ExpectFault("__sanitizer_cov_trace_pc_guard", [&] { __sanitizer_cov_trace_pc_guard(reinterpret_cast<std::uint32_t*>(0x1000)); });
    ExpectFault("__sanitizer_cov_trace_pc_guard_init", [&] {
        __sanitizer_cov_trace_pc_guard_init(reinterpret_cast<std::uint32_t*>(0x1000),
                                            reinterpret_cast<std::uint32_t*>(0x1010));
    });
    ExpectFault("__sanitizer_cov_trace_pc_guard_init", [&] { __sanitizer_cov_trace_pc_guard_init(guards.data() + 2, guards.data()); });
    ExpectFault("__sanitizer_dump_coverage", [&] { __sanitizer_dump_coverage(nullptr, 4); });
    ExpectFault("__sanitizer_dump_coverage", [&] { __sanitizer_dump_coverage(reinterpret_cast<const std::uintptr_t*>(0x1000), 2); });
    Require(errno == 29);
}

void TestHooksStacksAndPointerPairs() {
    errno = 31;
    std::array<std::uint8_t, 64> adjacentBlocks{};
    std::uint8_t* blockA = adjacentBlocks.data();
    std::uint8_t* blockB = adjacentBlocks.data() + 32;
    std::array<std::uint8_t, 32> isolatedBlock{};

    __sanitizer_malloc_hook(blockA, 32);
    __sanitizer_malloc_hook(blockB, 32);
    __sanitizer_malloc_hook(isolatedBlock.data(), isolatedBlock.size());
    Require(errno == 31);

    Require(__asan_update_allocation_context(nullptr) == 0);
    Require(__asan_update_allocation_context(reinterpret_cast<void*>(0x1000)) == 0);
    Require(__asan_update_allocation_context(blockA) == 1);
    Require(errno == 31);

    std::array<void*, 16> trace{};
    std::int32_t tid = 0;
    const std::size_t allocFrames = __asan_get_alloc_stack(blockA, trace.data(), trace.size(), &tid);
    Require(allocFrames > 0);
    Require(tid > 0);
    Require(__asan_get_alloc_stack(blockB, trace.data(), trace.size(), &tid) == 0);
    Require(errno == 31);

    {
        MountedReportCapture capture("ptr_valid.log");
        __sanitizer_ptr_cmp(blockA, blockA + 16);
        __sanitizer_ptr_sub(blockA + 16, blockA);
        __sanitizer_ptr_cmp(isolatedBlock.data(), isolatedBlock.data() + isolatedBlock.size());
        const std::string output = capture.ReadAll();
        Require(output.empty());
    }
    {
        MountedReportCapture capture("ptr_adjacent_mismatch.log");
        __sanitizer_ptr_cmp(blockA + 8, blockB);
        __sanitizer_ptr_sub(blockA + 8, blockB);
        const std::string output = capture.ReadAll();
        Require(output.find("invalid-pointer-pair") != std::string::npos);
    }

    errno = 31;
    __sanitizer_free_hook(blockA);
    __sanitizer_free_hook(blockB);
    __sanitizer_free_hook(isolatedBlock.data());
    std::int32_t freeTid = 0;
    const std::size_t freeFrames = __asan_get_free_stack(blockA, trace.data(), trace.size(), &freeTid);
    Require(freeFrames > 0);
    Require(freeTid > 0);
    Require(__asan_get_alloc_stack(blockA, trace.data(), trace.size(), &tid) == 0);

    ExpectFault("__asan_get_alloc_stack", [&] { __asan_get_alloc_stack(blockA, nullptr, 4, &tid); });
    ExpectFault("__asan_get_alloc_stack", [&] { __asan_get_alloc_stack(blockA, reinterpret_cast<void**>(0x1000), 4, &tid); });
    ExpectFault("__asan_get_alloc_stack", [&] { __asan_get_alloc_stack(blockA, trace.data(), 4, reinterpret_cast<std::int32_t*>(0x1000)); });
    ExpectFault("__asan_get_free_stack", [&] { __asan_get_free_stack(blockA, nullptr, 4, &freeTid); });
    ExpectFault("__asan_get_free_stack", [&] { __asan_get_free_stack(blockA, reinterpret_cast<void**>(0x1000), 4, &freeTid); });
    ExpectFault("__asan_get_free_stack", [&] { __asan_get_free_stack(blockA, trace.data(), 4, reinterpret_cast<std::int32_t*>(0x1000)); });
    Require(errno == 31);
}

void TestHeapStatsAndUnmappedBytes() {
    errno = 37;
    void* alloc = ApplicationHeapAllocate_nid_no_patch(4096);
    Require(alloc != nullptr);

    MallocManagedSize stats{};
    stats.size = sizeof(MallocManagedSize);
    stats.version = 1;
    Require(__asan_malloc_stats(&stats) == 0);
    Require(stats.currentInuseSize >= 4096);
    Require(stats.currentSystemSize >= stats.currentInuseSize);
    Require(stats.maxSystemSize >= stats.currentSystemSize);
    Require(errno == 37);

    MallocManagedSize badVersion{};
    badVersion.size = sizeof(MallocManagedSize);
    badVersion.version = 2;
    Require(__asan_malloc_stats(&badVersion) == 1);

#if defined(__linux__) || defined(__APPLE__)
    {
        const long pageSizeRaw = ::sysconf(_SC_PAGESIZE);
        Require(pageSizeRaw > 0);
        const auto pageSize = static_cast<std::size_t>(pageSizeRaw);
        void* region = ::mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(region != MAP_FAILED);
        Require(::mprotect(static_cast<std::uint8_t*>(region) + pageSize, pageSize, PROT_NONE) == 0);
        auto* boundaryHeader = reinterpret_cast<std::uint16_t*>(static_cast<std::uint8_t*>(region) + pageSize - 4);
        boundaryHeader[0] = 4;
        boundaryHeader[1] = 1;
        Require(::mprotect(region, pageSize, PROT_READ) == 0);
        Require(__asan_malloc_stats(boundaryHeader) == 1);
        ::munmap(region, pageSize * 2);
    }
#endif

    errno = 37;
    const std::size_t unmapped = __sanitizer_get_unmapped_bytes();
    Require(unmapped <= stats.maxSystemSize);
    Require(errno == 37);

    {
        MountedReportCapture capture("stats.log");
        __asan_print_accumulated_stats();
        const std::string output = capture.ReadAll();
        Require(output.find("Stats:") != std::string::npos);
        Require(output.find("hooks:") != std::string::npos);
    }

    ApplicationHeapFree_nid_no_patch(alloc);

    errno = 37;
    ExpectFault("__asan_malloc_stats", [&] { __asan_malloc_stats(nullptr); });
    ExpectFault("__asan_malloc_stats", [&] { __asan_malloc_stats(reinterpret_cast<void*>(0x1000)); });
    Require(errno == 37);
}

void TestReportPathStackAndSymbolize() {
    errno = 41;
    {
        MountedReportCapture capture("mounted.log");
        const char* snapshot = __sanitizer_get_report_path();
        Require(snapshot != nullptr && std::strcmp(snapshot, capture.GuestFile().c_str()) == 0);
        __sanitizer_print_stack_trace();
        const std::string output = capture.ReadAll();
        Require(output.find("#0 ") != std::string::npos);

        const std::string traversalPath = capture.GuestMount() + "/../escaped.log";
        __sanitizer_set_report_path(traversalPath.c_str());
        __sanitizer_print_stack_trace();
        Require(!std::filesystem::exists(capture.HostRoot() / "escaped.log"));
    }

    errno = 41;
    Require(std::strcmp(__sanitizer_get_report_path(), "stderr") == 0);
    ExpectFault("__sanitizer_set_report_path", [&] { __sanitizer_set_report_path(reinterpret_cast<const char*>(0x1000)); });
    Require(errno == 41);

    std::array<char, 256> outBuf{};
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p %m %o %%", outBuf.data(), outBuf.size());
    Require(std::strstr(outBuf.data(), "0x") != nullptr);
    Require(std::strchr(outBuf.data(), '%') != nullptr);
    Require(errno == 41);

    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%m", outBuf.data(), outBuf.size());
    Require(std::strchr(outBuf.data(), '/') == nullptr);
    Require(std::strchr(outBuf.data(), '\\') == nullptr);

    __sanitizer_symbolize_global(&gSymbolizeTargetGlobal, "%g %p %m %%", outBuf.data(), outBuf.size());
    Require(std::strstr(outBuf.data(), "0x") != nullptr);
    Require(std::strchr(outBuf.data(), '%') != nullptr);
    Require(errno == 41);

    std::array<char, 4> tinyBuf{'x', 'x', 'x', 'x'};
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p", tinyBuf.data(), tinyBuf.size());
    Require(tinyBuf[3] == '\0');
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p", nullptr, 0);
    __sanitizer_symbolize_global(&gSymbolizeTargetGlobal, "%p", nullptr, 0);

    ExpectFault("__sanitizer_symbolize_pc", [&] { __sanitizer_symbolize_pc(nullptr, nullptr, outBuf.data(), outBuf.size()); });
    ExpectFault("__sanitizer_symbolize_pc", [&] { __sanitizer_symbolize_pc(nullptr, reinterpret_cast<const char*>(0x1000), outBuf.data(), outBuf.size()); });
    ExpectFault("__sanitizer_symbolize_pc", [&] { __sanitizer_symbolize_pc(nullptr, "%p", nullptr, 16); });
    ExpectFault("__sanitizer_symbolize_pc", [&] { __sanitizer_symbolize_pc(nullptr, "%p", reinterpret_cast<char*>(0x1000), 16); });
    ExpectFault("__sanitizer_symbolize_global", [&] { __sanitizer_symbolize_global(nullptr, nullptr, outBuf.data(), outBuf.size()); });
    ExpectFault("__sanitizer_symbolize_global", [&] { __sanitizer_symbolize_global(nullptr, reinterpret_cast<const char*>(0x1000), outBuf.data(), outBuf.size()); });
    ExpectFault("__sanitizer_symbolize_global", [&] { __sanitizer_symbolize_global(nullptr, "%p", nullptr, 16); });
    ExpectFault("__sanitizer_symbolize_global", [&] { __sanitizer_symbolize_global(nullptr, "%p", reinterpret_cast<char*>(0x1000), 16); });
    Require(errno == 41);
}

void TestBrokenPipeReportTolerance() {
#if defined(__linux__) || defined(__APPLE__)
    struct sigaction defaultAction{};
    defaultAction.sa_handler = SIG_DFL;
    sigemptyset(&defaultAction.sa_mask);
    struct sigaction savedAction{};
    Require(::sigaction(SIGPIPE, &defaultAction, &savedAction) == 0);

    sigset_t pipeSet{};
    sigemptyset(&pipeSet);
    sigaddset(&pipeSet, SIGPIPE);
    sigset_t savedMask{};
    Require(::pthread_sigmask(SIG_UNBLOCK, &pipeSet, &savedMask) == 0);

    int pipeFds[2] = {-1, -1};
    Require(::pipe(pipeFds) == 0);
    Require(::close(pipeFds[0]) == 0);

    const int savedStderr = ::dup(STDERR_FILENO);
    const int savedStdout = ::dup(STDOUT_FILENO);
    Require(savedStderr >= 0 && savedStdout >= 0);
    Require(::dup2(pipeFds[1], STDERR_FILENO) >= 0);

    errno = 43;
    __sanitizer_set_report_path("stderr");
    __sanitizer_print_stack_trace();
    Require(errno == 43);

    {
        MountedReportCapture capture("ignored.log");
        const std::filesystem::path dirPath = capture.HostFile().parent_path() / "as_dir";
        Require(std::filesystem::create_directories(dirPath));
        const std::string dirGuestPath = capture.GuestMount() + "/as_dir";
        errno = 43;
        __sanitizer_set_report_path(dirGuestPath.c_str());
        __sanitizer_print_stack_trace();
        Require(errno == 43);

        __sanitizer_set_report_path("/nonexistent_asan_slice7_broken_pipe_mount/report.log");
        __sanitizer_print_stack_trace();
        Require(errno == 43);
    }

    Require(::dup2(pipeFds[1], STDOUT_FILENO) >= 0);
    errno = 43;
    __sanitizer_set_report_path("stdout");
    __sanitizer_print_stack_trace();
    Require(errno == 43);

    __sanitizer_set_report_path(nullptr);
    Require(::dup2(savedStderr, STDERR_FILENO) >= 0);
    Require(::dup2(savedStdout, STDOUT_FILENO) >= 0);
    Require(::close(savedStderr) == 0);
    Require(::close(savedStdout) == 0);
    Require(::close(pipeFds[1]) == 0);

    struct sigaction afterAction{};
    Require(::sigaction(SIGPIPE, nullptr, &afterAction) == 0);
    Require(afterAction.sa_handler == SIG_DFL);

    sigset_t afterMask{};
    Require(::pthread_sigmask(SIG_SETMASK, nullptr, &afterMask) == 0);
    Require(sigismember(&afterMask, SIGPIPE) == 0);

    sigset_t pendingMask{};
    sigemptyset(&pendingMask);
    Require(::sigpending(&pendingMask) == 0);
    Require(sigismember(&pendingMask, SIGPIPE) == 0);

    Require(::pthread_sigmask(SIG_SETMASK, &savedMask, nullptr) == 0);
    Require(::sigaction(SIGPIPE, &savedAction, nullptr) == 0);
#endif
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestErrnoPreservedAndRevertedExports();
    TestOptionDataExport();
    TestFiberSwitching();
    TestCoverageExports();
    TestHooksStacksAndPointerPairs();
    TestHeapStatsAndUnmappedBytes();
    TestReportPathStackAndSymbolize();
    TestBrokenPipeReportTolerance();
    return 0;
}
