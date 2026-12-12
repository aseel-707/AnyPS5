#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

template<typename TAction>
void ExpectFault(TAction action) {
    bool faulted = false;
    try {
        action();
    } catch (const std::exception&) {
        faulted = true;
    }
    Require(faulted);
}

void APS5_VABI DummyDeathCallback() {}

int gSymbolizeTargetGlobal = 42;

void SymbolizeTargetFunction() {}

#if defined(__linux__) || defined(__APPLE__)
class PipeCapture {
public:
    PipeCapture() {
        Require(::pipe(fds) == 0);
        __sanitizer_set_report_fd(reinterpret_cast<void*>(static_cast<std::intptr_t>(fds[1])));
    }

    ~PipeCapture() {
        __sanitizer_set_report_fd(reinterpret_cast<void*>(static_cast<std::intptr_t>(-1)));
        if (fds[1] >= 0) ::close(fds[1]);
        if (fds[0] >= 0) ::close(fds[0]);
    }

    std::string ReadAll() {
        if (fds[1] >= 0) {
            ::close(fds[1]);
            fds[1] = -1;
        }
        std::string output;
        char buffer[512] = {};
        for (;;) {
            const ssize_t count = ::read(fds[0], buffer, sizeof(buffer));
            if (count <= 0) break;
            output.append(buffer, static_cast<std::size_t>(count));
        }
        return output;
    }

private:
    int fds[2]{-1, -1};
};
#endif

void TestErrnoPreserved() {
    errno = 17;
    Require(__sancov_default_options() != nullptr);
    Require(std::strcmp(__sancov_default_options(), "") == 0);
    Require(errno == 17);

    __sanitizer_set_death_callback(&DummyDeathCallback);
    Require(errno == 17);

    __sanitizer_set_death_callback(nullptr);
    Require(errno == 17);

    const char* defaultPath = __sanitizer_get_report_path();
    Require(defaultPath != nullptr && std::strcmp(defaultPath, "stderr") == 0);
    Require(errno == 17);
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
    ExpectFault([&] { __sanitizer_start_switch_fiber(badPtr, fiberStackA.data(), fiberStackA.size()); });
    ExpectFault([&] { __sanitizer_finish_switch_fiber(nullptr, reinterpret_cast<const void**>(0x1000), &oldSize); });
    ExpectFault([&] { __sanitizer_finish_switch_fiber(nullptr, &oldBottom, reinterpret_cast<std::size_t*>(0x1000)); });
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

    __sanitizer_cov_trace_pc_guard(&guards[0]);
    __sanitizer_cov_trace_pc_guard(&guards[2]);
    std::uint32_t zeroGuard = 0;
    __sanitizer_cov_trace_pc_guard(&zeroGuard);
    Require(errno == 29);

#if defined(__linux__) || defined(__APPLE__)
    {
        PipeCapture capture;
        __sanitizer_dump_trace_pc_guard_coverage();
        const std::string output = capture.ReadAll();
        Require(output.find("SanitizerCoverage: dump") != std::string::npos);
        Require(output.find("2 PCs") != std::string::npos);
    }
    {
        PipeCapture capture;
        __sanitizer_cov_dump();
        const std::string output = capture.ReadAll();
        Require(output.find("SanitizerCoverage: dump") != std::string::npos);
    }
    {
        PipeCapture capture;
        std::array<std::uintptr_t, 3> pcs{0x1000, 0, 0x2000};
        __sanitizer_dump_coverage(pcs.data(), pcs.size());
        const std::string output = capture.ReadAll();
        Require(output.find("explicit dump") != std::string::npos);
        Require(output.find("2/3 PCs") != std::string::npos);
        Require(output.find("0x1000") != std::string::npos);
        Require(output.find("0x2000") != std::string::npos);
    }
#else
    __sanitizer_dump_trace_pc_guard_coverage();
    __sanitizer_cov_dump();
    std::array<std::uintptr_t, 2> pcs{0x1000, 0x2000};
    __sanitizer_dump_coverage(pcs.data(), pcs.size());
#endif
    __sanitizer_dump_coverage(nullptr, 0);

    ExpectFault([&] { __sanitizer_cov_trace_pc_guard(nullptr); });
    ExpectFault([&] { __sanitizer_cov_trace_pc_guard(reinterpret_cast<std::uint32_t*>(0x1000)); });
    ExpectFault([&] {
        __sanitizer_cov_trace_pc_guard_init(reinterpret_cast<std::uint32_t*>(0x1000),
                                            reinterpret_cast<std::uint32_t*>(0x1010));
    });
    ExpectFault([&] { __sanitizer_cov_trace_pc_guard_init(guards.data() + 2, guards.data()); });
    ExpectFault([&] { __sanitizer_dump_coverage(nullptr, 4); });
    ExpectFault([&] { __sanitizer_dump_coverage(reinterpret_cast<const std::uintptr_t*>(0x1000), 2); });
    Require(errno == 29);
}

void TestHooksStacksCookiesAndPointerPairs() {
    errno = 31;
    std::array<std::uint8_t, 64> blockA{};
    std::array<std::uint8_t, 64> blockB{};

    __sanitizer_malloc_hook(blockA.data(), blockA.size());
    __sanitizer_malloc_hook(blockB.data(), blockB.size());
    Require(errno == 31);

    Require(__asan_update_allocation_context(nullptr) == 0);
    Require(__asan_update_allocation_context(reinterpret_cast<void*>(0x1000)) == 0);
    Require(__asan_update_allocation_context(blockA.data()) == 1);
    Require(errno == 31);

    std::array<void*, 16> trace{};
    std::int32_t tid = 0;
    const std::size_t allocFrames = __asan_get_alloc_stack(blockA.data(), trace.data(), trace.size(), &tid);
    Require(allocFrames > 0);
    Require(tid > 0);
    Require(__asan_get_alloc_stack(blockB.data(), trace.data(), trace.size(), &tid) == 0);
    Require(errno == 31);

    std::size_t cookie = 0x12345678u;
    __asan_poison_cxx_array_cookie(nullptr);
    __asan_poison_cxx_array_cookie(&cookie);
    Require(cookie == 0x12345678u);
    ExpectFault([&] { __asan_poison_cxx_array_cookie(reinterpret_cast<void*>(0x1000)); });

    __sanitizer_ptr_cmp(blockA.data(), blockA.data() + 16);
    __sanitizer_ptr_sub(blockA.data() + 32, blockA.data());
#if defined(__linux__) || defined(__APPLE__)
    {
        PipeCapture capture;
        __sanitizer_ptr_cmp(blockA.data(), blockB.data());
        __sanitizer_ptr_sub(blockA.data(), blockB.data());
        const std::string output = capture.ReadAll();
        Require(output.find("invalid-pointer-pair") != std::string::npos);
    }
#else
    __sanitizer_ptr_cmp(blockA.data(), blockB.data());
    __sanitizer_ptr_sub(blockA.data(), blockB.data());
#endif

    __sanitizer_free_hook(blockA.data());
    std::int32_t freeTid = 0;
    const std::size_t freeFrames = __asan_get_free_stack(blockA.data(), trace.data(), trace.size(), &freeTid);
    Require(freeFrames > 0);
    Require(freeTid > 0);
    Require(__asan_get_alloc_stack(blockA.data(), trace.data(), trace.size(), &tid) == 0);

    __sanitizer_purge_allocator();
    Require(__asan_get_free_stack(blockA.data(), trace.data(), trace.size(), &freeTid) == 0);

    ExpectFault([&] { __asan_get_alloc_stack(blockA.data(), nullptr, 4, &tid); });
    ExpectFault([&] { __asan_get_alloc_stack(blockA.data(), reinterpret_cast<void**>(0x1000), 4, &tid); });
    ExpectFault([&] { __asan_get_alloc_stack(blockA.data(), trace.data(), 4, reinterpret_cast<std::int32_t*>(0x1000)); });
    ExpectFault([&] { __asan_get_free_stack(blockA.data(), nullptr, 4, &freeTid); });
    ExpectFault([&] { __asan_get_free_stack(blockA.data(), reinterpret_cast<void**>(0x1000), 4, &freeTid); });
    ExpectFault([&] { __asan_get_free_stack(blockA.data(), trace.data(), 4, reinterpret_cast<std::int32_t*>(0x1000)); });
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

    const std::size_t unmapped = __sanitizer_get_unmapped_bytes();
    Require(unmapped <= stats.maxSystemSize);
    Require(errno == 37);

#if defined(__linux__) || defined(__APPLE__)
    {
        PipeCapture capture;
        __asan_print_accumulated_stats();
        const std::string output = capture.ReadAll();
        Require(output.find("Stats:") != std::string::npos);
        Require(output.find("hooks:") != std::string::npos);
    }
#else
    __asan_print_accumulated_stats();
#endif

    ApplicationHeapFree_nid_no_patch(alloc);

    ExpectFault([&] { __asan_malloc_stats(nullptr); });
    ExpectFault([&] { __asan_malloc_stats(reinterpret_cast<void*>(0x1000)); });
    Require(errno == 37);
}

void TestReportPathSandboxStackAndSymbolize() {
    errno = 41;
    __sanitizer_set_report_path("/tmp/anyps5_asan_slice7_test.log");
    Require(std::strcmp(__sanitizer_get_report_path(), "/tmp/anyps5_asan_slice7_test.log") == 0);
    __sanitizer_set_report_path(nullptr);
    Require(std::strcmp(__sanitizer_get_report_path(), "stderr") == 0);
    ExpectFault([&] { __sanitizer_set_report_path(reinterpret_cast<const char*>(0x1000)); });
    Require(errno == 41);

    int dummy = 7;
    __sanitizer_sandbox_on_notify(nullptr);
    __sanitizer_sandbox_on_notify(&dummy);
    ExpectFault([&] { __sanitizer_sandbox_on_notify(reinterpret_cast<void*>(0x1000)); });
    Require(errno == 41);

#if defined(__linux__) || defined(__APPLE__)
    {
        PipeCapture capture;
        __sanitizer_print_stack_trace();
        const std::string output = capture.ReadAll();
        Require(output.find("#0 ") != std::string::npos);
    }
#else
    __sanitizer_print_stack_trace();
#endif

    std::array<char, 256> outBuf{};
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p %m %o %%", outBuf.data(), outBuf.size());
    Require(std::strstr(outBuf.data(), "0x") != nullptr);
    Require(std::strchr(outBuf.data(), '%') != nullptr);
    Require(errno == 41);

    __sanitizer_symbolize_global(&gSymbolizeTargetGlobal, "%g %p %m %%", outBuf.data(), outBuf.size());
    Require(std::strstr(outBuf.data(), "0x") != nullptr);
    Require(std::strchr(outBuf.data(), '%') != nullptr);
    Require(errno == 41);

    std::array<char, 4> tinyBuf{'x', 'x', 'x', 'x'};
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p", tinyBuf.data(), tinyBuf.size());
    Require(tinyBuf[3] == '\0');
    __sanitizer_symbolize_pc(reinterpret_cast<void*>(&SymbolizeTargetFunction), "%p", nullptr, 0);
    __sanitizer_symbolize_global(&gSymbolizeTargetGlobal, "%p", nullptr, 0);

    ExpectFault([&] { __sanitizer_symbolize_pc(nullptr, nullptr, outBuf.data(), outBuf.size()); });
    ExpectFault([&] { __sanitizer_symbolize_pc(nullptr, reinterpret_cast<const char*>(0x1000), outBuf.data(), outBuf.size()); });
    ExpectFault([&] { __sanitizer_symbolize_pc(nullptr, "%p", nullptr, 16); });
    ExpectFault([&] { __sanitizer_symbolize_pc(nullptr, "%p", reinterpret_cast<char*>(0x1000), 16); });
    ExpectFault([&] { __sanitizer_symbolize_global(nullptr, nullptr, outBuf.data(), outBuf.size()); });
    ExpectFault([&] { __sanitizer_symbolize_global(nullptr, reinterpret_cast<const char*>(0x1000), outBuf.data(), outBuf.size()); });
    ExpectFault([&] { __sanitizer_symbolize_global(nullptr, "%p", nullptr, 16); });
    ExpectFault([&] { __sanitizer_symbolize_global(nullptr, "%p", reinterpret_cast<char*>(0x1000), 16); });
    Require(errno == 41);
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestErrnoPreserved();
    TestOptionDataExport();
    TestFiberSwitching();
    TestCoverageExports();
    TestHooksStacksCookiesAndPointerPairs();
    TestHeapStatsAndUnmappedBytes();
    TestReportPathSandboxStackAndSymbolize();
    return 0;
}
