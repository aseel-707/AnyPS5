#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "udataswp.h"
#include "unicode/utypes.h"
#include "uresdata.h"
#undef ucurr_getName
#undef ucurr_openISOCurrencies
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

static_assert(std::is_same_v<decltype(&ucurr_countCurrencies_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char*, double, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_forLocale_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char*, char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_forLocaleAndDate_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char*, double, std::int32_t, char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getDefaultFractionDigits_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char16_t*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getDefaultFractionDigitsForUsage_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getKeywordValuesForLocale_nid_postfix),
                             UEnumeration* (APS5_VABI*)(const char*, const char*, std::int8_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getName),
                             const char16_t* (APS5_VABI*)(const char16_t*, const char*, std::int32_t, std::int8_t*, std::int32_t*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getNumericCode_nid_postfix),
                             std::int32_t (APS5_VABI*)(const char16_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getPluralName_nid_postfix),
                             const char16_t* (APS5_VABI*)(const char16_t*, const char*, std::int8_t*, const char*, std::int32_t*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getRoundingIncrement_nid_postfix),
                             double (APS5_VABI*)(const char16_t*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_getRoundingIncrementForUsage_nid_postfix),
                             double (APS5_VABI*)(const char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_isAvailable_nid_postfix),
                             std::int8_t (APS5_VABI*)(const char16_t*, double, double, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_openISOCurrencies),
                             UEnumeration* (APS5_VABI*)(std::uint32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_register_nid_postfix),
                             const void* (APS5_VABI*)(const char16_t*, const char*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ucurr_unregister_nid_postfix),
                             std::int8_t (APS5_VABI*)(const void*, std::int32_t*)>);

namespace {

constexpr std::size_t HeaderSize = 32;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t StringNotTerminatedWarning = -124;
constexpr std::int32_t CurrSymbolName = 0;
constexpr std::int32_t CurrLongName = 1;
constexpr std::int32_t CurrNarrowSymbolName = 2;
constexpr std::int32_t CurrUsageStandard = 0;
constexpr std::int32_t CurrUsageCash = 1;
constexpr std::uint32_t CurrAll = 0x7fffffffu;
constexpr std::uint32_t CurrCommon = 1u;
constexpr std::uint32_t CurrNonDeprecated = 8u;
constexpr double Date1995 = 788918400000.0;
constexpr double Date2025 = 1735689600000.0;

void* APS5_VABI TestAlloc_nid_no_patch(std::size_t size) { return std::malloc(size); }
void APS5_VABI TestFree_nid_no_patch(void* pointer) { std::free(pointer); }
void* APS5_VABI TestCalloc_nid_no_patch(std::size_t count, std::size_t size) { return std::calloc(count, size); }
void* APS5_VABI TestRealloc_nid_no_patch(void* pointer, std::size_t size) { return std::realloc(pointer, size); }
void* APS5_VABI TestAlign_nid_no_patch(std::size_t, std::size_t) { throw std::runtime_error("unexpected aligned_alloc"); }
void* APS5_VABI TestRealign_nid_no_patch(void*, std::size_t, std::size_t) { throw std::runtime_error("unexpected realign"); }
int APS5_VABI TestPosixAlign_nid_no_patch(void**, std::size_t, std::size_t) { throw std::runtime_error("unexpected posix_memalign"); }

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("icu currency behavior: " + message);
}

template <class Fn>
void RequireFaultPreservingErrno(Fn&& fn, const std::string& message) {
    errno = 79;
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& ex) {
        threw = std::string_view(ex.what()).find("faults on") != std::string_view::npos;
    }
    Require(threw && errno == 79, message);
}

template <class Fn>
void RequireNotImplementedPreservingErrno(Fn&& fn, const std::string& message) {
    errno = 79;
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& ex) {
        threw = std::string_view(ex.what()).find("not implemented") != std::string_view::npos;
    }
    Require(threw && errno == 79, message);
}

void Put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void Put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    Require(in.is_open(), "failed to open " + path.string());
    const auto size = in.tellg();
    Require(size > 0, "empty file " + path.string());
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    Require(static_cast<bool>(in.read(reinterpret_cast<char*>(data.data()), size)), "failed to read " + path.string());
    return data;
}

std::vector<std::uint8_t> SwapResToNative(const std::vector<std::uint8_t>& input) {
    std::vector<std::uint8_t> output(input.size());
    UErrorCode status = U_ZERO_ERROR;
    UDataSwapper* ds = udata_openSwapperForInputData(
        input.data(), static_cast<std::int32_t>(input.size()), U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
    Require(U_SUCCESS(status) && ds != nullptr, "udata_openSwapperForInputData failed");
    const std::int32_t swapped =
        ures_swap(ds, input.data(), static_cast<std::int32_t>(input.size()), output.data(), &status);
    udata_closeSwapper(ds);
    Require(U_SUCCESS(status) && swapped > 0, "ures_swap failed");
    output.resize(static_cast<std::size_t>(swapped));
    return output;
}

struct ArchiveEntry {
    std::string name;
    std::vector<std::uint8_t> data;
};

std::vector<std::uint8_t> BuildCommonData(std::vector<ArchiveEntry> entries) {
    std::sort(entries.begin(), entries.end(),
              [](const ArchiveEntry& a, const ArchiveEntry& b) { return a.name < b.name; });
    const std::size_t count = entries.size();
    const std::size_t tocOffset = HeaderSize;
    std::size_t namesCursor = tocOffset + 4 + count * 8;
    std::vector<std::size_t> nameOffsets(count);
    for (std::size_t i = 0; i < count; ++i) {
        nameOffsets[i] = namesCursor;
        namesCursor += entries[i].name.size() + 1;
    }
    std::size_t dataCursor = (namesCursor + 15) / 16 * 16;
    std::vector<std::size_t> dataOffsets(count);
    for (std::size_t i = 0; i < count; ++i) {
        dataOffsets[i] = dataCursor;
        dataCursor += (entries[i].data.size() + 15) / 16 * 16;
    }
    std::vector<std::uint8_t> image(dataCursor, 0);
    Put16(image, 0, HeaderSize);
    image[2] = 0xda;
    image[3] = 0x27;
    Put16(image, 4, 20);
    image[8] = U_IS_BIG_ENDIAN;
    image[9] = U_CHARSET_FAMILY;
    image[10] = U_SIZEOF_UCHAR;
    std::memcpy(image.data() + 12, "CmnD", 4);
    image[16] = 1;
    Put32(image, tocOffset, static_cast<std::uint32_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        Put32(image, tocOffset + 4 + i * 8, static_cast<std::uint32_t>(nameOffsets[i] - tocOffset));
        Put32(image, tocOffset + 8 + i * 8, static_cast<std::uint32_t>(dataOffsets[i] - tocOffset));
        std::memcpy(image.data() + nameOffsets[i], entries[i].name.data(), entries[i].name.size());
        std::memcpy(image.data() + dataOffsets[i], entries[i].data.data(), entries[i].data.size());
    }
    return image;
}

std::vector<std::string> CollectEnumeration(UEnumeration* en) {
    std::vector<std::string> result;
    std::int32_t status = 0;
    const std::int32_t count = uenum_count_nid_postfix(en, &status);
    Require(status == 0 && count >= 0, "uenum_count failed");
    for (;;) {
        std::int32_t len = 0;
        const char* item = uenum_next_nid_postfix(en, &len, &status);
        Require(status == 0, "uenum_next failed");
        if (!item) break;
        result.emplace_back(item, static_cast<std::size_t>(len));
    }
    Require(static_cast<std::int32_t>(result.size()) == count, "enumeration count mismatch");
    return result;
}

void RunNamesAndProperties() {
    std::int32_t status = 0;
    std::int32_t len = 0;
    std::int8_t isChoice = 1;
    const char16_t* sym = ucurr_getName(u"USD", "en_US", CurrSymbolName, &isChoice, &len, &status);
    Require(sym != nullptr && status <= 0 && std::u16string_view(sym, static_cast<std::size_t>(len)) == u"$",
            "USD symbol in en_US should be $");
    Require(isChoice == 0, "USD symbol should not be choice format");

    status = 0;
    len = 0;
    const char16_t* longName = ucurr_getName(u"USD", "en_US", CurrLongName, nullptr, &len, &status);
    Require(longName != nullptr && status <= 0 &&
                std::u16string_view(longName, static_cast<std::size_t>(len)) == u"US Dollar",
            "USD long name in en_US should be US Dollar");

    status = 0;
    len = 0;
    const char16_t* narrow = ucurr_getName(u"USD", "en_US", CurrNarrowSymbolName, nullptr, &len, &status);
    Require(narrow != nullptr && status <= 0 && std::u16string_view(narrow, static_cast<std::size_t>(len)) == u"$",
            "USD narrow symbol should be $");

    const char16_t unknown[] = u"ZZZ";
    status = 0;
    len = 0;
    const char16_t* fallback = ucurr_getName(unknown, "en_US", CurrSymbolName, nullptr, &len, &status);
    Require(fallback == unknown && len == 3 && status <= 0,
            "unknown currency should return original guest currency pointer");

    status = 0;
    len = 0;
    const char16_t* one = ucurr_getPluralName_nid_postfix(u"USD", "en_US", nullptr, "one", &len, &status);
    Require(one != nullptr && status <= 0 && std::u16string_view(one, static_cast<std::size_t>(len)) == u"US dollar",
            "USD plural one should be US dollar");

    status = 0;
    len = 0;
    const char16_t* other = ucurr_getPluralName_nid_postfix(u"USD", "en_US", nullptr, "other", &len, &status);
    Require(other != nullptr && status <= 0 && std::u16string_view(other, static_cast<std::size_t>(len)) == u"US dollars",
            "USD plural other should be US dollars");

    status = 0;
    len = 0;
    const char16_t* pluralFallback = ucurr_getPluralName_nid_postfix(unknown, "en_US", nullptr, "other", &len, &status);
    Require(pluralFallback == unknown && len == 3 && status <= 0,
            "unknown plural currency should return original guest pointer");

    status = 0;
    Require(ucurr_getDefaultFractionDigits_nid_postfix(u"USD", &status) == 2 && status == 0, "USD digits == 2");
    Require(ucurr_getDefaultFractionDigits_nid_postfix(u"JPY", &status) == 0 && status == 0, "JPY digits == 0");
    Require(ucurr_getDefaultFractionDigits_nid_postfix(u"KWD", &status) == 3 && status == 0, "KWD digits == 3");
    Require(ucurr_getDefaultFractionDigitsForUsage_nid_postfix(u"USD", CurrUsageStandard, &status) == 2 && status == 0,
            "USD standard digits == 2");
    Require(ucurr_getDefaultFractionDigitsForUsage_nid_postfix(u"CAD", CurrUsageCash, &status) == 2 && status == 0,
            "CAD cash digits == 2");

    status = 0;
    Require(ucurr_getRoundingIncrement_nid_postfix(u"USD", &status) == 0.0 && status == 0, "USD rounding == 0.0");
    const double chfCash = ucurr_getRoundingIncrementForUsage_nid_postfix(u"CHF", CurrUsageCash, &status);
    Require(status == 0 && std::fabs(chfCash - 0.05) < 1e-9, "CHF cash rounding == 0.05");

    Require(ucurr_getNumericCode_nid_postfix(u"USD") == 840, "USD numeric code == 840");
    Require(ucurr_getNumericCode_nid_postfix(u"EUR") == 978, "EUR numeric code == 978");
    Require(ucurr_getNumericCode_nid_postfix(u"JPY") == 392, "JPY numeric code == 392");
    Require(ucurr_getNumericCode_nid_postfix(u"ZZZ") == 0, "unknown numeric code == 0");
    Require(ucurr_getNumericCode_nid_postfix(nullptr) == 0, "null numeric code == 0");
}

void RunLocaleDateEnumerationsAndRegistration() {
    std::int32_t status = 0;
    std::array<char16_t, 8> buf{};
    const std::int32_t usLen = ucurr_forLocale_nid_postfix("en_US", buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(usLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"USD", "en_US -> USD");

    status = 0;
    const std::int32_t jpLen = ucurr_forLocale_nid_postfix("ja_JP", buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(jpLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"JPY", "ja_JP -> JPY");

    status = 0;
    const std::int32_t preflight = ucurr_forLocale_nid_postfix("en_US", nullptr, 0, &status);
    Require(preflight == 3 && status == BufferOverflow, "preflight should return 3 with U_BUFFER_OVERFLOW_ERROR");

    status = 0;
    std::array<char16_t, 3> exact{};
    const std::int32_t exactLen = ucurr_forLocale_nid_postfix("en_US", exact.data(), 3, &status);
    Require(exactLen == 3 && status == StringNotTerminatedWarning,
            "exact buffer should warn U_STRING_NOT_TERMINATED_WARNING");

    status = 0;
    const std::int32_t demLen =
        ucurr_forLocaleAndDate_nid_postfix("de_DE", Date1995, 1, buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(demLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"DEM", "de_DE in 1995 -> DEM");

    status = 0;
    const std::int32_t eurLen =
        ucurr_forLocaleAndDate_nid_postfix("de_DE", Date2025, 1, buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(eurLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"EUR", "de_DE in 2025 -> EUR");

    status = 0;
    Require(ucurr_countCurrencies_nid_postfix("de_DE", Date2025, &status) >= 1 && status <= 0,
            "countCurrencies(de_DE, 2025) >= 1");
    status = 0;
    Require(ucurr_countCurrencies_nid_postfix("ja_JP", Date2025, &status) >= 1 && status <= 0,
            "countCurrencies(ja_JP, 2025) >= 1");
    status = 0;
    RequireNotImplementedPreservingErrno([&] { ucurr_countCurrencies_nid_postfix("en_US", Date2025, &status); },
                                         "countCurrencies(en_US, 2025) should throw on missing USN from date");
    status = 0;
    const std::int32_t usDateLen =
        ucurr_forLocaleAndDate_nid_postfix("en_US", Date2025, 1, buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(usDateLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"USD",
            "forLocaleAndDate(en_US, 2025, 1) should return USD before reaching USN");
    status = 0;
    const std::int32_t usZeroLen =
        ucurr_forLocaleAndDate_nid_postfix("en_US", Date2025, 0, buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(usZeroLen == 0 && status <= 0,
            "forLocaleAndDate(en_US, 2025, 0) should return 0 without reading dates");
    status = 0;
    RequireNotImplementedPreservingErrno([&] {
        ucurr_forLocaleAndDate_nid_postfix("en_US", Date2025, 2, buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    }, "forLocaleAndDate(en_US, 2025, 2) should throw on missing USN from date");

    status = 0;
    Require(ucurr_isAvailable_nid_postfix(u"USD", Date1995, Date2025, &status) == 1 && status == 0,
            "USD available 1995..2025");
    Require(ucurr_isAvailable_nid_postfix(u"EUR", Date2025, Date2025 + 86400000.0, &status) == 1 && status == 0,
            "EUR available in 2025");
    Require(ucurr_isAvailable_nid_postfix(u"EUR", Date1995, Date1995 + 86400000.0, &status) == 0 && status == 0,
            "EUR not available in 1995");
    Require(ucurr_isAvailable_nid_postfix(u"ZZZ", Date1995, Date2025, &status) == 0 && status == 0,
            "ZZZ not available");
    Require(ucurr_isAvailable_nid_postfix(u"USD", Date2025, Date1995, &status) == 0 && status == IllegalArgument,
            "from > to should set U_ILLEGAL_ARGUMENT_ERROR");

    status = 0;
    UEnumeration* iso = ucurr_openISOCurrencies(CurrCommon | CurrNonDeprecated, &status);
    Require(iso != nullptr && status == 0, "ucurr_openISOCurrencies failed");
    const auto isoList = CollectEnumeration(iso);
    uenum_close_nid_postfix(iso);
    Require(isoList.size() > 100, "ISO currencies should have > 100 entries");
    Require(std::find(isoList.begin(), isoList.end(), "USD") != isoList.end(), "ISO list should contain USD");
    Require(std::find(isoList.begin(), isoList.end(), "EUR") != isoList.end(), "ISO list should contain EUR");

    status = 0;
    UEnumeration* kw = ucurr_getKeywordValuesForLocale_nid_postfix("currency", "en_US", 1, &status);
    Require(kw != nullptr && status == 0, "ucurr_getKeywordValuesForLocale failed");
    const auto kwList = CollectEnumeration(kw);
    uenum_close_nid_postfix(kw);
    Require(std::find(kwList.begin(), kwList.end(), "USD") != kwList.end(), "en_US currency keywords should contain USD");

    status = 0;
    UEnumeration* kwAll = ucurr_getKeywordValuesForLocale_nid_postfix("currency", "en_US", 0, &status);
    Require(kwAll != nullptr && status == 0, "ucurr_getKeywordValuesForLocale(commonlyUsed=0) failed");
    const auto kwAllList = CollectEnumeration(kwAll);
    uenum_close_nid_postfix(kwAll);
    Require(kwAllList.size() > kwList.size(), "commonlyUsed=0 should return more currencies than commonlyUsed=1");

    status = 0;
    const void* key = ucurr_register_nid_postfix(u"JPY", "en_US", &status);
    Require(key != nullptr && status == 0, "ucurr_register failed");
    status = 0;
    const std::int32_t regLen =
        ucurr_forLocale_nid_postfix("en_US", buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(regLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"JPY",
            "registered en_US should return JPY");

    status = 0;
    Require(ucurr_unregister_nid_postfix(key, &status) == 1 && status == 0, "ucurr_unregister should succeed");
    Require(ucurr_unregister_nid_postfix(key, &status) == 0 && status == 0, "double unregister should return FALSE");
    Require(ucurr_unregister_nid_postfix(nullptr, &status) == 0 && status == 0, "null unregister should return FALSE");
    Require(ucurr_unregister_nid_postfix(reinterpret_cast<const void*>(std::uintptr_t{0x12340}), &status) == 0 &&
                status == 0,
            "forged key unregister should return FALSE");

    status = 0;
    const std::int32_t restoredLen =
        ucurr_forLocale_nid_postfix("en_US", buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(restoredLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"USD",
            "unregistered en_US should return USD");

    for (const char16_t* invalidIso : {static_cast<const char16_t*>(nullptr), u"", u"A", u"US", u"USDD"}) {
        status = 0;
        Require(ucurr_register_nid_postfix(invalidIso, "en_US", &status) == nullptr && status == IllegalArgument,
                "invalid isoCode length in ucurr_register should fail with U_ILLEGAL_ARGUMENT_ERROR");
    }

    status = 0;
    const void* key2 = ucurr_register_nid_postfix(u"EUR", "en_US", &status);
    Require(key2 != nullptr && key2 != key && status == 0,
            "re-registration should return a fresh non-reused opaque key");
    status = 0;
    Require(ucurr_unregister_nid_postfix(key, &status) == 0 && status == 0,
            "stale key unregister should return FALSE and not disturb active registration");
    status = 0;
    const std::int32_t activeLen =
        ucurr_forLocale_nid_postfix("en_US", buf.data(), static_cast<std::int32_t>(buf.size()), &status);
    Require(activeLen == 3 && status <= 0 && std::u16string_view(buf.data(), 3) == u"EUR",
            "active registration should remain EUR after stale unregister");
    status = 0;
    Require(ucurr_unregister_nid_postfix(key2, &status) == 1 && status == 0, "unregister key2 should succeed");

    std::atomic<int> ready{0};
    std::atomic<int> formatterOps{0};
    std::atomic<bool> stop{false};
    std::atomic<bool> failed{false};
    std::thread mutator([&] {
        ready.fetch_add(1, std::memory_order_acq_rel);
        while (ready.load(std::memory_order_acquire) < 2) std::this_thread::yield();
        for (int i = 0; (i < 80 || formatterOps.load(std::memory_order_acquire) < 40) &&
                        !failed.load(std::memory_order_acquire);
             ++i) {
            std::int32_t st = 0;
            const void* reg = ucurr_register_nid_postfix(u"JPY", "en_US", &st);
            if (!reg || st != 0) {
                failed.store(true, std::memory_order_release);
                break;
            }
            if (ucurr_unregister_nid_postfix(reg, &st) != 1 || st != 0) {
                failed.store(true, std::memory_order_release);
                break;
            }
        }
        stop.store(true, std::memory_order_release);
    });
    std::thread formatter([&] {
        ready.fetch_add(1, std::memory_order_acq_rel);
        while (ready.load(std::memory_order_acquire) < 2) std::this_thread::yield();
        while (!stop.load(std::memory_order_acquire) && !failed.load(std::memory_order_acquire)) {
            std::int32_t st = 0;
            UNumberFormat* nf = unum_open_nid_postfix(2, nullptr, 0, "en_US", nullptr, &st);
            if (!nf || st > 0) {
                if (nf) unum_close_nid_postfix(nf);
                failed.store(true, std::memory_order_release);
                break;
            }
            std::array<char16_t, 32> out{};
            std::int32_t fmtSt = 0;
            unum_formatDouble_nid_postfix(nf, 12.34, out.data(), static_cast<std::int32_t>(out.size()), nullptr, &fmtSt);
            unum_close_nid_postfix(nf);
            if (fmtSt > 0) {
                failed.store(true, std::memory_order_release);
                break;
            }
            st = 0;
            UNumberFormatter* numf = unumf_openForSkeletonAndLocale_nid_postfix(u"currency/USD", -1, "en_US", &st);
            if (!numf || st > 0) {
                if (numf) unumf_close_nid_postfix(numf);
                failed.store(true, std::memory_order_release);
                break;
            }
            UFormattedNumber* res = unumf_openResult_nid_postfix(&st);
            if (!res || st > 0) {
                if (res) unumf_closeResult_nid_postfix(res);
                unumf_close_nid_postfix(numf);
                failed.store(true, std::memory_order_release);
                break;
            }
            unumf_formatDouble_nid_postfix(numf, 12.34, res, &st);
            unumf_closeResult_nid_postfix(res);
            unumf_close_nid_postfix(numf);
            if (st > 0) {
                failed.store(true, std::memory_order_release);
                break;
            }
            formatterOps.fetch_add(1, std::memory_order_release);
        }
    });
    mutator.join();
    formatter.join();
    Require(!failed.load(std::memory_order_relaxed),
            "concurrent ucurr_register/unregister with number formatters failed");
    Require(formatterOps.load(std::memory_order_relaxed) >= 40,
            "formatter worker did not execute during concurrent registration");
}

void RunErrorPathsAndGuestPointers() {
    std::int32_t failing = IllegalArgument;
    Require(ucurr_countCurrencies_nid_postfix("en_US", Date2025, &failing) == 0 && failing == IllegalArgument,
            "failing status short-circuit for countCurrencies");
    Require(ucurr_forLocale_nid_postfix("en_US", nullptr, 0, &failing) == 0 && failing == IllegalArgument,
            "failing status short-circuit for forLocale");
    Require(ucurr_forLocaleAndDate_nid_postfix("en_US", Date2025, 1, nullptr, 0, &failing) == 0 &&
                failing == IllegalArgument,
            "failing status short-circuit for forLocaleAndDate");
    Require(ucurr_getDefaultFractionDigits_nid_postfix(u"USD", &failing) == 0 && failing == IllegalArgument,
            "failing status short-circuit for getDefaultFractionDigits");
    Require(ucurr_getName(u"USD", "en_US", CurrSymbolName, nullptr, nullptr, &failing) == nullptr &&
                failing == IllegalArgument,
            "failing status short-circuit for getName");
    Require(ucurr_openISOCurrencies(CurrAll, &failing) == nullptr && failing == IllegalArgument,
            "failing status short-circuit for openISOCurrencies");

    auto* badPtr = reinterpret_cast<void*>(std::uintptr_t{0x10});
    std::int32_t status = 0;
    RequireFaultPreservingErrno([&] { ucurr_countCurrencies_nid_postfix("en_US", Date2025, static_cast<std::int32_t*>(badPtr)); },
                                "bad status in countCurrencies should fault");
    RequireFaultPreservingErrno([&] { ucurr_forLocale_nid_postfix(static_cast<const char*>(badPtr), nullptr, 0, &status); },
                                "bad locale in forLocale should fault");
    RequireFaultPreservingErrno([&] { ucurr_forLocale_nid_postfix("en_US", static_cast<char16_t*>(badPtr), 4, &status); },
                                "bad buffer in forLocale should fault");
    RequireFaultPreservingErrno([&] { ucurr_getDefaultFractionDigits_nid_postfix(static_cast<const char16_t*>(badPtr), &status); },
                                "bad currency in getDefaultFractionDigits should fault");
    RequireFaultPreservingErrno([&] { ucurr_getNumericCode_nid_postfix(static_cast<const char16_t*>(badPtr)); },
                                "bad currency in getNumericCode should fault");
    RequireFaultPreservingErrno([&] { ucurr_getName(static_cast<const char16_t*>(badPtr), "en_US", CurrSymbolName, nullptr, nullptr, &status); },
                                "bad currency in getName should fault");
    RequireFaultPreservingErrno([&] { ucurr_getPluralName_nid_postfix(u"USD", "en_US", nullptr, static_cast<const char*>(badPtr), nullptr, &status); },
                                "bad pluralCount in getPluralName should fault");
    RequireFaultPreservingErrno([&] { ucurr_register_nid_postfix(static_cast<const char16_t*>(badPtr), "en_US", &status); },
                                "bad isoCode in register should fault");
    RequireFaultPreservingErrno([&] { ucurr_openISOCurrencies(CurrAll, static_cast<std::int32_t*>(badPtr)); },
                                "bad status in openISOCurrencies should fault");
}

} // namespace

int main(int argc, char** argv) {
    Require(argc == 3, "expected paths to ICU core and curr data directories");
    std::array<void*, 10> api{
        reinterpret_cast<void*>(TestAlloc_nid_no_patch), reinterpret_cast<void*>(TestFree_nid_no_patch),
        reinterpret_cast<void*>(TestCalloc_nid_no_patch), reinterpret_cast<void*>(TestRealloc_nid_no_patch),
        reinterpret_cast<void*>(TestAlign_nid_no_patch), reinterpret_cast<void*>(TestRealign_nid_no_patch),
        reinterpret_cast<void*>(TestPosixAlign_nid_no_patch)};
    ApplicationHeapRegister_nid_no_patch(api.data());
    const std::filesystem::path coreDir(argv[1]);
    const std::filesystem::path currDir(argv[2]);
    std::vector<ArchiveEntry> entries;
    for (const char* file : {"supplementalData.res", "currencyNumericCodes.res", "numberingSystems.res",
                             "plurals.res", "pool.res", "root.res", "en.res", "en_US.res", "de.res", "ja.res"}) {
        entries.push_back({std::string(U_ICUDATA_NAME) + "/" + file,
                           SwapResToNative(ReadFileBytes(coreDir / file))});
    }
    for (const char* file : {"pool.res", "root.res", "en.res", "ja.res", "de.res", "res_index.res", "supplementalData.res"}) {
        entries.push_back({std::string(U_ICUDATA_NAME) + "/curr/" + file,
                           SwapResToNative(ReadFileBytes(currDir / file))});
    }
    static std::vector<std::uint8_t> storage;
    storage = BuildCommonData(std::move(entries));
    std::int32_t status = 0;
    udata_setCommonData_nid_postfix(storage.data(), &status);
    Require(status == 0, "udata_setCommonData failed with status " + std::to_string(status));

    RunNamesAndProperties();
    RunLocaleDateEnumerationsAndRegistration();
    RunErrorPathsAndGuestPointers();
    return 0;
}
