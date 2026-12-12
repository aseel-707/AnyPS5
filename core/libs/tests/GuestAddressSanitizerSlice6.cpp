#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/General.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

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

}

int main() {
    TestInitialEmptyState();
    TestNoAbortExpReportsAndCallback();
    TestAbortingExpReports();
    TestGlobalsDynamicInitAndDescribe();
    TestInvalidGuestPointers();
    return 0;
}
