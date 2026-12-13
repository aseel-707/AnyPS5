#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "Slice7MiscCapi check failed at %s:%u\n", location.file_name(),
                 static_cast<unsigned>(location.line()));
    std::abort();
}

template<typename TAction>
void RequireGuestFault(TAction action, int expectedErrno, std::source_location location = std::source_location::current()) {
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    errno = expectedErrno;
    bool threw = false;
    try {
        action();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw, location);
    Require(NotImplementedCalls_nid_no_patch() == beforeNotImpl, location);
    Require(errno == expectedErrno, location);
}

template<typename TAction>
void RequireInvalidArgument(TAction action, int expectedErrno, std::source_location location = std::source_location::current()) {
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    errno = expectedErrno;
    bool threw = false;
    try {
        action();
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Require(threw, location);
    Require(NotImplementedCalls_nid_no_patch() == beforeNotImpl, location);
    Require(errno == expectedErrno, location);
}

struct TraceRecorder {
    int entries = 0;
    int exits = 0;
    int dataCalls = 0;
    std::int32_t lastFn = -1;
    std::string lastFormatted;
};

void APS5_VABI OnTraceEntry(const void* context, std::int32_t fnNumber) {
    auto* rec = static_cast<TraceRecorder*>(const_cast<void*>(context));
    ++rec->entries;
    rec->lastFn = fnNumber;
}

void APS5_VABI OnTraceExit(const void* context, std::int32_t fnNumber, const char* fmt, Icu::TraceVaList args) {
    auto* rec = static_cast<TraceRecorder*>(const_cast<void*>(context));
    ++rec->exits;
    rec->lastFn = fnNumber;
    char buf[128]{};
    const auto len = utrace_vformat_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, fmt, args);
    rec->lastFormatted.assign(buf, static_cast<std::size_t>(len < 127 ? len : 127));
}

void APS5_VABI OnTraceData(const void* context, std::int32_t fnNumber, std::int32_t level, const char* fmt, Icu::TraceVaList args) {
    auto* rec = static_cast<TraceRecorder*>(const_cast<void*>(context));
    ++rec->dataCalls;
    rec->lastFn = fnNumber;
    char buf[128]{};
    const auto len = utrace_vformat_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), level, fmt, args);
    rec->lastFormatted.assign(buf, static_cast<std::size_t>(len < 127 ? len : 127));
}

struct GuestSysVVaList {
    std::uint32_t gp_offset;
    std::uint32_t fp_offset;
    void* overflow_arg_area;
    void* reg_save_area;
};

void TestTrace() {
    utrace_setLevel_nid_postfix(-10);
    Require(utrace_getLevel_nid_postfix() == -1);
    utrace_setLevel_nid_postfix(99);
    Require(utrace_getLevel_nid_postfix() == 9);
    utrace_setLevel_nid_postfix(5);
    Require(utrace_getLevel_nid_postfix() == 5);

    const char* fn0 = utrace_functionName_nid_postfix(0);
    Require(fn0 != nullptr && std::string_view{fn0} == "u_init");
    const char* fnCnv = utrace_functionName_nid_postfix(0x1000);
    Require(fnCnv != nullptr && std::string_view{fnCnv} == "ucnv_open");
    const char* fnBogus = utrace_functionName_nid_postfix(-1);
    Require(fnBogus != nullptr && std::string_view{fnBogus} == "[BOGUS Trace Function Number]");
    const char* fnBogusHigh = utrace_functionName_nid_postfix(999999);
    Require(fnBogusHigh != nullptr && std::string_view{fnBogusHigh} == "[BOGUS Trace Function Number]");

    TraceRecorder rec{};
    utrace_setFunctions_nid_postfix(&rec, &OnTraceEntry, &OnTraceExit, &OnTraceData);
    const void* outCtx = nullptr;
    void (APS5_VABI* outEntry)(const void*, std::int32_t) = nullptr;
    void (APS5_VABI* outExit)(const void*, std::int32_t, const char*, Icu::TraceVaList) = nullptr;
    void (APS5_VABI* outData)(const void*, std::int32_t, std::int32_t, const char*, Icu::TraceVaList) = nullptr;
    utrace_getFunctions_nid_postfix(&outCtx, &outEntry, &outExit, &outData);
    Require(outCtx == &rec);
    Require(outEntry == &OnTraceEntry);
    Require(outExit == &OnTraceExit);
    Require(outData == &OnTraceData);

    RequireGuestFault([&] {
        utrace_getFunctions_nid_postfix(nullptr, &outEntry, &outExit, &outData);
    }, 40);

    utrace_entry_nid_postfix(0x1000);
    Require(rec.entries == 1 && rec.lastFn == 0x1000);
    utrace_data_nid_postfix(0x1000, 3, "n=%d s=%s", 0x2a, "ok");
    Require(rec.dataCalls == 1 && rec.lastFormatted.find("n=0000002a s=ok") != std::string::npos);
    utrace_data_nid_postfix(0x1000, 9, "verbose");
    Require(rec.dataCalls == 2 && rec.lastFormatted.find("verbose") != std::string::npos);
    utrace_exit_nid_postfix(0x1000, 0x1, 0x1a2b);
    Require(rec.exits == 1 && rec.lastFormatted.find("00001a2b") != std::string::npos);
    utrace_exit_nid_postfix(0x1000, 0x12, reinterpret_cast<const void*>(std::uintptr_t{0x0102030405060708ULL}), 0x1a2b);
    Require(rec.exits == 2 && rec.lastFormatted.find("Returns 0102030405060708.  Status = 00001a2b.") != std::string::npos);
    RequireGuestFault([&] { utrace_exit_nid_postfix(0x1000, 999); }, 39);

    char buf[64]{};
    const auto formattedLen = utrace_format_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 2,
                                                        "%c %b %h %d %l %%", 'A', 0x0f, 0x1234, 0x01020304,
                                                        std::int64_t{0x0102030405060708LL});
    Require(formattedLen > 0);
    Require(std::string_view{buf} == "  A 0f 1234 01020304 0102030405060708 %");

    const auto preflight = utrace_format_nid_postfix(nullptr, 0, 0, "hello %s", "world");
    Require(preflight == 12);

    char small[6]{};
    const auto truncated = utrace_format_nid_postfix(small, static_cast<std::int32_t>(sizeof(small)), 0, "hello %s", "world");
    Require(truncated == 12);
    Require(std::string_view(small, sizeof(small)) == "hello ");

    std::array<char16_t, 4> u16{u'A', u'B', 0x00e9, 0};
    const auto u16Len = utrace_format_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, "%S", u16.data(), 3);
    Require(u16Len > 0);
    Require(std::string_view{buf}.find("0041") != std::string_view::npos);

    std::array<std::int8_t, 2> bytes{0x12, 0x34};
    const auto vecLen = utrace_format_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, "%vb", bytes.data(), 2);
    Require(vecLen > 0);
    Require(std::string_view{buf}.find("12") != std::string_view::npos);

    utrace_setFunctions_nid_postfix(nullptr, nullptr, nullptr, nullptr);
    utrace_setLevel_nid_postfix(-1);

    RequireGuestFault([&] {
        utrace_getFunctions_nid_postfix(reinterpret_cast<const void**>(std::uintptr_t{0x10}), nullptr, nullptr, nullptr);
    }, 41);
    RequireGuestFault([&] {
        utrace_format_nid_postfix(reinterpret_cast<char*>(std::uintptr_t{0x10}), 16, 0, "abc");
    }, 42);
    RequireGuestFault([&] {
        utrace_format_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, reinterpret_cast<const char*>(std::uintptr_t{0x10}));
    }, 43);
    RequireGuestFault([&] {
        utrace_vformat_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, "%d",
                                   reinterpret_cast<std::decay_t<Icu::TraceVaList>>(std::uintptr_t{0x10}));
    }, 69);
    RequireGuestFault([&] {
        GuestSysVVaList badRegSave{0, 48, nullptr, reinterpret_cast<void*>(std::uintptr_t{0x10})};
        utrace_vformat_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, "%d",
                                   reinterpret_cast<std::decay_t<Icu::TraceVaList>>(&badRegSave));
    }, 70);
    RequireGuestFault([&] {
        GuestSysVVaList badOverflow{48, 48, reinterpret_cast<void*>(std::uintptr_t{0x10}), nullptr};
        utrace_vformat_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)), 0, "%d",
                                   reinterpret_cast<std::decay_t<Icu::TraceVaList>>(&badOverflow));
    }, 71);
    RequireGuestFault([&] {
        utrace_format_nid_postfix(reinterpret_cast<char*>(std::uintptr_t{0x10}), std::numeric_limits<std::int32_t>::max(), 0, "ok");
    }, 72);
    const auto hugeCapLen = utrace_format_nid_postfix(buf, std::numeric_limits<std::int32_t>::max(), 0, "ok");
    Require(hugeCapLen == 3 && std::string_view{buf} == "ok");
    const auto hugeIndentLen = utrace_format_nid_postfix(buf, static_cast<std::int32_t>(sizeof(buf)),
                                                         std::numeric_limits<std::int32_t>::max(), "x");
    Require(hugeIndentLen == std::numeric_limits<std::int32_t>::max());

    std::vector<char> bigOut(1048578, '\x55');
    const auto bigOutLen = utrace_format_nid_postfix(bigOut.data(), static_cast<std::int32_t>(bigOut.size()), 1048576, "X");
    Require(bigOutLen == 1048578);
    Require(bigOut[0] == ' ' && bigOut[1048575] == ' ' && bigOut[1048576] == 'X' && bigOut[1048577] == '\0');

    std::vector<char> bigVec(65537, 'a');
    const auto bigVecReq = utrace_format_nid_postfix(nullptr, 0, 0, "%vc", bigVec.data(), 65537);
    Require(bigVecReq == 65548);
    std::vector<char> bigVecOut(65548, '\x55');
    const auto bigVecWritten = utrace_format_nid_postfix(bigVecOut.data(), static_cast<std::int32_t>(bigVecOut.size()), 0, "%vc", bigVec.data(), 65537);
    Require(bigVecWritten == 65548);
    Require(bigVecOut[65536] == 'a');
    Require(std::string_view(bigVecOut.data() + 65537, 10) == "[00010001]");
    Require(bigVecOut[65547] == '\0');

    std::vector<char16_t> bigU16(65537, u'A');
    const auto bigU16Req = utrace_format_nid_postfix(nullptr, 0, 0, "%S", bigU16.data(), 65537);
    Require(bigU16Req == 327686);
    std::vector<char> bigU16Out(327686, '\x55');
    const auto bigU16Written = utrace_format_nid_postfix(bigU16Out.data(), static_cast<std::int32_t>(bigU16Out.size()), 0, "%S", bigU16.data(), 65537);
    Require(bigU16Written == 327686);
    Require(std::string_view(bigU16Out.data() + 65536 * 5, 5) == "0041 ");
    Require(bigU16Out[327685] == '\0');
}

void TestNumberingSystem() {
    std::int32_t status = 0;
    auto* sys = unumsys_open_nid_postfix("en", &status);
    Require(sys != nullptr && status <= 0);
    const char* name = unumsys_getName_nid_postfix(sys);
    Require(name != nullptr && std::string_view{name} == "latn");
    Require(unumsys_isAlgorithmic_nid_postfix(sys) == 0);
    unumsys_close_nid_postfix(sys);

    status = 0;
    auto* defSys = unumsys_open_nid_postfix(nullptr, &status);
    Require(defSys != nullptr && status <= 0);
    unumsys_close_nid_postfix(defSys);

    RequireGuestFault([&] { unumsys_close_nid_postfix(sys); }, 44);
    RequireGuestFault([&] {
        unumsys_open_nid_postfix(reinterpret_cast<const char*>(std::uintptr_t{0x10}), &status);
    }, 45);
    RequireGuestFault([&] {
        unumsys_open_nid_postfix("en", reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 46);
    RequireGuestFault([&] {
        unumsys_openByName_nid_postfix(reinterpret_cast<const char*>(std::uintptr_t{0x10}), &status);
    }, 47);
    RequireGuestFault([&] {
        unumsys_openAvailableNames_nid_postfix(reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 48);
}

struct GuestUidnaInfo {
    std::int16_t size;
    std::int8_t isTransitionalDifferent;
    std::int8_t reservedB3;
    std::uint32_t errors;
    std::int32_t reservedI2;
    std::int32_t reservedI3;
};

void TestIdna() {
    std::int32_t status = 0;
    auto* idna = uidna_openUTS46_nid_postfix(0, &status);
    Require(idna != nullptr && status == 0);

    const std::u16string unicodeDomain = u"m\u00fcnchen.de";
    const std::u16string expectedAscii = u"xn--mnchen-3ya.de";

    std::array<char16_t, 64> asciiBuf{};
    GuestUidnaInfo info{16, 0, 0, 0, 0, 0};
    auto* pInfo = reinterpret_cast<UIDNAInfo*>(&info);
    status = 0;
    const auto asciiLen = uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(),
                                                        static_cast<std::int32_t>(unicodeDomain.size()),
                                                        asciiBuf.data(), static_cast<std::int32_t>(asciiBuf.size()),
                                                        pInfo, &status);
    Require(status == 0);
    Require(info.errors == 0);
    Require(asciiLen == static_cast<std::int32_t>(expectedAscii.size()));
    Require(std::u16string_view(asciiBuf.data(), static_cast<std::size_t>(asciiLen)) == expectedAscii);

    status = 0;
    info = GuestUidnaInfo{16, 0, 0, 0, 0, 0};
    const auto preflightLen = uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(), -1, nullptr, 0, pInfo, &status);
    Require(status == 15);
    Require(preflightLen == static_cast<std::int32_t>(expectedAscii.size()));

    std::array<char16_t, 64> uniBuf{};
    info = GuestUidnaInfo{16, 0, 0, 0, 0, 0};
    status = 0;
    const auto uniLen = uidna_nameToUnicode_nid_postfix(idna, expectedAscii.data(),
                                                        static_cast<std::int32_t>(expectedAscii.size()),
                                                        uniBuf.data(), static_cast<std::int32_t>(uniBuf.size()),
                                                        pInfo, &status);
    Require(status == 0);
    Require(info.errors == 0);
    Require(uniLen == static_cast<std::int32_t>(unicodeDomain.size()));
    Require(std::u16string_view(uniBuf.data(), static_cast<std::size_t>(uniLen)) == unicodeDomain);

    GuestUidnaInfo hugeInfo{32767, 0, 0, 0, 0, 0};
    auto* pHugeInfo = reinterpret_cast<UIDNAInfo*>(&hugeInfo);
    status = 0;
    const auto hugeAsciiLen = uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(),
                                                            static_cast<std::int32_t>(unicodeDomain.size()),
                                                            asciiBuf.data(), static_cast<std::int32_t>(asciiBuf.size()),
                                                            pHugeInfo, &status);
    Require(status == 0 && hugeInfo.size == 32767 && hugeInfo.errors == 0);
    Require(hugeAsciiLen == static_cast<std::int32_t>(expectedAscii.size()));

    hugeInfo = GuestUidnaInfo{32767, 0, 0, 0, 0, 0};
    status = 0;
    const auto hugeUniLen = uidna_nameToUnicode_nid_postfix(idna, expectedAscii.data(),
                                                            static_cast<std::int32_t>(expectedAscii.size()),
                                                            uniBuf.data(), static_cast<std::int32_t>(uniBuf.size()),
                                                            pHugeInfo, &status);
    Require(status == 0 && hugeInfo.size == 32767 && hugeInfo.errors == 0);
    Require(hugeUniLen == static_cast<std::int32_t>(unicodeDomain.size()));

    info = GuestUidnaInfo{16, 0, 0, 0, 0, 0};
    status = 0;
    const auto largeCapAsciiLen = uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(),
                                                                static_cast<std::int32_t>(unicodeDomain.size()),
                                                                asciiBuf.data(), std::numeric_limits<std::int32_t>::max(),
                                                                pInfo, &status);
    Require(status == 0 && largeCapAsciiLen == static_cast<std::int32_t>(expectedAscii.size()));

    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(), std::numeric_limits<std::int32_t>::max(),
                                      asciiBuf.data(), 16, pInfo, &localStatus);
    }, 73);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uidna_nameToASCII_nid_postfix(idna, reinterpret_cast<const char16_t*>(std::uintptr_t{0x10}), 3,
                                      asciiBuf.data(), 16, pInfo, &localStatus);
    }, 49);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uidna_nameToASCII_nid_postfix(idna, unicodeDomain.data(), 3,
                                      reinterpret_cast<char16_t*>(std::uintptr_t{0x10}), 16, pInfo, &localStatus);
    }, 50);
    RequireGuestFault([&] {
        uidna_openUTS46_nid_postfix(0, reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 51);

    std::vector<char16_t> maxU16(0x100000 + 1, u'a');
    maxU16[0x100000] = u'\0';
    status = 0;
    info = GuestUidnaInfo{16, 0, 0, 0, 0, 0};
    const auto maxNulLen = uidna_nameToASCII_nid_postfix(idna, maxU16.data(), -1, nullptr, 0, pInfo, &status);
    Require(status == 15 && maxNulLen == 0x100000);

    std::vector<char16_t> overU16(0x100000 + 2, u'a');
    overU16[0x100000 + 1] = u'\0';
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uidna_nameToASCII_nid_postfix(idna, overU16.data(), -1, nullptr, 0, pInfo, &localStatus);
    }, 75);

    uidna_close_nid_postfix(idna);
    RequireGuestFault([&] { uidna_close_nid_postfix(idna); }, 52);
}

void TestLocaleDisplayNames() {
    std::int32_t status = 0;
    auto* ldn = uldn_openForContext_nid_postfix("en", nullptr, 0, &status);
    Require(ldn != nullptr && status <= 0);

    std::array<char16_t, 64> out{};
    status = 0;
    const auto locLen = uldn_localeDisplayName_nid_postfix(ldn, "en_US", out.data(), static_cast<std::int32_t>(out.size()), &status);
    Require(status <= 0 && locLen > 0);

    status = 0;
    const auto scriptLen = uldn_scriptDisplayName_nid_postfix(ldn, "Latn", out.data(), static_cast<std::int32_t>(out.size()), &status);
    Require(status <= 0 && scriptLen > 0);

    status = 0;
    const auto regionLen = uldn_regionDisplayName_nid_postfix(ldn, "US", out.data(), static_cast<std::int32_t>(out.size()), &status);
    Require(status <= 0 && regionLen > 0);

    status = 0;
    const auto kvLen = uldn_keyValueDisplayName_nid_postfix(ldn, "calendar", "gregorian", out.data(), static_cast<std::int32_t>(out.size()), &status);
    Require(status <= 0 && kvLen > 0);

    status = 0;
    const auto preflight = uldn_regionDisplayName_nid_postfix(ldn, "US", nullptr, 0, &status);
    Require(status == 15 && preflight == regionLen);

    status = 0;
    const auto largeCapRegionLen = uldn_regionDisplayName_nid_postfix(ldn, "US", out.data(),
                                                                      std::numeric_limits<std::int32_t>::max(), &status);
    Require(status <= 0 && largeCapRegionLen == regionLen);

    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uldn_openForContext_nid_postfix("en", reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}),
                                        std::numeric_limits<std::int32_t>::max(), &localStatus);
    }, 74);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uldn_localeDisplayName_nid_postfix(ldn, reinterpret_cast<const char*>(std::uintptr_t{0x10}), out.data(), 16, &localStatus);
    }, 53);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uldn_regionDisplayName_nid_postfix(ldn, "US", reinterpret_cast<char16_t*>(std::uintptr_t{0x10}), 16, &localStatus);
    }, 54);

    std::vector<std::int32_t> manyContexts(65537, 0);
    status = 0;
    auto* manyLdn = uldn_openForContext_nid_postfix("en", manyContexts.data(), 65537, &status);
    Require(manyLdn != nullptr && status == 0);
    uldn_close_nid_postfix(manyLdn);

    std::vector<char> mutValue(5001, 'a');
    mutValue[5000] = '\0';
    mutValue[4100] = '\0';
    std::vector<char16_t> raceResult(10000, u'\x5A5A');
    std::atomic<bool> stopRace{false};
    std::thread mutator([&] {
        bool toggle = false;
        while (!stopRace.load(std::memory_order_relaxed)) {
            mutValue[4100] = toggle ? '\0' : 'a';
            toggle = !toggle;
        }
    });
    for (int iter = 0; iter < 300; ++iter) {
        status = 0;
        raceResult[5001] = u'\x5A5A';
        uldn_keyValueDisplayName_nid_postfix(ldn, "x", mutValue.data(), raceResult.data(),
                                             static_cast<std::int32_t>(raceResult.size()), &status);
        Require(raceResult[5001] == u'\x5A5A');
    }
    stopRace.store(true, std::memory_order_relaxed);
    mutator.join();

    uldn_close_nid_postfix(ldn);
    RequireGuestFault([&] { uldn_close_nid_postfix(ldn); }, 55);
}

void TestLocaleOrientationAndDefault() {
    std::int32_t status = 1;
    Require(uloc_getLineOrientation_nid_postfix("en", &status) == 4);
    Require(status == 1);

    status = 0;
    const auto orient = uloc_getLineOrientation_nid_postfix("en", &status);
    Require((orient == 2 && status <= 0) || (orient == 4 && status > 0));

    RequireGuestFault([&] {
        uloc_getLineOrientation_nid_postfix("en", reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 56);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uloc_getLineOrientation_nid_postfix(reinterpret_cast<const char*>(std::uintptr_t{0x10}), &localStatus);
    }, 57);

    RequireGuestFault([&] {
        uloc_setDefault_nid_postfix("en_US", reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 58);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        uloc_setDefault_nid_postfix(reinterpret_cast<const char*>(std::uintptr_t{0x10}), &localStatus);
    }, 59);
}

void TestGuestFaultCleanupFamilies() {
    std::int32_t status = 0;
    auto* fpi = ufieldpositer_open_nid_postfix(&status);
    Require(fpi != nullptr && status == 0);
    std::int32_t begin = 99;
    std::int32_t end = 99;
    Require(ufieldpositer_next_nid_postfix(fpi, &begin, &end) == -1);
    ufieldpositer_close_nid_postfix(fpi);

    RequireGuestFault([&] { ufieldpositer_close_nid_postfix(fpi); }, 60);
    RequireGuestFault([&] {
        ufieldpositer_open_nid_postfix(reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10}));
    }, 61);

    RequireGuestFault([&] {
        ulistfmt_close_nid_postfix(reinterpret_cast<UListFormatter*>(std::uintptr_t{0x10}));
    }, 62);
    RequireGuestFault([&] {
        ulistfmt_closeResult_nid_postfix(reinterpret_cast<UFormattedList*>(std::uintptr_t{0x10}));
    }, 63);
    RequireGuestFault([&] {
        ulistfmt_openForType_nid_postfix("en", 0, 0, nullptr);
    }, 64);

    RequireInvalidArgument([&] {
        ureldatefmt_close_nid_postfix(reinterpret_cast<URelativeDateTimeFormatter*>(std::uintptr_t{0x10}));
    }, 65);
    RequireInvalidArgument([&] {
        std::int32_t localStatus = 0;
        char16_t buf[8]{};
        ureldatefmt_format_nid_postfix(reinterpret_cast<const URelativeDateTimeFormatter*>(std::uintptr_t{0x10}),
                                       1.0, 0, buf, 8, &localStatus);
    }, 66);
    RequireGuestFault([&] {
        std::int32_t localStatus = 0;
        char16_t buf[8]{};
        ureldatefmt_format_nid_postfix(nullptr, 1.0, 0, buf, 8, &localStatus);
    }, 69);

    status = 0;
    const auto* nfc = unorm2_getNFCInstance_nid_postfix(&status);
    Require(nfc != nullptr && status == 0);
    RequireGuestFault([&] {
        unorm2_close_nid_postfix(const_cast<std::remove_const_t<std::remove_pointer_t<decltype(nfc)>>*>(nfc));
    }, 67);

    status = 0;
    const auto* borrowedSet = u_getBinaryPropertySet_nid_postfix(0, &status);
    Require(borrowedSet != nullptr && status == 0);
    RequireGuestFault([&] {
        uset_close_nid_postfix(const_cast<USet*>(borrowedSet));
    }, 68);
}

} // namespace

int main() {
    TestTrace();
    TestNumberingSystem();
    TestIdna();
    TestLocaleDisplayNames();
    TestLocaleOrientationAndDefault();
    TestGuestFaultCleanupFamilies();
    return 0;
}
