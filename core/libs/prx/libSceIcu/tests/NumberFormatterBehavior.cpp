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

struct TableNode;
using ResValue = std::variant<std::u16string_view, TableNode>;

struct TableNode {
    std::vector<std::pair<std::string_view, ResValue>> entries;
};

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "ICU NumberFormatter behavior check failed: %s\n", message);
    std::abort();
}

template<typename TAction>
void RequireFaultPreservingErrno(TAction&& action, const char* message) {
    errno = 83;
    bool threw = false;
    try {
        action();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw && errno == 83, message);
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

std::vector<std::uint32_t> BuildLocaleBundle(std::u16string_view decimalSep, std::u16string_view groupSep) {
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
                    {"decimal", decimalSep},
                    {"exponential", std::u16string_view{u"E"}},
                    {"group", groupSep},
                    {"infinity", std::u16string_view{u"∞"}},
                    {"minusSign", std::u16string_view{u"-"}},
                    {"nan", std::u16string_view{u"NaN"}},
                    {"perMille", std::u16string_view{u"‰"}},
                    {"percentSign", std::u16string_view{u"%"}},
                    {"plusSign", std::u16string_view{u"+"}},
                }}},
            }}},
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
    BundleEntry entries[8];
};

void TestFormatDoubleDecimalAndFields() {
    std::int32_t status = ZeroError;
    UNumberFormatter* fmt = unumf_openForSkeletonAndLocale_nid_postfix(u".00", 3, "en_US", &status);
    Require(status <= 0 && fmt != nullptr, "unumf_openForSkeletonAndLocale .00 failed");

    status = ZeroError;
    UFormattedNumber* res = unumf_openResult_nid_postfix(&status);
    Require(status == ZeroError && res != nullptr, "unumf_openResult failed");

    status = ZeroError;
    unumf_formatDouble_nid_postfix(fmt, 1234.5, res, &status);
    Require(status <= 0, "unumf_formatDouble failed");

    char16_t buf[64]{};
    status = ZeroError;
    const std::int32_t len = unumf_resultToString_nid_postfix(res, buf, 64, &status);
    Require(status == ZeroError, "unumf_resultToString failed");
    const std::u16string_view formatted(buf, static_cast<std::size_t>(len));
    Require(formatted == u"1,234.50", "unumf_formatDouble output mismatch");

    status = ZeroError;
    const std::int32_t preflight = unumf_resultToString_nid_postfix(res, nullptr, 0, &status);
    Require(status == BufferOverflow && preflight == len, "unumf_resultToString preflight failed");

    std::u16string exactBuf(static_cast<std::size_t>(len), u'x');
    status = ZeroError;
    const std::int32_t exactLen = unumf_resultToString_nid_postfix(res, exactBuf.data(), len, &status);
    Require(status == StringNotTerminated && exactLen == len && exactBuf == formatted,
            "unumf_resultToString exact cap warning failed");

    std::u16string shortBuf(4, u'x');
    status = ZeroError;
    const std::int32_t shortLen = unumf_resultToString_nid_postfix(res, shortBuf.data(), 4, &status);
    Require(status == BufferOverflow && shortLen == len && shortBuf == u"xxxx",
            "unumf_resultToString overflow must leave buffer unchanged");

    status = ZeroError;
    UFieldPositionIterator* fpos = ufieldpositer_open_nid_postfix(&status);
    Require(status == ZeroError && fpos != nullptr, "ufieldpositer_open failed");
    status = ZeroError;
    unumf_resultGetAllFieldPositions_nid_postfix(res, fpos, &status);
    Require(status == ZeroError, "unumf_resultGetAllFieldPositions failed");
    std::int32_t fieldCount = 0;
    std::int32_t beginIdx = 0;
    std::int32_t endIdx = 0;
    while (ufieldpositer_next_nid_postfix(fpos, &beginIdx, &endIdx) >= 0) {
        Require(beginIdx >= 0 && endIdx >= beginIdx && endIdx <= len, "invalid number field bounds");
        ++fieldCount;
    }
    Require(fieldCount >= 3, "expected integer, grouping/decimal, and fraction fields");
    ufieldpositer_close_nid_postfix(fpos);

    status = ZeroError;
    unumf_formatDecimal_nid_postfix(fmt, "9876543210.125", -1, res, &status);
    Require(status <= 0, "unumf_formatDecimal failed");
    status = ZeroError;
    const std::int32_t decLen = unumf_resultToString_nid_postfix(res, buf, 64, &status);
    Require(status == ZeroError, "unumf_resultToString after formatDecimal failed");
    Require(std::u16string_view(buf, static_cast<std::size_t>(decLen)) == u"9,876,543,210.12",
            "unumf_formatDecimal output mismatch");

    status = ZeroError;
    UNumberFormatter* deFmt = unumf_openForSkeletonAndLocale_nid_postfix(u"percent .0", -1, "de_DE", &status);
    Require(status <= 0 && deFmt != nullptr, "unumf_openForSkeletonAndLocale de_DE failed");
    status = ZeroError;
    unumf_formatDouble_nid_postfix(deFmt, 42.5, res, &status);
    Require(status <= 0, "unumf_formatDouble de_DE failed");
    status = ZeroError;
    const std::int32_t deLen = unumf_resultToString_nid_postfix(res, buf, 64, &status);
    Require(status == ZeroError, "unumf_resultToString de_DE failed");
    Require(std::u16string_view(buf, static_cast<std::size_t>(deLen)) == u"42,5%",
            "unumf_formatDouble de_DE output mismatch");

    status = ZeroError;
    UNumberFormatter* invalidSkel = unumf_openForSkeletonAndLocale_nid_postfix(u"not-a-valid-token", -1, "en_US", &status);
    Require(status > 0 && invalidSkel == nullptr, "invalid skeleton should fail");

    status = ZeroError;
    unumf_formatDecimal_nid_postfix(fmt, "not_a_number", 12, res, &status);
    Require(status > 0, "invalid decimal string should fail");

    unumf_close_nid_postfix(deFmt);
    unumf_close_nid_postfix(fmt);
    unumf_closeResult_nid_postfix(res);

    RequireFaultPreservingErrno([&] { unumf_close_nid_postfix(fmt); }, "double unumf_close must fault");
    RequireFaultPreservingErrno([&] { unumf_closeResult_nid_postfix(res); }, "double unumf_closeResult must fault");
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
    auto* badStr = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    auto* badU16 = reinterpret_cast<const char16_t*>(std::uintptr_t{0x10});

    std::int32_t status = ZeroError;
    UNumberFormatter* fmt = unumf_openForSkeletonAndLocale_nid_postfix(u".00", 3, "en_US", &status);
    UFormattedNumber* res = unumf_openResult_nid_postfix(&status);
    Require(status <= 0 && fmt != nullptr && res != nullptr, "setup for guest pointer test failed");

    unumf_formatDouble_nid_postfix(fmt, 12.34, res, &status);
    Require(status <= 0, "formatDouble setup failed");

    RequireFaultPreservingErrno([&] { unumf_openForSkeletonAndLocale_nid_postfix(badU16, 3, "en_US", &status); },
                                "bad skeleton pointer");
    RequireFaultPreservingErrno([&] { unumf_openForSkeletonAndLocale_nid_postfix(u".00", 3, badStr, &status); },
                                "bad locale pointer");
    RequireFaultPreservingErrno([&] { unumf_formatDecimal_nid_postfix(fmt, badStr, 4, res, &status); },
                                "bad decimal pointer");
    RequireFaultPreservingErrno([&] { unumf_resultToString_nid_postfix(res, roU16, 16, &status); },
                                "ro result buffer");
    RequireFaultPreservingErrno([&] { unumf_resultToString_nid_postfix(res, nullptr, 0, roStatus); },
                                "ro status pointer");

    status = ZeroError;
    unumf_formatDecimal_nid_postfix(fmt, "12.34", -2, res, &status);
    Require(status == IllegalArgument, "invalid decimal length should set IllegalArgument");

    unumf_close_nid_postfix(fmt);
    unumf_closeResult_nid_postfix(res);
#ifdef _WIN32
    VirtualFree(roPage, 0, MEM_RELEASE);
#else
    munmap(roPage, pageSize);
#endif
}

}

int main() {
    static const auto enBundle = BuildLocaleBundle(u".", u",");
    static const auto deBundle = BuildLocaleBundle(u",", u".");
    static const auto currBundle = BuildBundleFromTable(TableNode{{
        {"currencySpacing", TableNode{{
            {"beforeCurrency", TableNode{{
                {"currencyMatch", std::u16string_view{u"[:letter:]"}},
            }}},
        }}},
    }});
    static const DataPackage package{
        {sizeof(DataHeader), 0xda, 0x27,
         {sizeof(UDataInfo), 0, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, U_SIZEOF_UCHAR, 0,
          {'T', 'o', 'C', 'P'}, {1, 0, 0, 0}, {}}},
        8,
        0,
        {
            {U_ICUDATA_NAME "/curr/de.res", currBundle.data()},
            {U_ICUDATA_NAME "/curr/en.res", currBundle.data()},
            {U_ICUDATA_NAME "/curr/en_US.res", currBundle.data()},
            {U_ICUDATA_NAME "/curr/root.res", currBundle.data()},
            {U_ICUDATA_NAME "/de.res", deBundle.data()},
            {U_ICUDATA_NAME "/en.res", enBundle.data()},
            {U_ICUDATA_NAME "/en_US.res", enBundle.data()},
            {U_ICUDATA_NAME "/root.res", enBundle.data()},
        }};

    std::int32_t dataStatus = ZeroError;
    udata_setCommonData_nid_postfix(&package, &dataStatus);
    Require(dataStatus == ZeroError, "udata_setCommonData failed");

    TestFormatDoubleDecimalAndFields();
    TestGuestPointerSafety();
    return 0;
}
