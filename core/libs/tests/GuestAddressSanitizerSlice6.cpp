#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

struct TestGlobalSourceLocation {
    const char* filename;
    std::int32_t lineNo;
    std::int32_t columnNo;
};

struct TestAsanGlobal {
    std::uintptr_t beg;
    std::uintptr_t size;
    std::uintptr_t sizeWithRedzone;
    const char* name;
    const char* moduleName;
    std::uintptr_t hasDynamicInit;
    TestGlobalSourceLocation* location;
    std::uintptr_t odrIndicator;
};

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "GuestAddressSanitizerSlice6 failed: %s\n", message);
        std::abort();
    }
}

template <class TCall>
void RequireGuestFaultKeepingErrno(TCall call, const char* funcName, const char* message) {
    errno = 73;
    const auto beforeNotImplemented = NotImplementedCalls_nid_no_patch();
    bool faulted = false;
    try {
        call();
    } catch (const std::runtime_error& error) {
        const std::string expected = std::string(funcName) + " called with an input the console module faults on";
        faulted = std::string(error.what()).starts_with(expected);
    }
    Require(faulted, message);
    Require(errno == 73, "errno must be preserved across GuestFault");
    Require(NotImplementedCalls_nid_no_patch() == beforeNotImplemented, "NotImplementedCalls must not increment");
}

struct CallbackCapture {
    int calls = 0;
    std::string lastReport;
    void* observedAddress = nullptr;
    int observedAccessType = -1;
    std::size_t observedAccessSize = 0;
    std::string observedDescription;
};

CallbackCapture g_callbackCapture;

void APS5_VABI OnAsanErrorReport(const char* report) {
    ++g_callbackCapture.calls;
    g_callbackCapture.lastReport = report != nullptr ? report : "";
    g_callbackCapture.observedAddress = __asan_get_report_address();
    g_callbackCapture.observedAccessType = __asan_get_report_access_type();
    g_callbackCapture.observedAccessSize = __asan_get_report_access_size();
    const char* desc = __asan_get_report_description();
    g_callbackCapture.observedDescription = desc != nullptr ? desc : "";
}

void VerifyReportState(
    std::uintptr_t expectedAddr,
    int expectedAccessType,
    std::size_t expectedSize,
    std::uint32_t expectedExp,
    const char* expectedDesc) {
    Require(__asan_report_present() == 1, "report should be present");
    Require(__asan_get_report_address() == reinterpret_cast<void*>(expectedAddr), "report address mismatch");
    Require(__asan_get_report_access_type() == expectedAccessType, "report access type mismatch");
    Require(__asan_get_report_access_size() == expectedSize, "report access size mismatch");
    Require(__asan_get_report_pc() != nullptr, "report pc should be non-null");
    Require(__asan_get_report_bp() != nullptr, "report bp should be non-null");
    Require(__asan_get_report_sp() != nullptr, "report sp should be non-null");

    const char* desc = __asan_get_report_description();
    Require(desc != nullptr, "report description should be non-null");
    Require(std::strcmp(desc, expectedDesc) == 0, "report description mismatch");
    Require(GuestReadable_nid_no_patch(desc, std::strlen(desc) + 1), "report description must be guest-readable");

    const char* report = __asan_current_error_report();
    const std::size_t reportSize = __asan_current_error_report_size();
    Require(report != nullptr && reportSize > 0, "current error report should be non-empty");
    Require(std::strlen(report) == reportSize, "report size must match strlen");
    Require(GuestReadable_nid_no_patch(report, reportSize + 1), "report buffer must be guest-readable");

    const std::string reportStr(report, reportSize);
    const std::string expToken = "(experiment " + std::to_string(expectedExp) + ")";
    Require(reportStr.find(expToken) != std::string::npos, "report must include experiment id");
    Require(reportStr.find(expectedDesc) != std::string::npos, "report must include description");
    Require(reportStr.find(expectedAccessType == 1 ? "WRITE" : "READ") != std::string::npos, "report must include access direction");
}

void TestInitialEmptyState() {
    Require(__asan_report_present() == 0, "initial report_present must be 0");
    Require(__asan_get_report_pc() == nullptr, "initial report_pc must be null");
    Require(__asan_get_report_bp() == nullptr, "initial report_bp must be null");
    Require(__asan_get_report_sp() == nullptr, "initial report_sp must be null");
    Require(__asan_get_report_address() == nullptr, "initial report_address must be null");
    Require(__asan_get_report_access_type() == 0, "initial report_access_type must be 0");
    Require(__asan_get_report_access_size() == 0, "initial report_access_size must be 0");
    Require(__asan_get_report_description() == nullptr, "initial report_description must be null");
    Require(__asan_current_error_report() == nullptr, "initial current_error_report must be null");
    Require(__asan_current_error_report_size() == 0, "initial current_error_report_size must be 0");
}

void TestNoAbortExpReportsAndCallback() {
    g_callbackCapture = {};
    __asan_set_error_report_callback(&OnAsanErrorReport);

    int expectedCalls = 0;

    __asan_report_exp_load1_noabort(0x1001, 11);
    VerifyReportState(0x1001, 0, 1, 11, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load1_noabort");
    Require(g_callbackCapture.observedAddress == reinterpret_cast<void*>(0x1001), "callback observed load1 address");
    Require(g_callbackCapture.observedAccessType == 0 && g_callbackCapture.observedAccessSize == 1, "callback observed load1 metadata");

    __asan_report_exp_load2_noabort(0x1002, 12);
    VerifyReportState(0x1002, 0, 2, 12, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load2_noabort");

    __asan_report_exp_load4_noabort(0x1004, 13);
    VerifyReportState(0x1004, 0, 4, 13, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load4_noabort");

    __asan_report_exp_load8_noabort(0x1008, 14);
    VerifyReportState(0x1008, 0, 8, 14, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load8_noabort");

    __asan_report_exp_load16_noabort(0x1010, 15);
    VerifyReportState(0x1010, 0, 16, 15, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load16_noabort");

    __asan_report_exp_load_n_noabort(0x1020, 37, 16);
    VerifyReportState(0x1020, 0, 37, 16, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for load_n_noabort");

    __asan_report_exp_store1_noabort(0x2001, 21);
    VerifyReportState(0x2001, 1, 1, 21, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store1_noabort");
    Require(g_callbackCapture.observedAccessType == 1 && g_callbackCapture.observedAccessSize == 1, "callback observed store1 metadata");

    __asan_report_exp_store2_noabort(0x2002, 22);
    VerifyReportState(0x2002, 1, 2, 22, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store2_noabort");

    __asan_report_exp_store4_noabort(0x2004, 23);
    VerifyReportState(0x2004, 1, 4, 23, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store4_noabort");

    __asan_report_exp_store8_noabort(0x2008, 24);
    VerifyReportState(0x2008, 1, 8, 24, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store8_noabort");

    __asan_report_exp_store16_noabort(0x2010, 25);
    VerifyReportState(0x2010, 1, 16, 25, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store16_noabort");

    __asan_report_exp_store_n_noabort(0x2020, 49, 26);
    VerifyReportState(0x2020, 1, 49, 26, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called for store_n_noabort");

    __asan_set_error_report_callback(nullptr);
    __asan_report_exp_load1_noabort(0x3001, 99);
    VerifyReportState(0x3001, 0, 1, 99, "unknown-crash");
    Require(g_callbackCapture.calls == expectedCalls, "cleared callback must not be invoked");
}

void TestAbortingExpReports() {
    g_callbackCapture = {};
    __asan_set_error_report_callback(&OnAsanErrorReport);
    int expectedCalls = 0;

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load1(0x4001, 31); }, "__asan_report_exp_load1", "load1 must abort");
    VerifyReportState(0x4001, 0, 1, 31, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load1 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load2(0x4002, 32); }, "__asan_report_exp_load2", "load2 must abort");
    VerifyReportState(0x4002, 0, 2, 32, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load2 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load4(0x4004, 33); }, "__asan_report_exp_load4", "load4 must abort");
    VerifyReportState(0x4004, 0, 4, 33, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load4 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load8(0x4008, 34); }, "__asan_report_exp_load8", "load8 must abort");
    VerifyReportState(0x4008, 0, 8, 34, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load8 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load16(0x4010, 35); }, "__asan_report_exp_load16", "load16 must abort");
    VerifyReportState(0x4010, 0, 16, 35, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load16 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_load_n(0x4020, 64, 36); }, "__asan_report_exp_load_n", "load_n must abort");
    VerifyReportState(0x4020, 0, 64, 36, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before load_n abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store1(0x5001, 41); }, "__asan_report_exp_store1", "store1 must abort");
    VerifyReportState(0x5001, 1, 1, 41, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store1 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store2(0x5002, 42); }, "__asan_report_exp_store2", "store2 must abort");
    VerifyReportState(0x5002, 1, 2, 42, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store2 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store4(0x5004, 43); }, "__asan_report_exp_store4", "store4 must abort");
    VerifyReportState(0x5004, 1, 4, 43, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store4 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store8(0x5008, 44); }, "__asan_report_exp_store8", "store8 must abort");
    VerifyReportState(0x5008, 1, 8, 44, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store8 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store16(0x5010, 45); }, "__asan_report_exp_store16", "store16 must abort");
    VerifyReportState(0x5010, 1, 16, 45, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store16 abort");

    RequireGuestFaultKeepingErrno([&] { __asan_report_exp_store_n(0x5020, 80, 46); }, "__asan_report_exp_store_n", "store_n must abort");
    VerifyReportState(0x5020, 1, 80, 46, "unknown-crash");
    Require(g_callbackCapture.calls == ++expectedCalls, "callback called before store_n abort");

    __asan_set_error_report_callback(nullptr);
}

void TestGlobalsDynamicInitAndDescribe() {
    alignas(16) std::array<std::uint8_t, 64> globalStorageA{};
    alignas(16) std::array<std::uint8_t, 64> globalStorageB{};
    TestGlobalSourceLocation locA{"module_a.cpp", 42, 7};
    TestGlobalSourceLocation locB{"module_b.cpp", 88, 3};

    TestAsanGlobal globalA{
        reinterpret_cast<std::uintptr_t>(globalStorageA.data()),
        32,
        64,
        "g_playerState",
        "module_a.prx",
        1,
        &locA,
        0};

    TestAsanGlobal elfGlobals[1] = {
        {
            reinterpret_cast<std::uintptr_t>(globalStorageB.data()),
            24,
            64,
            "g_audioTable",
            "module_b.prx",
            0,
            &locB,
            0}};

    __asan_register_globals(&globalA, 1);

    std::array<char, 64> nameBuf{};
    void* regionAddr = nullptr;
    std::size_t regionSize = 0;

    const char* kindInside = __asan_locate_address(
        globalStorageA.data() + 12,
        nameBuf.data(),
        nameBuf.size(),
        &regionAddr,
        &regionSize);
    Require(std::strcmp(kindInside, "global") == 0, "locate inside global returns global");
    Require(std::strcmp(nameBuf.data(), "g_playerState") == 0, "locate returns global name");
    Require(regionAddr == globalStorageA.data(), "locate returns global base address");
    Require(regionSize == 32, "locate returns global size");

    std::array<char, 6> shortNameBuf{};
    const char* kindRedzone = __asan_locate_address(
        globalStorageA.data() + 40,
        shortNameBuf.data(),
        shortNameBuf.size(),
        nullptr,
        nullptr);
    Require(std::strcmp(kindRedzone, "global") == 0, "locate in redzone returns global");
    Require(std::strcmp(shortNameBuf.data(), "g_pla") == 0, "locate truncates name cleanly");

    __asan_report_exp_store4_noabort(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 40), 77);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 40), 1, 4, 77, "global-buffer-overflow");
    Require(std::string(__asan_current_error_report()).find("g_playerState") != std::string::npos, "report mentions global name");

    __asan_before_dynamic_init("other_module.prx");
    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 78);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 0, 4, 78, "initialization-order-fiasco");

    __asan_after_dynamic_init();
    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 79);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 0, 4, 79, "global-buffer-overflow");

    __asan_before_dynamic_init("other_module.prx");
    __asan_handle_no_return();
    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 80);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(globalStorageA.data() + 4), 0, 4, 80, "global-buffer-overflow");

    std::uintptr_t elfFlag = 0;
    __asan_register_elf_globals(&elfFlag, elfGlobals, elfGlobals + 1);
    Require(elfFlag == 1, "register_elf_globals sets flag to 1");
    __asan_register_elf_globals(&elfFlag, elfGlobals, elfGlobals + 1);
    Require(elfFlag == 1, "register_elf_globals is idempotent when flag is set");

    const char* kindElf = __asan_locate_address(
        globalStorageB.data() + 8,
        nameBuf.data(),
        nameBuf.size(),
        &regionAddr,
        &regionSize);
    Require(std::strcmp(kindElf, "global") == 0, "locate finds ELF registered global");
    Require(std::strcmp(nameBuf.data(), "g_audioTable") == 0, "locate returns ELF global name");
    Require(regionAddr == globalStorageB.data() && regionSize == 24, "locate returns ELF global bounds");

    __asan_describe_address(globalStorageA.data() + 8);
    __asan_describe_address(globalStorageA.data() + 40);
    __asan_describe_address(reinterpret_cast<void*>(0xdeadbeef));

    __asan_unregister_elf_globals(&elfFlag, elfGlobals, elfGlobals + 1);
    Require(elfFlag == 0, "unregister_elf_globals clears flag to 0");
    const char* kindAfterElfUnreg = __asan_locate_address(
        globalStorageB.data() + 8,
        nameBuf.data(),
        nameBuf.size(),
        &regionAddr,
        &regionSize);
    Require(std::strcmp(kindAfterElfUnreg, "unknown") == 0, "unregistered ELF global becomes unknown");
    Require(regionAddr == nullptr && regionSize == 0, "unknown address returns null/0 region");

    __asan_unregister_globals(&globalA, 1);
    const char* kindAfterUnreg = __asan_locate_address(
        globalStorageA.data() + 12,
        nameBuf.data(),
        nameBuf.size(),
        &regionAddr,
        &regionSize);
    Require(std::strcmp(kindAfterUnreg, "unknown") == 0, "unregistered global becomes unknown");

    std::uintptr_t imageFlag = 0;
    __asan_register_image_globals(&imageFlag);
    Require(imageFlag == 1, "register_image_globals sets flag to 1");
    __asan_register_image_globals(&imageFlag);
    Require(imageFlag == 1, "register_image_globals is idempotent");
    __asan_unregister_image_globals(&imageFlag);
    Require(imageFlag == 0, "unregister_image_globals clears flag to 0");
    __asan_unregister_image_globals(&imageFlag);
    Require(imageFlag == 0, "unregister_image_globals is idempotent");

    __asan_register_globals(nullptr, 0);
    __asan_unregister_globals(nullptr, 0);
}

void TestInvalidGuestPointers() {
#ifdef _WIN32
    const std::size_t pageSize = 4096;
    void* readOnlyPage = VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(readOnlyPage != nullptr, "allocate read-only test page");
    std::memset(readOnlyPage, 0, pageSize);
    const std::uintptr_t oneVal = 1;
    std::memcpy(static_cast<char*>(readOnlyPage) + 16, &oneVal, sizeof(oneVal));
    DWORD oldProtect = 0;
    Require(VirtualProtect(readOnlyPage, pageSize, PAGE_READONLY, &oldProtect) != 0, "protect read-only test page");
#else
    const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
    void* readOnlyPage = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnlyPage != MAP_FAILED, "allocate read-only test page");
    std::memset(readOnlyPage, 0, pageSize);
    const std::uintptr_t oneVal = 1;
    std::memcpy(static_cast<char*>(readOnlyPage) + 16, &oneVal, sizeof(oneVal));
    Require(mprotect(readOnlyPage, pageSize, PROT_READ) == 0, "protect read-only test page");
#endif

    auto* unmapped = reinterpret_cast<void*>(std::uintptr_t{0x10});
    auto* unmappedFlag = reinterpret_cast<std::uintptr_t*>(std::uintptr_t{0x10});
    auto* readOnlyZeroFlag = static_cast<std::uintptr_t*>(readOnlyPage);
    auto* readOnlyOneFlag = reinterpret_cast<std::uintptr_t*>(static_cast<char*>(readOnlyPage) + 16);
    auto* readOnlyChars = static_cast<char*>(readOnlyPage);

    RequireGuestFaultKeepingErrno([&] { __asan_register_globals(nullptr, 1); }, "__asan_register_globals", "null globals with count 1 faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_globals(unmapped, 1); }, "__asan_register_globals", "unmapped globals faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_globals(unmapped, std::numeric_limits<std::size_t>::max()); }, "__asan_register_globals", "overflow count faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_globals(nullptr, 1); }, "__asan_unregister_globals", "null unregister globals with count 1 faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_globals(unmapped, 1); }, "__asan_unregister_globals", "unmapped unregister globals faults");

    TestAsanGlobal badNameGlobal{0x9000, 16, 32, reinterpret_cast<const char*>(std::uintptr_t{0x10}), "mod", 0, nullptr, 0};
    RequireGuestFaultKeepingErrno([&] { __asan_register_globals(&badNameGlobal, 1); }, "__asan_register_globals", "unmapped global name faults");

    TestAsanGlobal validGlobal{0x9100, 16, 32, "g_valid", "mod", 0, nullptr, 0};
    RequireGuestFaultKeepingErrno([&] { __asan_register_elf_globals(nullptr, &validGlobal, &validGlobal + 1); }, "__asan_register_elf_globals", "null elf flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_elf_globals(unmappedFlag, &validGlobal, &validGlobal + 1); }, "__asan_register_elf_globals", "unmapped elf flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_elf_globals(readOnlyZeroFlag, &validGlobal, &validGlobal + 1); }, "__asan_register_elf_globals", "read-only elf flag faults");
    Require(std::strcmp(__asan_locate_address(reinterpret_cast<void*>(0x9100), nullptr, 0, nullptr, nullptr), "unknown") == 0, "failed elf registration must not mutate globals");

    std::uintptr_t rwFlag = 0;
    RequireGuestFaultKeepingErrno([&] { __asan_register_elf_globals(&rwFlag, &validGlobal + 1, &validGlobal); }, "__asan_register_elf_globals", "reversed elf range faults");
    Require(rwFlag == 0, "failed reversed elf range must not set flag");

    RequireGuestFaultKeepingErrno([&] { __asan_unregister_elf_globals(nullptr, &validGlobal, &validGlobal + 1); }, "__asan_unregister_elf_globals", "null unregister elf flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_elf_globals(unmappedFlag, &validGlobal, &validGlobal + 1); }, "__asan_unregister_elf_globals", "unmapped unregister elf flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_elf_globals(readOnlyOneFlag, &validGlobal, &validGlobal + 1); }, "__asan_unregister_elf_globals", "read-only unregister elf flag faults");

    RequireGuestFaultKeepingErrno([&] { __asan_register_image_globals(nullptr); }, "__asan_register_image_globals", "null image flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_image_globals(unmappedFlag); }, "__asan_register_image_globals", "unmapped image flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_register_image_globals(readOnlyZeroFlag); }, "__asan_register_image_globals", "read-only image flag faults");

    RequireGuestFaultKeepingErrno([&] { __asan_unregister_image_globals(nullptr); }, "__asan_unregister_image_globals", "null unregister image flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_image_globals(unmappedFlag); }, "__asan_unregister_image_globals", "unmapped unregister image flag faults");
    RequireGuestFaultKeepingErrno([&] { __asan_unregister_image_globals(readOnlyOneFlag); }, "__asan_unregister_image_globals", "read-only unregister image flag faults");

    RequireGuestFaultKeepingErrno([&] { __asan_before_dynamic_init(reinterpret_cast<const char*>(std::uintptr_t{0x10})); }, "__asan_before_dynamic_init", "unmapped module name faults");

    void* regionAddr = reinterpret_cast<void*>(0x1234);
    std::size_t regionSize = 999;
    RequireGuestFaultKeepingErrno([&] { __asan_locate_address(nullptr, readOnlyChars, 16, &regionAddr, &regionSize); }, "__asan_locate_address", "read-only name buffer faults");
    Require(regionAddr == reinterpret_cast<void*>(0x1234) && regionSize == 999, "failed locate_address must not partially write outputs");

    std::array<char, 16> writableName{"unchanged"};
    RequireGuestFaultKeepingErrno([&] { __asan_locate_address(nullptr, writableName.data(), writableName.size(), reinterpret_cast<void**>(readOnlyPage), &regionSize); }, "__asan_locate_address", "read-only regionAddress faults");
    Require(std::strcmp(writableName.data(), "unchanged") == 0, "failed locate_address on regionAddress must not write name");

    RequireGuestFaultKeepingErrno([&] { __asan_locate_address(nullptr, writableName.data(), writableName.size(), &regionAddr, reinterpret_cast<std::size_t*>(readOnlyPage)); }, "__asan_locate_address", "read-only regionSize faults");
    Require(std::strcmp(writableName.data(), "unchanged") == 0, "failed locate_address on regionSize must not write name");

#ifdef _WIN32
    VirtualFree(readOnlyPage, 0, MEM_RELEASE);
#else
    munmap(readOnlyPage, pageSize);
#endif
}

struct ProtectedFlagPage {
    void* base = nullptr;
    std::size_t size = 4096;

    ProtectedFlagPage() {
#ifdef _WIN32
        base = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Require(base != nullptr, "allocate flag test page");
#else
        const long page = sysconf(_SC_PAGESIZE);
        size = static_cast<std::size_t>(page > 0 ? page : 4096);
        base = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(base != MAP_FAILED, "allocate flag test page");
#endif
        std::memset(base, 0, size);
    }

    ~ProtectedFlagPage() {
        if (base == nullptr) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, size);
#endif
    }

    void SetReadOnly() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(base, size, PAGE_READONLY, &oldProtect) != 0, "protect flag page read-only");
#else
        Require(mprotect(base, size, PROT_READ) == 0, "protect flag page read-only");
#endif
    }

    void SetReadWrite() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(base, size, PAGE_READWRITE, &oldProtect) != 0, "protect flag page read-write");
#else
        Require(mprotect(base, size, PROT_READ | PROT_WRITE) == 0, "protect flag page read-write");
#endif
    }

    std::uintptr_t* FlagPtr() {
        return static_cast<std::uintptr_t*>(base);
    }
};

ProtectedFlagPage* g_hookFlagPage = nullptr;
std::uintptr_t g_hookTargetAddr = 0;
std::atomic<int> g_hookTriggers{0};

void FailFlagWriteHook(std::uintptr_t address, std::size_t bytes) {
    if (g_hookFlagPage != nullptr && address == g_hookTargetAddr && bytes == sizeof(std::uintptr_t)) {
        g_hookTriggers.fetch_add(1, std::memory_order_relaxed);
        g_hookFlagPage->SetReadOnly();
    }
}

void TestOverlappingPlainAndElfOwnership() {
    alignas(16) std::array<std::uint8_t, 64> storage{};
    TestAsanGlobal plainDesc{
        reinterpret_cast<std::uintptr_t>(storage.data()),
        32,
        64,
        "g_shared_plain",
        "mod_plain.prx",
        0,
        nullptr,
        0};
    TestAsanGlobal elfDesc{
        reinterpret_cast<std::uintptr_t>(storage.data()),
        32,
        64,
        "g_shared_elf",
        "mod_elf.prx",
        0,
        nullptr,
        0};

    __asan_register_globals(&plainDesc, 1);
    std::uintptr_t elfFlag = 0;
    __asan_register_elf_globals(&elfFlag, &elfDesc, &elfDesc + 1);
    Require(elfFlag == 1, "overlapping elf registration sets flag");

    __asan_unregister_elf_globals(&elfFlag, &elfDesc, &elfDesc + 1);
    Require(elfFlag == 0, "overlapping elf unregistration clears flag");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "global") == 0,
        "plain registration must survive elf unregistration");

    __asan_register_elf_globals(&elfFlag, &elfDesc, &elfDesc + 1);
    Require(elfFlag == 1, "re-registering elf sets flag");
    __asan_unregister_globals(&plainDesc, 1);
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "global") == 0,
        "elf registration must survive plain unregistration");

    __asan_unregister_elf_globals(&elfFlag, &elfDesc, &elfDesc + 1);
    Require(elfFlag == 0, "final elf unregistration clears flag");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "unknown") == 0,
        "entry removed once both plain and elf unregister");
}

void TestElfRangeAlignmentAndEmptyRange() {
    alignas(16) std::array<std::uint8_t, 64> storage{};
    TestAsanGlobal validGlobal{
        reinterpret_cast<std::uintptr_t>(storage.data()),
        16,
        32,
        "g_align",
        "mod_align.prx",
        0,
        nullptr,
        0};
    auto* startBytes = reinterpret_cast<char*>(&validGlobal);
    auto* misalignedStop = startBytes + sizeof(TestAsanGlobal) - 1;
    auto* partialSmallStop = startBytes + 1;

    std::uintptr_t regFlag = 0;
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(&regFlag, startBytes, misalignedStop); },
        "__asan_register_elf_globals",
        "misaligned nonempty register_elf_globals range faults");
    Require(regFlag == 0, "misaligned register_elf_globals must not mutate flag");

    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(&regFlag, startBytes, partialSmallStop); },
        "__asan_register_elf_globals",
        "sub-descriptor nonempty register_elf_globals range faults");
    Require(regFlag == 0, "sub-descriptor register_elf_globals must not mutate flag");

    auto* unmappedFlag = reinterpret_cast<std::uintptr_t*>(std::uintptr_t{0x10});
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(unmappedFlag, startBytes, misalignedStop); },
        "__asan_register_elf_globals",
        "misaligned range faults before reading flag");

    std::uintptr_t unregFlag = 1;
    RequireGuestFaultKeepingErrno(
        [&] { __asan_unregister_elf_globals(&unregFlag, startBytes, misalignedStop); },
        "__asan_unregister_elf_globals",
        "misaligned nonempty unregister_elf_globals range faults");
    Require(unregFlag == 1, "misaligned unregister_elf_globals must not mutate flag");

    std::uintptr_t emptyFlag = 0;
    __asan_register_elf_globals(&emptyFlag, &validGlobal, &validGlobal);
    Require(emptyFlag == 1, "empty register_elf_globals range sets flag");
    __asan_unregister_elf_globals(&emptyFlag, &validGlobal, &validGlobal);
    Require(emptyFlag == 0, "empty unregister_elf_globals range clears flag");
}

void TestCopyOutFailureRollback() {
    alignas(16) std::array<std::uint8_t, 64> storage{};
    TestAsanGlobal desc{
        reinterpret_cast<std::uintptr_t>(storage.data()),
        24,
        64,
        "g_rollback",
        "mod_rollback.prx",
        0,
        nullptr,
        0};

    ProtectedFlagPage flagPage;
    std::uintptr_t* flag = flagPage.FlagPtr();
    *flag = 0;

    g_hookFlagPage = &flagPage;
    g_hookTargetAddr = reinterpret_cast<std::uintptr_t>(flag);
    g_hookTriggers.store(0, std::memory_order_relaxed);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&FailFlagWriteHook);
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(flag, &desc, &desc + 1); },
        "__asan_register_elf_globals",
        "copy-out failure during register_elf_globals must fault");
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(g_hookTriggers.load(std::memory_order_relaxed) == 1, "host write hook must fire on register_elf_globals");
    Require(*flag == 0, "failed register_elf_globals flag must stay 0");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "unknown") == 0,
        "failed register_elf_globals must roll back global table");

    flagPage.SetReadWrite();
    __asan_register_elf_globals(flag, &desc, &desc + 1);
    Require(*flag == 1, "retry register_elf_globals succeeds");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "global") == 0,
        "registered global visible after retry");

    g_hookTriggers.store(0, std::memory_order_relaxed);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&FailFlagWriteHook);
    RequireGuestFaultKeepingErrno(
        [&] { __asan_unregister_elf_globals(flag, &desc, &desc + 1); },
        "__asan_unregister_elf_globals",
        "copy-out failure during unregister_elf_globals must fault");
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(g_hookTriggers.load(std::memory_order_relaxed) == 1, "host write hook must fire on unregister_elf_globals");
    Require(*flag == 1, "failed unregister_elf_globals flag must stay 1");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "global") == 0,
        "failed unregister_elf_globals must roll back global table");

    flagPage.SetReadWrite();
    __asan_unregister_elf_globals(flag, &desc, &desc + 1);
    Require(*flag == 0, "retry unregister_elf_globals clears flag");
    Require(
        std::strcmp(__asan_locate_address(storage.data() + 4, nullptr, 0, nullptr, nullptr), "unknown") == 0,
        "global removed after clean unregister");

    *flag = 0;
    g_hookTriggers.store(0, std::memory_order_relaxed);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&FailFlagWriteHook);
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_image_globals(flag); },
        "__asan_register_image_globals",
        "copy-out failure during register_image_globals must fault");
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(g_hookTriggers.load(std::memory_order_relaxed) == 1, "host write hook must fire on register_image_globals");
    Require(*flag == 0, "failed register_image_globals flag must stay 0");

    flagPage.SetReadWrite();
    __asan_register_image_globals(flag);
    Require(*flag == 1, "retry register_image_globals succeeds");

    g_hookTriggers.store(0, std::memory_order_relaxed);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&FailFlagWriteHook);
    RequireGuestFaultKeepingErrno(
        [&] { __asan_unregister_image_globals(flag); },
        "__asan_unregister_image_globals",
        "copy-out failure during unregister_image_globals must fault");
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(g_hookTriggers.load(std::memory_order_relaxed) == 1, "host write hook must fire on unregister_image_globals");
    Require(*flag == 1, "failed unregister_image_globals flag must stay 1");

    flagPage.SetReadWrite();
    __asan_unregister_image_globals(flag);
    Require(*flag == 0, "retry unregister_image_globals clears flag");
    g_hookFlagPage = nullptr;
    g_hookTargetAddr = 0;
}

void TestRetainedStringBudgetAndTableCapacity() {
    const std::string longName(3900, 'A');
    const std::string longMod(3900, 'B');
    std::vector<TestAsanGlobal> hugeStrings(1200);
    for (std::size_t i = 0; i < hugeStrings.size(); ++i) {
        hugeStrings[i] = TestAsanGlobal{
            0x20000000ULL + i * 64ULL,
            16,
            32,
            longName.c_str(),
            longMod.c_str(),
            0,
            nullptr,
            0};
    }

    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_globals(hugeStrings.data(), hugeStrings.size()); },
        "__asan_register_globals",
        "oversized retained string budget must fault");
    Require(
        std::strcmp(__asan_locate_address(reinterpret_cast<void*>(0x20000000ULL), nullptr, 0, nullptr, nullptr), "unknown") == 0,
        "oversized string batch must not insert entries");

    std::uintptr_t hugeElfFlag = 0;
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(&hugeElfFlag, hugeStrings.data(), hugeStrings.data() + hugeStrings.size()); },
        "__asan_register_elf_globals",
        "oversized elf string budget must fault");
    Require(hugeElfFlag == 0, "oversized elf string batch must not set flag");

    constexpr std::size_t kBatchSize = 65536;
    std::vector<TestAsanGlobal> batch1(kBatchSize);
    std::vector<TestAsanGlobal> batch2(kBatchSize);
    for (std::size_t i = 0; i < kBatchSize; ++i) {
        batch1[i] = TestAsanGlobal{0x30000000ULL + i * 16ULL, 8, 16, "g", "m", 0, nullptr, 0};
        batch2[i] = TestAsanGlobal{0x40000000ULL + i * 16ULL, 8, 16, "g", "m", 0, nullptr, 0};
    }

    __asan_register_globals(batch1.data(), batch1.size());
    __asan_register_globals(batch2.data(), batch2.size());

    TestAsanGlobal replacement = batch1[0];
    replacement.name = "g_replaced";
    __asan_register_globals(&replacement, 1);
    std::array<char, 32> nameBuf{};
    Require(
        std::strcmp(__asan_locate_address(reinterpret_cast<void*>(batch1[0].beg), nameBuf.data(), nameBuf.size(), nullptr, nullptr), "global") == 0 &&
            std::strcmp(nameBuf.data(), "g_replaced") == 0,
        "replacement must succeed at full capacity");

    TestAsanGlobal overflowGlobal{0x50000000ULL, 8, 16, "g_overflow", "m", 0, nullptr, 0};
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_globals(&overflowGlobal, 1); },
        "__asan_register_globals",
        "new entry at full capacity must fault");

    std::uintptr_t overflowElfFlag = 0;
    RequireGuestFaultKeepingErrno(
        [&] { __asan_register_elf_globals(&overflowElfFlag, &overflowGlobal, &overflowGlobal + 1); },
        "__asan_register_elf_globals",
        "new elf entry at full capacity must fault");
    Require(overflowElfFlag == 0, "elf registration at capacity must not set flag");

    __asan_unregister_globals(&batch1[0], 1);
    __asan_register_elf_globals(&overflowElfFlag, &overflowGlobal, &overflowGlobal + 1);
    Require(overflowElfFlag == 1, "elf registration retry succeeds after freeing one slot");
    Require(
        std::strcmp(__asan_locate_address(reinterpret_cast<void*>(overflowGlobal.beg), nullptr, 0, nullptr, nullptr), "global") == 0,
        "retried elf global is registered");

    __asan_unregister_elf_globals(&overflowElfFlag, &overflowGlobal, &overflowGlobal + 1);
    __asan_unregister_globals(batch1.data(), batch1.size());
    __asan_unregister_globals(batch2.data(), batch2.size());
}

void TestThreadLocalDynamicInitIsolation() {
    alignas(16) std::array<std::uint8_t, 64> storage{};
    TestAsanGlobal dynGlobal{
        reinterpret_cast<std::uintptr_t>(storage.data()),
        32,
        64,
        "g_dyn",
        "owner_mod.prx",
        1,
        nullptr,
        0};
    __asan_register_globals(&dynGlobal, 1);

    __asan_before_dynamic_init("outer_caller.prx");
    __asan_before_dynamic_init("inner_caller.prx");

    std::thread worker([] {
        __asan_before_dynamic_init("worker_mod.prx");
        __asan_after_dynamic_init();
        __asan_before_dynamic_init("worker_mod_2.prx");
        __asan_handle_no_return();
    });
    worker.join();

    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 101);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 0, 4, 101, "initialization-order-fiasco");

    __asan_after_dynamic_init();
    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 102);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 0, 4, 102, "initialization-order-fiasco");

    __asan_after_dynamic_init();
    __asan_report_exp_load4_noabort(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 103);
    VerifyReportState(reinterpret_cast<std::uintptr_t>(storage.data() + 4), 0, 4, 103, "global-buffer-overflow");

    __asan_unregister_globals(&dynGlobal, 1);
}

struct NestedCallbackState {
    std::atomic<int> depth{0};
    void* outerBeforeAddr = nullptr;
    void* outerAfterAddr = nullptr;
    std::size_t outerBeforeSize = 0;
    std::size_t outerAfterSize = 0;
    int outerBeforeType = -1;
    int outerAfterType = -1;
    std::string outerBeforeReport;
    std::string outerAfterReport;
    void* innerAddr = nullptr;
    std::size_t innerSize = 0;
    int innerType = -1;
};

NestedCallbackState g_nestedCallbackState;

void APS5_VABI NestedAndConcurrentCallback(const char* report) {
    const int currentDepth = g_nestedCallbackState.depth.fetch_add(1, std::memory_order_relaxed) + 1;
    if (currentDepth == 1) {
        g_nestedCallbackState.outerBeforeAddr = __asan_get_report_address();
        g_nestedCallbackState.outerBeforeSize = __asan_get_report_access_size();
        g_nestedCallbackState.outerBeforeType = __asan_get_report_access_type();
        g_nestedCallbackState.outerBeforeReport = report != nullptr ? report : "";

        __asan_report_exp_store8_noabort(0x77770008, 202);

        std::thread concurrentReporter([] {
            __asan_report_exp_store16_noabort(0x88880010, 203);
        });
        concurrentReporter.join();

        g_nestedCallbackState.outerAfterAddr = __asan_get_report_address();
        g_nestedCallbackState.outerAfterSize = __asan_get_report_access_size();
        g_nestedCallbackState.outerAfterType = __asan_get_report_access_type();
        const char* afterReport = __asan_current_error_report();
        g_nestedCallbackState.outerAfterReport = afterReport != nullptr ? afterReport : "";
    } else if (currentDepth == 2) {
        g_nestedCallbackState.innerAddr = __asan_get_report_address();
        g_nestedCallbackState.innerSize = __asan_get_report_access_size();
        g_nestedCallbackState.innerType = __asan_get_report_access_type();
    }
}

void TestCallbackSnapshotIsolation() {
    g_nestedCallbackState.depth.store(0, std::memory_order_relaxed);
    g_nestedCallbackState.outerBeforeAddr = nullptr;
    g_nestedCallbackState.outerAfterAddr = nullptr;
    g_nestedCallbackState.outerBeforeSize = 0;
    g_nestedCallbackState.outerAfterSize = 0;
    g_nestedCallbackState.outerBeforeType = -1;
    g_nestedCallbackState.outerAfterType = -1;
    g_nestedCallbackState.outerBeforeReport.clear();
    g_nestedCallbackState.outerAfterReport.clear();
    g_nestedCallbackState.innerAddr = nullptr;
    g_nestedCallbackState.innerSize = 0;
    g_nestedCallbackState.innerType = -1;
    __asan_set_error_report_callback(&NestedAndConcurrentCallback);
    __asan_report_exp_load2_noabort(0x66660002, 201);
    __asan_set_error_report_callback(nullptr);

    Require(g_nestedCallbackState.outerBeforeAddr == reinterpret_cast<void*>(0x66660002), "outer callback before addr");
    Require(g_nestedCallbackState.outerBeforeSize == 2 && g_nestedCallbackState.outerBeforeType == 0, "outer callback before meta");
    Require(g_nestedCallbackState.innerAddr == reinterpret_cast<void*>(0x77770008), "inner callback addr");
    Require(g_nestedCallbackState.innerSize == 8 && g_nestedCallbackState.innerType == 1, "inner callback meta");
    Require(g_nestedCallbackState.outerAfterAddr == reinterpret_cast<void*>(0x66660002), "outer callback after addr must stay isolated");
    Require(g_nestedCallbackState.outerAfterSize == 2 && g_nestedCallbackState.outerAfterType == 0, "outer callback after meta must stay isolated");
    Require(g_nestedCallbackState.outerAfterReport == g_nestedCallbackState.outerBeforeReport, "outer callback report text must stay isolated");
}

}

int main() {
    TestInitialEmptyState();
    TestNoAbortExpReportsAndCallback();
    TestAbortingExpReports();
    TestGlobalsDynamicInitAndDescribe();
    TestInvalidGuestPointers();
    TestOverlappingPlainAndElfOwnership();
    TestElfRangeAlignmentAndEmptyRange();
    TestCopyOutFailureRollback();
    TestRetainedStringBudgetAndTableCapacity();
    TestThreadLocalDynamicInitIsolation();
    TestCallbackSnapshotIsolation();
    return 0;
}
