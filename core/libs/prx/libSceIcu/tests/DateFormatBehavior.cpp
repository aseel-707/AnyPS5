#include "prx/libSceIcu/libSceIcu.hpp"
#include "ucmndata.h"
#include "unicode/udata.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr std::size_t HeaderWords = 7;
constexpr std::int32_t ZeroError = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t StringNotTerminated = -124;

constexpr std::int32_t StylePattern = -2;
constexpr std::int32_t SymbolMonths = 1;
constexpr std::int32_t SymbolWeekdays = 3;
constexpr std::int32_t FieldYear = 1;

struct TableNode;
struct ArrayNode;
struct IntVectorNode;
using ResValue = std::variant<std::u16string_view, TableNode, ArrayNode, IntVectorNode>;

struct TableNode {
    std::vector<std::pair<std::string_view, ResValue>> entries;
};

struct ArrayNode {
    std::vector<std::u16string_view> items;
};

struct IntVectorNode {
    std::vector<std::int32_t> values;
};

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "ICU DateFormat behavior check failed: %s\n", message);
    std::abort();
}

template<typename TAction>
void RequireFaultPreservingErrno(TAction&& action, const char* message) {
    errno = 79;
    bool threw = false;
    try {
        action();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw && errno == 79, message);
}

void Append16(std::vector<std::uint8_t>& payload, std::uint16_t value) {
    const auto position = payload.size();
    payload.resize(position + sizeof(value));
    std::memcpy(payload.data() + position, &value, sizeof(value));
}

void Append32(std::vector<std::uint8_t>& payload, std::uint32_t value) {
    const auto position = payload.size();
    payload.resize(position + sizeof(value));
    std::memcpy(payload.data() + position, &value, sizeof(value));
}

void Align(std::vector<std::uint8_t>& payload) {
    while (payload.size() % 4 != 0) payload.push_back(0);
}

std::uint16_t InternKey(std::vector<std::uint8_t>& payload, std::string_view key,
                        std::vector<std::pair<std::string_view, std::uint16_t>>& keyPool) {
    for (const auto& existing : keyPool) {
        if (existing.first == key) return existing.second;
    }
    const auto offset = static_cast<std::uint16_t>(payload.size());
    payload.insert(payload.end(), key.begin(), key.end());
    payload.push_back(0);
    keyPool.emplace_back(key, offset);
    return offset;
}

void CollectKeys(const TableNode& table, std::vector<std::uint8_t>& payload,
                 std::vector<std::pair<std::string_view, std::uint16_t>>& keyPool) {
    for (const auto& entry : table.entries) {
        InternKey(payload, entry.first, keyPool);
        if (const auto* child = std::get_if<TableNode>(&entry.second)) {
            CollectKeys(*child, payload, keyPool);
        }
    }
}

std::uint32_t AppendString(std::vector<std::uint8_t>& payload, std::u16string_view text) {
    Align(payload);
    const auto offset = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));
    Append32(payload, static_cast<std::uint32_t>(text.size()));
    for (const char16_t unit : text) Append16(payload, unit);
    Append16(payload, 0);
    Align(payload);
    return offset;
}

std::uint32_t AppendArray(std::vector<std::uint8_t>& payload, const ArrayNode& node) {
    std::vector<std::uint32_t> encoded;
    encoded.reserve(node.items.size());
    for (const auto item : node.items) encoded.push_back(AppendString(payload, item));
    Align(payload);
    const auto offset = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));
    Append32(payload, static_cast<std::uint32_t>(encoded.size()));
    for (const auto item : encoded) Append32(payload, item);
    return (std::uint32_t{8} << 28) | offset;
}

std::uint32_t AppendIntVector(std::vector<std::uint8_t>& payload, const IntVectorNode& node) {
    Align(payload);
    const auto offset = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));
    Append32(payload, static_cast<std::uint32_t>(node.values.size()));
    for (const auto value : node.values) Append32(payload, static_cast<std::uint32_t>(value));
    return (std::uint32_t{14} << 28) | offset;
}

std::uint32_t AppendTable(std::vector<std::uint8_t>& payload,
                          const std::vector<std::pair<std::uint16_t, std::uint32_t>>& items) {
    Align(payload);
    const auto offset = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));
    Append16(payload, static_cast<std::uint16_t>(items.size()));
    for (const auto& item : items) Append16(payload, item.first);
    if ((items.size() & 1u) == 0) Append16(payload, 0);
    for (const auto& item : items) Append32(payload, item.second);
    return (std::uint32_t{2} << 28) | offset;
}

std::uint32_t EmitNode(const TableNode& table, std::vector<std::uint8_t>& payload,
                       const std::vector<std::pair<std::string_view, std::uint16_t>>& keyPool) {
    auto sorted = table.entries;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::pair<std::uint16_t, std::uint32_t>> items;
    items.reserve(sorted.size());
    for (const auto& entry : sorted) {
        std::uint16_t keyOffset = 0;
        for (const auto& existing : keyPool) {
            if (existing.first == entry.first) {
                keyOffset = existing.second;
                break;
            }
        }
        std::uint32_t encoded = 0;
        if (const auto* str = std::get_if<std::u16string_view>(&entry.second)) {
            encoded = AppendString(payload, *str);
        } else if (const auto* arr = std::get_if<ArrayNode>(&entry.second)) {
            encoded = AppendArray(payload, *arr);
        } else if (const auto* vec = std::get_if<IntVectorNode>(&entry.second)) {
            encoded = AppendIntVector(payload, *vec);
        } else {
            encoded = EmitNode(std::get<TableNode>(entry.second), payload, keyPool);
        }
        items.emplace_back(keyOffset, encoded);
    }
    return AppendTable(payload, items);
}

std::vector<std::uint32_t> BuildBundleFromTable(const TableNode& rootTable) {
    std::vector<std::uint8_t> payload(HeaderWords * sizeof(std::uint32_t), 0);
    std::vector<std::pair<std::string_view, std::uint16_t>> keyPool;
    CollectKeys(rootTable, payload, keyPool);
    Align(payload);
    const auto keysTop = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));
    const auto root = EmitNode(rootTable, payload, keyPool);
    Align(payload);
    const auto bundleTop = static_cast<std::uint32_t>(payload.size() / sizeof(std::uint32_t));

    const std::array<std::uint32_t, HeaderWords> header{root, 6, keysTop, bundleTop, bundleTop, 2, 0};
    std::memcpy(payload.data(), header.data(), sizeof(header));
    const DataHeader resourceHeader{
        sizeof(DataHeader), 0xda, 0x27,
        {sizeof(UDataInfo), 0, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, U_SIZEOF_UCHAR, 0,
         {'R', 'e', 's', 'B'}, {1, 2, 0, 0}, {}}};
    std::vector<std::uint32_t> bundle((sizeof(resourceHeader) + payload.size() + sizeof(std::uint32_t) - 1) /
                                          sizeof(std::uint32_t),
                                      0);
    std::memcpy(bundle.data(), &resourceHeader, sizeof(resourceHeader));
    std::memcpy(reinterpret_cast<std::uint8_t*>(bundle.data()) + sizeof(resourceHeader), payload.data(), payload.size());
    return bundle;
}

std::vector<std::uint32_t> BuildLocaleBundle() {
    const ArrayNode months{{u"January", u"February", u"March", u"April", u"May", u"June",
                            u"July", u"August", u"September", u"October", u"November", u"December"}};
    const ArrayNode shortMonths{{u"Jan", u"Feb", u"Mar", u"Apr", u"May", u"Jun",
                                 u"Jul", u"Aug", u"Sep", u"Oct", u"Nov", u"Dec"}};
    const ArrayNode quarters{{u"Q1", u"Q2", u"Q3", u"Q4"}};
    const ArrayNode days{{u"Sunday", u"Monday", u"Tuesday", u"Wednesday", u"Thursday", u"Friday", u"Saturday"}};
    const ArrayNode shortDays{{u"Sun", u"Mon", u"Tue", u"Wed", u"Thu", u"Fri", u"Sat"}};
    const ArrayNode narrowDays{{u"S", u"M", u"T", u"W", u"T", u"F", u"S"}};
    const ArrayNode amPm{{u"AM", u"PM"}};
    const ArrayNode dateTimePatterns{{
        u"HH:mm:ss zzzz", u"HH:mm:ss z", u"HH:mm:ss", u"HH:mm",
        u"EEEE, MMMM d, y", u"MMMM d, y", u"MMM d, y", u"M/d/yy",
        u"{1} {0}", u"{1} {0}", u"{1} {0}", u"{1} {0}", u"{1} {0}",
    }};

    const TableNode rootTable{{
        {"NumberElements", TableNode{{
            {"latn", TableNode{{
                {"patterns", TableNode{{
                    {"accountingFormat", std::u16string_view{u"¤#,##0.00;(¤#,##0.00)"}},
                    {"currencyFormat", std::u16string_view{u"¤#,##0.00"}},
                    {"decimalFormat", std::u16string_view{u"#,##0.###"}},
                    {"percentFormat", std::u16string_view{u"#,##0%"}},
                    {"scientificFormat", std::u16string_view{u"#E0"}},
                }}},
                {"symbols", TableNode{{
                    {"decimal", std::u16string_view{u"."}},
                    {"exponential", std::u16string_view{u"E"}},
                    {"group", std::u16string_view{u","}},
                    {"infinity", std::u16string_view{u"∞"}},
                    {"minusSign", std::u16string_view{u"-"}},
                    {"nan", std::u16string_view{u"NaN"}},
                    {"perMille", std::u16string_view{u"‰"}},
                    {"percentSign", std::u16string_view{u"%"}},
                    {"plusSign", std::u16string_view{u"+"}},
                    {"timeSeparator", std::u16string_view{u":"}},
                }}},
            }}},
        }}},
        {"calendar", TableNode{{
            {"gregorian", TableNode{{
                {"AmPmMarkers", amPm},
                {"DateTimePatterns", dateTimePatterns},
                {"dayNames", TableNode{{
                    {"format", TableNode{{
                        {"abbreviated", shortDays},
                        {"narrow", narrowDays},
                        {"wide", days},
                    }}},
                    {"stand-alone", TableNode{{
                        {"narrow", narrowDays},
                    }}},
                }}},
                {"eras", TableNode{{
                    {"abbreviated", TableNode{{
                        {"0", std::u16string_view{u"BC"}},
                        {"1", std::u16string_view{u"AD"}},
                    }}},
                }}},
                {"monthNames", TableNode{{
                    {"format", TableNode{{
                        {"abbreviated", shortMonths},
                        {"wide", months},
                    }}},
                }}},
                {"quarters", TableNode{{
                    {"format", TableNode{{
                        {"wide", quarters},
                    }}},
                    {"stand-alone", TableNode{{
                        {"narrow", quarters},
                    }}},
                }}},
            }}},
        }}},
    }};
    return BuildBundleFromTable(rootTable);
}

std::vector<std::uint32_t> BuildSupplementalDataBundle() {
    const TableNode rootTable{{
        {"calendarData", TableNode{{
            {"gregorian", TableNode{{
                {"eras", TableNode{{
                    {"0", TableNode{{
                        {"end", IntVectorNode{{0, 12, 31}}},
                    }}},
                    {"1", TableNode{{
                        {"start", IntVectorNode{{1, 1, 1}}},
                    }}},
                }}},
            }}},
        }}},
        {"calendarPreferenceData", TableNode{{
            {"001", ArrayNode{{u"gregorian"}}},
        }}},
        {"weekData", TableNode{{
            {"001", IntVectorNode{{2, 1, 7, 0, 1, 86400000}}},
        }}},
    }};
    return BuildBundleFromTable(rootTable);
}

struct BundleEntry {
    const char* name;
    const void* data;
};

struct alignas(16) DataPackage {
    DataHeader header;
    std::uint32_t count;
    std::uint32_t reserved;
    BundleEntry entries[7];
};

struct FieldPos {
    std::int32_t field;
    std::int32_t beginIndex;
    std::int32_t endIndex;
};

void InstallTestLocaleData() {
    static const auto enBundle = BuildLocaleBundle();
    static const auto currBundle = BuildBundleFromTable(TableNode{{
        {"currencySpacing", TableNode{{
            {"beforeCurrency", TableNode{{
                {"currencyMatch", std::u16string_view{u"[:letter:]"}},
            }}},
        }}},
    }});
    static const auto supplementalBundle = BuildSupplementalDataBundle();
    static const DataPackage package{
        {sizeof(DataHeader), 0xda, 0x27,
         {sizeof(UDataInfo), 0, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, U_SIZEOF_UCHAR, 0,
          {'T', 'o', 'C', 'P'}, {1, 0, 0, 0}, {}}},
        7,
        0,
        {
            {U_ICUDATA_NAME "/curr/en.res", currBundle.data()},
            {U_ICUDATA_NAME "/curr/en_US.res", currBundle.data()},
            {U_ICUDATA_NAME "/curr/root.res", currBundle.data()},
            {U_ICUDATA_NAME "/en.res", enBundle.data()},
            {U_ICUDATA_NAME "/en_US.res", enBundle.data()},
            {U_ICUDATA_NAME "/root.res", enBundle.data()},
            {U_ICUDATA_NAME "/supplementalData.res", supplementalBundle.data()},
        }};
    std::int32_t status = ZeroError;
    udata_setCommonData_nid_postfix(&package, &status);
    Require(status == ZeroError, "udata_setCommonData failed");
}

void TestPatternFormatAndFields() {
    constexpr double TimestampMs = 1718461845000.0;
    const std::u16string_view pattern = u"yyyy-MM-dd HH:mm:ss";
    std::int32_t status = ZeroError;
    UDateFormat* fmt = udat_open_nid_postfix(StylePattern, StylePattern, "en_US", u"UTC", 3, pattern.data(),
                                             static_cast<std::int32_t>(pattern.size()), &status);
    Require(status <= 0 && fmt != nullptr, "udat_open pattern failed");

    char16_t patBuf[64]{};
    status = ZeroError;
    const std::int32_t patLen = udat_toPattern_nid_postfix(fmt, 0, patBuf, 64, &status);
    Require(status == ZeroError && std::u16string_view(patBuf, static_cast<std::size_t>(patLen)) == pattern,
            "udat_toPattern mismatch");

    status = ZeroError;
    const std::int32_t patPreflight = udat_toPattern_nid_postfix(fmt, 0, nullptr, 0, &status);
    Require(status == BufferOverflow && patPreflight == patLen, "udat_toPattern preflight failed");

    char16_t outBuf[64]{};
    FieldPos pos{FieldYear, 0, 0};
    status = ZeroError;
    const std::int32_t outLen = udat_format_nid_postfix(fmt, TimestampMs, outBuf, 64,
                                                        reinterpret_cast<UFieldPosition*>(&pos), &status);
    Require(status == ZeroError, "udat_format failed");
    const std::u16string_view formatted(outBuf, static_cast<std::size_t>(outLen));
    Require(formatted == u"2024-06-15 14:30:45", "udat_format output mismatch");
    Require(pos.beginIndex == 0 && pos.endIndex == 4, "udat_format field position mismatch");

    status = ZeroError;
    const std::int32_t preflightLen = udat_format_nid_postfix(fmt, TimestampMs, nullptr, 0, nullptr, &status);
    Require(status == BufferOverflow && preflightLen == outLen, "udat_format preflight failed");

    std::u16string exactBuf(static_cast<std::size_t>(outLen), u'x');
    status = ZeroError;
    const std::int32_t exactLen = udat_format_nid_postfix(fmt, TimestampMs, exactBuf.data(), outLen, nullptr, &status);
    Require(status == StringNotTerminated && exactLen == outLen && exactBuf == formatted,
            "udat_format exact cap warning failed");

    status = ZeroError;
    UFieldPositionIterator* fpos = ufieldpositer_open_nid_postfix(&status);
    Require(status == ZeroError && fpos != nullptr, "ufieldpositer_open failed");
    char16_t fieldsBuf[64]{};
    status = ZeroError;
    const std::int32_t fieldsLen = udat_formatForFields_nid_postfix(fmt, TimestampMs, fieldsBuf, 64, fpos, &status);
    Require(status == ZeroError && std::u16string_view(fieldsBuf, static_cast<std::size_t>(fieldsLen)) == formatted,
            "udat_formatForFields output mismatch");

    std::vector<std::int32_t> fields;
    std::int32_t beginIndex = 0;
    std::int32_t endIndex = 0;
    while (true) {
        const std::int32_t field = ufieldpositer_next_nid_postfix(fpos, &beginIndex, &endIndex);
        if (field < 0) break;
        Require(beginIndex >= 0 && endIndex >= beginIndex && endIndex <= fieldsLen, "invalid field bounds");
        fields.push_back(field);
    }
    Require(fields.size() >= 6, "udat_formatForFields should emit all 6 date/time fields");
    ufieldpositer_close_nid_postfix(fpos);

    const std::int32_t monthCount = udat_countSymbols_nid_postfix(fmt, SymbolMonths);
    const std::int32_t weekdayCount = udat_countSymbols_nid_postfix(fmt, SymbolWeekdays);
    Require(monthCount == 12 && weekdayCount == 8, "udat_countSymbols mismatch");
    char16_t symBuf[64]{};
    status = ZeroError;
    const std::int32_t symLen = udat_getSymbols_nid_postfix(fmt, SymbolMonths, 5, symBuf, 64, &status);
    Require(status == ZeroError && std::u16string_view(symBuf, static_cast<std::size_t>(symLen)) == u"June",
            "udat_getSymbols month 5 mismatch");

    const UCalendar* borrowed = udat_getCalendar_nid_postfix(fmt);
    Require(borrowed != nullptr, "udat_getCalendar returned null");
    const std::int32_t lenient = ucal_getAttribute_nid_postfix(borrowed, 0);
    Require(lenient == 0 || lenient == 1, "ucal_getAttribute on borrowed calendar failed");
    status = ZeroError;
    UCalendar* cloned = ucal_clone_nid_postfix(borrowed, &status);
    Require(status == ZeroError && cloned != nullptr, "ucal_clone on borrowed calendar failed");
    ucal_close_nid_postfix(cloned);

    RequireFaultPreservingErrno([&] { ucal_close_nid_postfix(const_cast<UCalendar*>(borrowed)); },
                                "ucal_close on borrowed calendar must fault");

    udat_close_nid_postfix(fmt);

    RequireFaultPreservingErrno([&] { ucal_getAttribute_nid_postfix(borrowed, 0); },
                                "borrowed calendar must be invalidated after udat_close");
    RequireFaultPreservingErrno([&] { udat_close_nid_postfix(fmt); }, "double udat_close must fault");
}

void TestGuestPointerSafety() {
    const std::size_t pageSize =
#ifdef _WIN32
        4096;
#else
        static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
#endif
    void* roPage = nullptr;
#ifdef _WIN32
    roPage = VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(roPage != nullptr, "VirtualAlloc failed");
#else
    roPage = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roPage != MAP_FAILED, "mmap failed");
#endif
    const std::int32_t zero = 0;
    std::memcpy(roPage, &zero, sizeof(zero));
#ifdef _WIN32
    DWORD oldProtect = 0;
    Require(VirtualProtect(roPage, pageSize, PAGE_READONLY, &oldProtect) != 0, "VirtualProtect failed");
#else
    Require(mprotect(roPage, pageSize, PROT_READ) == 0, "mprotect failed");
#endif
    auto* roStatus = static_cast<std::int32_t*>(roPage);
    auto* roU16 = static_cast<char16_t*>(roPage);
    auto* roPos = static_cast<UFieldPosition*>(roPage);
    auto* badStr = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    auto* badU16 = reinterpret_cast<const char16_t*>(std::uintptr_t{0x10});

    std::int32_t status = ZeroError;
    UDateFormat* fmt = udat_open_nid_postfix(StylePattern, StylePattern, "en_US", u"UTC", 3, u"yyyy-MM-dd", 10, &status);
    Require(status <= 0 && fmt != nullptr, "udat_open for guest pointer test failed");

    RequireFaultPreservingErrno([&] { udat_open_nid_postfix(StylePattern, StylePattern, badStr, u"UTC", 3, u"yyyy", 4, &status); },
                                "udat_open bad locale");
    RequireFaultPreservingErrno([&] { udat_open_nid_postfix(StylePattern, StylePattern, "en_US", badU16, 3, u"yyyy", 4, &status); },
                                "udat_open bad tz");
    RequireFaultPreservingErrno([&] { udat_open_nid_postfix(StylePattern, StylePattern, "en_US", u"UTC", 3, badU16, 4, &status); },
                                "udat_open bad pattern");
    RequireFaultPreservingErrno([&] { udat_format_nid_postfix(fmt, 0.0, roU16, 16, nullptr, &status); },
                                "udat_format ro buffer");
    RequireFaultPreservingErrno([&] { udat_format_nid_postfix(fmt, 0.0, nullptr, 0, roPos, &status); },
                                "udat_format ro position");
    RequireFaultPreservingErrno([&] { udat_format_nid_postfix(fmt, 0.0, nullptr, 0, nullptr, roStatus); },
                                "udat_format ro status");
    RequireFaultPreservingErrno([&] { udat_toPattern_nid_postfix(fmt, 0, roU16, 16, &status); },
                                "udat_toPattern ro buffer");

    status = ZeroError;
    Require(udat_open_nid_postfix(StylePattern, StylePattern, "en_US", u"UTC", -2, u"yyyy", 4, &status) == nullptr &&
                status == IllegalArgument,
            "udat_open invalid tz length");

    udat_close_nid_postfix(fmt);
#ifdef _WIN32
    VirtualFree(roPage, 0, MEM_RELEASE);
#else
    munmap(roPage, pageSize);
#endif
}

}

int main() {
    InstallTestLocaleData();
    TestPatternFormatAndFields();
    TestGuestPointerSafety();
    return 0;
}
