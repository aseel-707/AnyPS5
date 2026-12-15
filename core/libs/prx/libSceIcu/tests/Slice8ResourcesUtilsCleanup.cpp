#include "prx/libSceIcu/Identified.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/udata.h"
#include "unicode/ures.h"
#include "uprops.h"
#include "uresdata.h"
#include "uresimp.h"
#include "uset_imp.h"
#include "prx/libSceIcu/ResourceBundleRegistry.hpp"

#undef ures_open
#undef ures_close
#undef ures_getByKey
#undef ures_getStringByKey

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("icu slice 8: " + message);
}

bool Throws(const std::function<void()>& body) {
    try {
        body();
        return false;
    } catch (const std::exception&) {
        return true;
    }
}

bool ThrowsGuestFault(const std::function<void()>& body) {
    try {
        body();
        return false;
    } catch (const std::exception& error) {
        return std::string_view(error.what()).find("called with an input the console module faults on") !=
            std::string_view::npos;
    }
}

bool PointerInRange(const void* ptr, const void* start, std::size_t bytes) {
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto begin = reinterpret_cast<std::uintptr_t>(start);
    return addr >= begin && addr <= begin + bytes;
}

constexpr std::size_t HeaderSize = 32;
constexpr std::uint32_t TypeString = 0;
constexpr std::uint32_t TypeBinary = 1;
constexpr std::uint32_t TypeTable = 2;
constexpr std::uint32_t TypeAlias = 3;
constexpr std::uint32_t TypeTable32 = 4;
constexpr std::uint32_t TypeArray = 8;
constexpr std::uint32_t TypeIntVector = 14;
constexpr std::uint32_t TypeShift = 28;

void Put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void Put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void PutHeader(std::vector<std::uint8_t>& bytes, std::size_t offset, std::string_view format) {
    Put16(bytes, offset, static_cast<std::uint16_t>(HeaderSize));
    bytes[offset + 2] = 0xda;
    bytes[offset + 3] = 0x27;
    Put16(bytes, offset + 4, 20);
    bytes[offset + 8] = U_IS_BIG_ENDIAN;
    bytes[offset + 9] = U_CHARSET_FAMILY;
    bytes[offset + 10] = U_SIZEOF_UCHAR;
    std::memcpy(bytes.data() + offset + 12, format.data(), 4);
    bytes[offset + 16] = 1;
}

std::size_t Align4(std::size_t value) {
    return (value + 3u) & ~std::size_t{3u};
}

std::size_t PutKey(std::vector<std::uint8_t>& bytes, std::size_t root, std::size_t& cursor, std::string_view key) {
    const auto offset = cursor - root;
    std::memcpy(bytes.data() + cursor, key.data(), key.size());
    bytes[cursor + key.size()] = 0;
    cursor += key.size() + 1;
    return offset;
}

std::uint32_t PutStringResource(
    std::vector<std::uint8_t>& bytes, std::size_t root, std::size_t& cursor, std::string_view text, std::uint32_t type) {
    cursor = Align4(cursor);
    const std::size_t start = cursor;
    Put32(bytes, cursor, static_cast<std::uint32_t>(text.size()));
    cursor += 4;
    for (const char ch : text) {
        Put16(bytes, cursor, static_cast<std::uint16_t>(static_cast<unsigned char>(ch)));
        cursor += 2;
    }
    Put16(bytes, cursor, 0);
    cursor += 2;
    cursor = Align4(cursor);
    return (type << TypeShift) | static_cast<std::uint32_t>((start - root) / 4);
}

std::vector<std::uint8_t> BuildRichResB() {
    std::vector<std::uint8_t> bytes(1024, 0);
    PutHeader(bytes, 0, "ResB");
    bytes[17] = 1;
    const std::size_t root = HeaderSize;
    constexpr std::uint32_t indexCount = 5;
    std::size_t cursor = root + 4 + indexCount * 4;

    const auto kAlias = PutKey(bytes, root, cursor, "al");
    const auto kArr = PutKey(bytes, root, cursor, "arr");
    const auto kBin = PutKey(bytes, root, cursor, "bin");
    const auto kIvec = PutKey(bytes, root, cursor, "ivec");
    const auto kStr = PutKey(bytes, root, cursor, "str");
    cursor = Align4(cursor);
    const std::uint32_t keysTop = static_cast<std::uint32_t>((cursor - root) / 4);

    const std::uint32_t rAlias = PutStringResource(bytes, root, cursor, "/target/path", TypeAlias);
    const std::uint32_t rA0 = PutStringResource(bytes, root, cursor, "a0", TypeString);
    const std::uint32_t rA1 = PutStringResource(bytes, root, cursor, "a1", TypeString);
    const std::uint32_t rStr = PutStringResource(bytes, root, cursor, "world", TypeString);

    cursor = Align4(cursor);
    const std::size_t arrStart = cursor;
    Put32(bytes, cursor, 2);
    Put32(bytes, cursor + 4, rA0);
    Put32(bytes, cursor + 8, rA1);
    cursor += 12;
    const std::uint32_t rArr = (TypeArray << TypeShift) | static_cast<std::uint32_t>((arrStart - root) / 4);

    cursor = Align4(cursor);
    const std::size_t binStart = cursor;
    Put32(bytes, cursor, 4);
    bytes[cursor + 4] = 0xDE;
    bytes[cursor + 5] = 0xAD;
    bytes[cursor + 6] = 0xBE;
    bytes[cursor + 7] = 0xEF;
    cursor += 8;
    const std::uint32_t rBin = (TypeBinary << TypeShift) | static_cast<std::uint32_t>((binStart - root) / 4);

    cursor = Align4(cursor);
    const std::size_t ivecStart = cursor;
    Put32(bytes, cursor, 3);
    Put32(bytes, cursor + 4, 10u);
    Put32(bytes, cursor + 8, static_cast<std::uint32_t>(-20));
    Put32(bytes, cursor + 12, 30u);
    cursor += 16;
    const std::uint32_t rIvec = (TypeIntVector << TypeShift) | static_cast<std::uint32_t>((ivecStart - root) / 4);

    cursor = Align4(cursor);
    const std::size_t tableStart = cursor;
    Put16(bytes, cursor, 5);
    Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kAlias));
    Put16(bytes, cursor + 4, static_cast<std::uint16_t>(kArr));
    Put16(bytes, cursor + 6, static_cast<std::uint16_t>(kBin));
    Put16(bytes, cursor + 8, static_cast<std::uint16_t>(kIvec));
    Put16(bytes, cursor + 10, static_cast<std::uint16_t>(kStr));
    cursor += 12;
    Put32(bytes, cursor, rAlias);
    Put32(bytes, cursor + 4, rArr);
    Put32(bytes, cursor + 8, rBin);
    Put32(bytes, cursor + 12, rIvec);
    Put32(bytes, cursor + 16, rStr);
    cursor += 20;
    cursor = Align4(cursor);

    const std::uint32_t bundleTop = static_cast<std::uint32_t>((cursor - root) / 4);
    Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    Put32(bytes, root + 4, indexCount);
    Put32(bytes, root + 8, keysTop);
    Put32(bytes, root + 12, bundleTop);
    Put32(bytes, root + 16, bundleTop);
    Put32(bytes, root + 20, 5);
    bytes.resize(cursor);
    return bytes;
}

std::vector<std::uint8_t> BuildLocaleResB(bool isRoot) {
    std::vector<std::uint8_t> bytes(1024, 0);
    PutHeader(bytes, 0, "ResB");
    const std::size_t root = HeaderSize;
    std::size_t cursor = root + 4;

    if (isRoot) {
        const auto kVersion = PutKey(bytes, root, cursor, "Version");
        const auto kFallback = PutKey(bytes, root, cursor, "fallbackOnly");
        const auto kItems = PutKey(bytes, root, cursor, "items");
        cursor = Align4(cursor);

        const std::uint32_t rVersion = PutStringResource(bytes, root, cursor, "1.2.3.4", TypeString);
        const std::uint32_t rFallback = PutStringResource(bytes, root, cursor, "FromRoot", TypeString);
        const std::uint32_t rFirst = PutStringResource(bytes, root, cursor, "first", TypeString);
        const std::uint32_t rSecond = PutStringResource(bytes, root, cursor, "second", TypeString);

        cursor = Align4(cursor);
        const std::size_t arrStart = cursor;
        Put32(bytes, cursor, 2);
        Put32(bytes, cursor + 4, rFirst);
        Put32(bytes, cursor + 8, rSecond);
        cursor += 12;
        const std::uint32_t rItems = (TypeArray << TypeShift) | static_cast<std::uint32_t>((arrStart - root) / 4);

        cursor = Align4(cursor);
        const std::size_t tableStart = cursor;
        Put16(bytes, cursor, 3);
        Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kVersion));
        Put16(bytes, cursor + 4, static_cast<std::uint16_t>(kFallback));
        Put16(bytes, cursor + 6, static_cast<std::uint16_t>(kItems));
        cursor += 8;
        Put32(bytes, cursor, rVersion);
        Put32(bytes, cursor + 4, rFallback);
        Put32(bytes, cursor + 8, rItems);
        cursor += 12;
        Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    } else {
        const auto kVersion = PutKey(bytes, root, cursor, "Version");
        const auto kGreeting = PutKey(bytes, root, cursor, "greeting");
        const auto kItems = PutKey(bytes, root, cursor, "items");
        const auto kNested = PutKey(bytes, root, cursor, "nested");
        const auto kSubitems = PutKey(bytes, root, cursor, "subitems");
        cursor = Align4(cursor);

        const std::uint32_t rVersion = PutStringResource(bytes, root, cursor, "2.5.0.0", TypeString);
        const std::uint32_t rGreeting = PutStringResource(bytes, root, cursor, "Hello", TypeString);
        const std::uint32_t rFirst = PutStringResource(bytes, root, cursor, "one", TypeString);
        const std::uint32_t rSecond = PutStringResource(bytes, root, cursor, "two", TypeString);
        const std::uint32_t rThird = PutStringResource(bytes, root, cursor, "three", TypeString);

        cursor = Align4(cursor);
        const std::size_t arrStart = cursor;
        Put32(bytes, cursor, 2);
        Put32(bytes, cursor + 4, rFirst);
        Put32(bytes, cursor + 8, rSecond);
        cursor += 12;
        const std::uint32_t rItems = (TypeArray << TypeShift) | static_cast<std::uint32_t>((arrStart - root) / 4);

        cursor = Align4(cursor);
        const std::size_t subArrStart = cursor;
        Put32(bytes, cursor, 3);
        Put32(bytes, cursor + 4, rFirst);
        Put32(bytes, cursor + 8, rSecond);
        Put32(bytes, cursor + 12, rThird);
        cursor += 16;
        const std::uint32_t rSubitems = (TypeArray << TypeShift) | static_cast<std::uint32_t>((subArrStart - root) / 4);

        cursor = Align4(cursor);
        const std::size_t nestedStart = cursor;
        Put16(bytes, cursor, 1);
        Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kSubitems));
        cursor += 4;
        Put32(bytes, cursor, rSubitems);
        cursor += 4;
        const std::uint32_t rNested = (TypeTable << TypeShift) | static_cast<std::uint32_t>((nestedStart - root) / 4);

        cursor = Align4(cursor);
        const std::size_t tableStart = cursor;
        Put16(bytes, cursor, 4);
        Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kVersion));
        Put16(bytes, cursor + 4, static_cast<std::uint16_t>(kGreeting));
        Put16(bytes, cursor + 6, static_cast<std::uint16_t>(kItems));
        Put16(bytes, cursor + 8, static_cast<std::uint16_t>(kNested));
        Put16(bytes, cursor + 10, 0);
        cursor += 12;
        Put32(bytes, cursor, rVersion);
        Put32(bytes, cursor + 4, rGreeting);
        Put32(bytes, cursor + 8, rItems);
        Put32(bytes, cursor + 12, rNested);
        cursor += 16;
        Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    }

    bytes.resize(Align4(cursor));
    return bytes;
}

std::vector<std::uint8_t> BuildAliasResB(std::string_view aliasTarget) {
    std::vector<std::uint8_t> bytes(512u + aliasTarget.size() * 2u, 0);
    PutHeader(bytes, 0, "ResB");
    const std::size_t root = HeaderSize;
    std::size_t cursor = root + 4;
    const auto kAlias = PutKey(bytes, root, cursor, "%%ALIAS");
    cursor = Align4(cursor);
    const std::uint32_t rAlias = PutStringResource(bytes, root, cursor, aliasTarget, TypeString);
    cursor = Align4(cursor);
    const std::size_t tableStart = cursor;
    Put16(bytes, cursor, 1);
    Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kAlias));
    cursor += 4;
    Put32(bytes, cursor, rAlias);
    cursor += 4;
    Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    bytes.resize(Align4(cursor));
    return bytes;
}

std::vector<std::uint8_t> BuildParentResB(std::string_view parentTarget) {
    std::vector<std::uint8_t> bytes(512u + parentTarget.size() * 2u, 0);
    PutHeader(bytes, 0, "ResB");
    const std::size_t root = HeaderSize;
    std::size_t cursor = root + 4;
    const auto kParent = PutKey(bytes, root, cursor, "%%Parent");
    const auto kChild = PutKey(bytes, root, cursor, "child");
    cursor = Align4(cursor);
    const std::uint32_t rParent = PutStringResource(bytes, root, cursor, parentTarget, TypeString);
    const std::uint32_t rChild = PutStringResource(bytes, root, cursor, "childval", TypeString);
    cursor = Align4(cursor);
    const std::size_t tableStart = cursor;
    Put16(bytes, cursor, 2);
    Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kParent));
    Put16(bytes, cursor + 4, static_cast<std::uint16_t>(kChild));
    Put16(bytes, cursor + 6, 0);
    cursor += 8;
    Put32(bytes, cursor, rParent);
    Put32(bytes, cursor + 4, rChild);
    cursor += 8;
    Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    bytes.resize(Align4(cursor));
    return bytes;
}

std::vector<std::uint8_t> BuildResourceAliasResB(std::string_view keyName, std::string_view aliasTarget, bool nestedInArray = false) {
    std::vector<std::uint8_t> bytes(512u + keyName.size() + aliasTarget.size() * 2u, 0);
    PutHeader(bytes, 0, "ResB");
    const std::size_t root = HeaderSize;
    std::size_t cursor = root + 4;
    const auto kEntry = PutKey(bytes, root, cursor, keyName);
    cursor = Align4(cursor);
    const std::uint32_t rAlias = PutStringResource(bytes, root, cursor, aliasTarget, TypeAlias);
    std::uint32_t rEntry = rAlias;
    if (nestedInArray) {
        cursor = Align4(cursor);
        const std::size_t arrStart = cursor;
        Put32(bytes, cursor, 1);
        Put32(bytes, cursor + 4, rAlias);
        cursor += 8;
        rEntry = (TypeArray << TypeShift) | static_cast<std::uint32_t>((arrStart - root) / 4);
    }
    cursor = Align4(cursor);
    const std::size_t tableStart = cursor;
    Put16(bytes, cursor, 1);
    Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kEntry));
    cursor += 4;
    Put32(bytes, cursor, rEntry);
    cursor += 4;
    Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
    bytes.resize(Align4(cursor));
    return bytes;
}

std::vector<std::uint8_t> BuildCustomCommonPackage(
    const std::string& packageName,
    const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& rawItems) {
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> items;
    items.reserve(rawItems.size());
    for (const auto& [name, data] : rawItems) {
        items.emplace_back(packageName + "/" + name, data);
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });

    const std::size_t toc = HeaderSize;
    std::size_t namesSize = 0;
    std::size_t payloadsSize = 0;
    for (const auto& [fullName, data] : items) {
        namesSize += fullName.size() + 1u;
        payloadsSize += ((data.size() + 15u) & ~std::size_t{15u});
    }
    const std::size_t namesStart = toc + 4u + items.size() * 8u;
    std::vector<std::uint8_t> pkg(namesStart + namesSize + 32u + payloadsSize, 0);
    PutHeader(pkg, 0, "CmnD");
    Put32(pkg, toc, static_cast<std::uint32_t>(items.size()));

    std::vector<std::size_t> nameOffsets;
    nameOffsets.reserve(items.size());
    std::size_t nameCursor = namesStart;
    for (const auto& [fullName, _] : items) {
        nameOffsets.push_back(nameCursor - toc);
        std::memcpy(pkg.data() + nameCursor, fullName.data(), fullName.size() + 1u);
        nameCursor += fullName.size() + 1u;
    }

    std::size_t dataCursor = (nameCursor + 15u) & ~std::size_t{15u};
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& data = items[i].second;
        Put32(pkg, toc + 4u + i * 8u, static_cast<std::uint32_t>(nameOffsets[i]));
        Put32(pkg, toc + 8u + i * 8u, static_cast<std::uint32_t>(dataCursor - toc));
        std::memcpy(pkg.data() + dataCursor, data.data(), data.size());
        dataCursor = (dataCursor + data.size() + 15u) & ~std::size_t{15u};
    }

    pkg.resize(dataCursor);
    return pkg;
}

std::vector<std::uint8_t> BuildCommonPackage(
    const std::string& packageName = "slice8pkg", const std::string& treeName = {}) {
    const std::string prefix = treeName.empty() ? packageName : (packageName + "/" + treeName);
    const std::string nameEn = prefix + "/en.res";
    const std::string nameRoot = prefix + "/root.res";
    const auto enData = BuildLocaleResB(false);
    const auto rootData = BuildLocaleResB(true);

    std::vector<std::uint8_t> pkg(4096, 0);
    PutHeader(pkg, 0, "CmnD");
    const std::size_t toc = HeaderSize;
    Put32(pkg, toc, 2);
    const std::size_t namesStart = toc + 4 + 2 * 8;
    const std::size_t nameEnOff = namesStart - toc;
    std::memcpy(pkg.data() + namesStart, nameEn.data(), nameEn.size() + 1);
    const std::size_t nameRootPos = namesStart + nameEn.size() + 1;
    const std::size_t nameRootOff = nameRootPos - toc;
    std::memcpy(pkg.data() + nameRootPos, nameRoot.data(), nameRoot.size() + 1);

    const std::size_t enPos = ((nameRootPos + nameRoot.size() + 1) + 15u) & ~std::size_t{15u};
    std::memcpy(pkg.data() + enPos, enData.data(), enData.size());
    const std::size_t rootPos = ((enPos + enData.size()) + 15u) & ~std::size_t{15u};
    std::memcpy(pkg.data() + rootPos, rootData.data(), rootData.size());

    Put32(pkg, toc + 4, static_cast<std::uint32_t>(nameEnOff));
    Put32(pkg, toc + 8, static_cast<std::uint32_t>(enPos - toc));
    Put32(pkg, toc + 12, static_cast<std::uint32_t>(nameRootOff));
    Put32(pkg, toc + 16, static_cast<std::uint32_t>(rootPos - toc));

    pkg.resize(rootPos + rootData.size());
    return pkg;
}

std::string Utf16ToAscii(const char16_t* text, std::int32_t len) {
    std::string out;
    for (std::int32_t i = 0; i < len; ++i) out.push_back(static_cast<char>(text[i] & 0xFFu));
    return out;
}

void TestResDataExports() {
    auto resBytes = BuildRichResB();
    UDataInfo info{};
    std::memcpy(&info, resBytes.data() + 4, sizeof(info));

    ResourceData resData{};
    std::int32_t status = 0;
    res_read_nid_postfix(
        &resData,
        &info,
        resBytes.data() + HeaderSize,
        static_cast<std::int32_t>(resBytes.size() - HeaderSize),
        &status);
    Require(status == 0, "res_read failed");

    const std::uint32_t rootRes = resData.rootRes;
    Require(res_getResource_nid_postfix(&resData, "str") != RES_BOGUS, "res_getResource str");
    Require(res_getResource_nid_postfix(&resData, "missing") == RES_BOGUS, "res_getResource missing");
    Require(res_getResource_nid_postfix(&resData, nullptr) == RES_BOGUS, "res_getResource null key");

    std::int32_t strLen = -1;
    const char16_t* strPtr = res_getStringNoTrace_nid_postfix(&resData, res_getResource_nid_postfix(&resData, "str"), &strLen);
    Require(strPtr != nullptr && strLen == 5 && Utf16ToAscii(strPtr, strLen) == "world", "res_getStringNoTrace");

    const std::uint32_t arrRes = res_getResource_nid_postfix(&resData, "arr");
    Require(res_countArrayItems_nid_postfix(&resData, arrRes) == 2, "res_countArrayItems");
    const std::uint32_t item0 = res_getArrayItem_nid_postfix(&resData, arrRes, 0);
    const std::uint32_t item1 = res_getArrayItem_nid_postfix(&resData, arrRes, 1);
    Require(res_getArrayItem_nid_postfix(&resData, arrRes, 2) == RES_BOGUS, "res_getArrayItem oob");
    std::int32_t itemLen = 0;
    const char16_t* item0Str = res_getStringNoTrace_nid_postfix(&resData, item0, &itemLen);
    Require(item0Str != nullptr && Utf16ToAscii(item0Str, itemLen) == "a0", "res_getArrayItem[0]");
    const char16_t* item1Str = res_getStringNoTrace_nid_postfix(&resData, item1, &itemLen);
    Require(item1Str != nullptr && Utf16ToAscii(item1Str, itemLen) == "a1", "res_getArrayItem[1]");

    const char* outKey = nullptr;
    const std::uint32_t byIndex = res_getTableItemByIndex_nid_postfix(&resData, rootRes, 4, &outKey);
    Require(byIndex != RES_BOGUS && outKey != nullptr && std::string_view(outKey) == "str", "res_getTableItemByIndex");

    const char* matchedKey = nullptr;
    const std::uint32_t byKey = res_getTableItemByKey_nid_postfix(&resData, rootRes, nullptr, &matchedKey);
    Require(byKey == RES_BOGUS, "res_getTableItemByKey null key");
    const char* lookupKey = "bin";
    std::int32_t idx = -1;
    const std::uint32_t binRes = res_getTableItemByKey_nid_postfix(&resData, rootRes, &idx, &lookupKey);
    Require(binRes != RES_BOGUS && idx == 2, "res_getTableItemByKey bin");
    const char* nullIdxKey = "str";
    const std::uint32_t nullIdxRes = res_getTableItemByKey_nid_postfix(&resData, rootRes, nullptr, &nullIdxKey);
    Require(nullIdxRes != RES_BOGUS && nullIdxKey != nullptr && std::string_view(nullIdxKey) == "str",
        "res_getTableItemByKey with null indexS");

    std::int32_t binLen = 0;
    const std::uint8_t* binPtr = res_getBinaryNoTrace_nid_postfix(&resData, binRes, &binLen);
    Require(binPtr != nullptr && binLen == 4 && binPtr[0] == 0xDE && binPtr[3] == 0xEF, "res_getBinaryNoTrace");

    const std::uint32_t ivecRes = res_getResource_nid_postfix(&resData, "ivec");
    std::int32_t ivecLen = 0;
    const std::int32_t* ivecPtr = res_getIntVectorNoTrace_nid_postfix(&resData, ivecRes, &ivecLen);
    Require(ivecPtr != nullptr && ivecLen == 3 && ivecPtr[0] == 10 && ivecPtr[1] == -20 && ivecPtr[2] == 30, "res_getIntVectorNoTrace");

    const std::uint32_t aliasRes = res_getResource_nid_postfix(&resData, "al");
    std::int32_t aliasLen = 0;
    const char16_t* aliasPtr = res_getAlias_nid_postfix(&resData, aliasRes, &aliasLen);
    Require(aliasPtr != nullptr && aliasLen == 12 && Utf16ToAscii(aliasPtr, aliasLen) == "/target/path", "res_getAlias");

    const char* preservedKey = "keep-me";
    const std::uint32_t badIndex = res_getTableItemByIndex_nid_postfix(&resData, rootRes, -1, &preservedKey);
    Require(badIndex == RES_BOGUS && std::string_view(preservedKey) == "keep-me", "res_getTableItemByIndex preserves key on failure");

    ResourceData clearedData = resData;
    std::int32_t failedStatus = 1;
    res_read_nid_postfix(&clearedData, &info, resBytes.data() + HeaderSize,
        static_cast<std::int32_t>(resBytes.size() - HeaderSize), &failedStatus);
    Require(failedStatus == 1 && clearedData.pRoot == nullptr, "res_read clears ResourceData on incoming error");

    status = 0;
    Require(Throws([&] { res_read_nid_postfix(&clearedData, &info, nullptr, 0, &status); }), "res_read null inBytes faults");
    ResourceData forgedData = resData;
    forgedData.pRoot = reinterpret_cast<const std::int32_t*>(static_cast<std::uintptr_t>(0x1000));
    Require(Throws([&] { static_cast<void>(res_getResource_nid_postfix(&forgedData, "str")); }), "res_getResource rejects unvalidated ResourceData");
    Require(Throws([&] { static_cast<void>(res_getArrayItem_nid_postfix(&resData, (TypeArray << TypeShift) | 0x00ffffffu, 0)); }), "res_getArrayItem rejects out-of-bounds offset");
    Require(Throws([&] { static_cast<void>(res_getStringNoTrace_nid_postfix(&resData, (6u << TypeShift) | 0x0000ffffu, nullptr)); }), "res_getStringNoTrace rejects out-of-bounds StringV2");

    auto pooledBytes = BuildRichResB();
    UDataInfo pooledInfo{};
    std::memcpy(&pooledInfo, pooledBytes.data() + 4, sizeof(pooledInfo));
    pooledInfo.formatVersion[0] = 2;
    pooledInfo.formatVersion[1] = 0;
    Put32(pooledBytes, HeaderSize + 4, 8u);
    Put32(pooledBytes, HeaderSize + 4 + URES_INDEX_ATTRIBUTES * 4, URES_ATT_USES_POOL_BUNDLE);
    ResourceData pooledRes{};
    std::int32_t pooledStatus = 0;
    res_read_nid_postfix(&pooledRes, &pooledInfo, pooledBytes.data() + HeaderSize,
        static_cast<std::int32_t>(pooledBytes.size() - HeaderSize), &pooledStatus);
    Require(pooledStatus == static_cast<std::int32_t>(U_UNSUPPORTED_ERROR) && pooledRes.pRoot == nullptr,
        "res_read rejects pooled bundle");

    auto v10Bytes = BuildLocaleResB(true);
    UDataInfo v10Info{};
    std::memcpy(&v10Info, v10Bytes.data() + 4, sizeof(v10Info));
    ResourceData v10Res{};
    std::int32_t v10Status = 0;
    res_read_nid_postfix(&v10Res, &v10Info, v10Bytes.data() + HeaderSize, -1, &v10Status);
    Require(v10Status == static_cast<std::int32_t>(U_UNSUPPORTED_ERROR) && v10Res.pRoot == nullptr,
        "res_read rejects ResB 1.0 unknown length");

    auto badKeyBytes = BuildRichResB();
    const std::uint32_t badRoot = *reinterpret_cast<const std::uint32_t*>(badKeyBytes.data() + HeaderSize);
    const std::size_t tableOff = HeaderSize + static_cast<std::size_t>(badRoot & 0x0fffffffu) * 4u;
    Put16(badKeyBytes, tableOff + 2u, 0xFFFEu);
    ResourceData badKeyRes{};
    std::int32_t badKeyStatus = 0;
    res_read_nid_postfix(&badKeyRes, &info, badKeyBytes.data() + HeaderSize,
        static_cast<std::int32_t>(badKeyBytes.size() - HeaderSize), &badKeyStatus);
    Require(badKeyStatus == 0, "res_read badKeyBytes");
    Require(res_countArrayItems_nid_postfix(&badKeyRes, badRoot) == 5,
        "res_countArrayItems skips key scan");
    const char* validKeyAt4 = nullptr;
    Require(res_getTableItemByIndex_nid_postfix(&badKeyRes, badRoot, 4, &validKeyAt4) != RES_BOGUS &&
            validKeyAt4 != nullptr && std::string_view(validKeyAt4) == "str",
        "res_getTableItemByIndex validates only selected key");
    Require(Throws([&] { static_cast<void>(res_getTableItemByIndex_nid_postfix(&badKeyRes, badRoot, 0, &validKeyAt4)); }),
        "res_getTableItemByIndex rejects corrupted selected key");
    Require(Throws([&] { static_cast<void>(res_getResource_nid_postfix(&badKeyRes, "al")); }),
        "res_getResource rejects corrupted key visited during binary search");

    auto bad16Bytes = BuildRichResB();
    UDataInfo bad16Info{};
    std::memcpy(&bad16Info, bad16Bytes.data() + 4, sizeof(bad16Info));
    bad16Info.formatVersion[0] = 2;
    bad16Info.formatVersion[1] = 0;
    Put32(bad16Bytes, HeaderSize + 4, 8u);
    Put32(bad16Bytes, HeaderSize + 4 + URES_INDEX_KEYS_TOP * 4, 0x10000u);
    Put32(bad16Bytes, HeaderSize + 4 + URES_INDEX_16BIT_TOP * 4, 0x10010u);
    ResourceData bad16Res{};
    std::int32_t bad16Status = 0;
    res_read_nid_postfix(&bad16Res, &bad16Info, bad16Bytes.data() + HeaderSize,
        static_cast<std::int32_t>(bad16Bytes.size() - HeaderSize), &bad16Status);
    Require(bad16Status == static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR) && bad16Res.pRoot == nullptr,
        "res_read rejects derived p16BitUnits outside bundle");

    auto zero16Bytes = BuildRichResB();
    UDataInfo zero16Info{};
    std::memcpy(&zero16Info, zero16Bytes.data() + 4, sizeof(zero16Info));
    zero16Info.formatVersion[0] = 2;
    zero16Info.formatVersion[1] = 0;
    const std::uint32_t keysTopWords = static_cast<std::uint32_t>((zero16Bytes.size() - HeaderSize) / 4u);
    Put32(zero16Bytes, HeaderSize + 4, 8u);
    Put32(zero16Bytes, HeaderSize + 4 + URES_INDEX_KEYS_TOP * 4, keysTopWords);
    Put32(zero16Bytes, HeaderSize + 4 + URES_INDEX_16BIT_TOP * 4, keysTopWords + 1u);
    Put32(zero16Bytes, HeaderSize + 4 + URES_INDEX_BUNDLE_TOP * 4, keysTopWords + 1u);
    zero16Bytes.push_back(100u);
    zero16Bytes.push_back(0u);
    zero16Bytes.push_back(0u);
    zero16Bytes.push_back(0u);
    ResourceData zero16Res{};
    std::int32_t zero16Status = 0;
    res_read_nid_postfix(&zero16Res, &zero16Info, zero16Bytes.data() + HeaderSize,
        static_cast<std::int32_t>(zero16Bytes.size() - HeaderSize), &zero16Status);
    Require(zero16Status == 0, "res_read zero16Bytes");
    Require(Throws([&] { static_cast<void>(res_countArrayItems_nid_postfix(&zero16Res, 5u << TypeShift)); }),
        "URES_TABLE16 offset 0 is validated");
    Require(Throws([&] { static_cast<void>(res_countArrayItems_nid_postfix(&zero16Res, 9u << TypeShift)); }),
        "URES_ARRAY16 offset 0 is validated");

    ResourceData truncatedRootRes{};
    std::int32_t truncatedRootStatus = 0;
    const auto truncatedBytes = BuildRichResB();
    UDataInfo truncatedInfo{};
    std::memcpy(&truncatedInfo, truncatedBytes.data() + 4, sizeof(truncatedInfo));
    truncatedInfo.formatVersion[0] = 1;
    truncatedInfo.formatVersion[1] = 0;
    res_read_nid_postfix(
        &truncatedRootRes,
        &truncatedInfo,
        truncatedBytes.data() + HeaderSize,
        8,
        &truncatedRootStatus);
    Require(truncatedRootStatus == static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR) && truncatedRootRes.pRoot == nullptr,
        "res_read rejects truncated root table before publishing success");

    std::vector<std::uint8_t> table32Bytes(512, 0);
    PutHeader(table32Bytes, 0, "ResB");
    table32Bytes[17] = 1;
    const std::size_t t32Root = HeaderSize;
    constexpr std::uint32_t t32IndexCount = 5;
    std::size_t t32Cursor = t32Root + 4 + t32IndexCount * 4;
    const auto kT32Ok = PutKey(table32Bytes, t32Root, t32Cursor, "ok");
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('X');
    const std::size_t kT32Unterminated = t32Cursor - t32Root;
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('b');
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('a');
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('d');
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('!');
    const std::uint32_t t32KeysTop = static_cast<std::uint32_t>((t32Cursor - t32Root) / 4);
    const std::size_t kT32PastRegion = t32Cursor - t32Root;
    table32Bytes[t32Cursor++] = 0;
    table32Bytes[t32Cursor++] = static_cast<std::uint8_t>('z');
    table32Bytes[t32Cursor++] = 0;
    table32Bytes[t32Cursor++] = 0;
    const std::uint32_t rT32V0 = PutStringResource(table32Bytes, t32Root, t32Cursor, "v0", TypeString);
    const std::uint32_t rT32V1 = PutStringResource(table32Bytes, t32Root, t32Cursor, "v1", TypeString);
    const std::uint32_t rT32V2 = PutStringResource(table32Bytes, t32Root, t32Cursor, "v2", TypeString);
    t32Cursor = Align4(t32Cursor);
    const std::size_t t32TableStart = t32Cursor;
    Put32(table32Bytes, t32Cursor, 3);
    Put32(table32Bytes, t32Cursor + 4, static_cast<std::uint32_t>(kT32Unterminated));
    Put32(table32Bytes, t32Cursor + 8, static_cast<std::uint32_t>(kT32Ok));
    Put32(table32Bytes, t32Cursor + 12, static_cast<std::uint32_t>(kT32PastRegion + 1u));
    Put32(table32Bytes, t32Cursor + 16, rT32V0);
    Put32(table32Bytes, t32Cursor + 20, rT32V1);
    Put32(table32Bytes, t32Cursor + 24, rT32V2);
    t32Cursor += 28;
    const std::uint32_t t32BundleTop = static_cast<std::uint32_t>((t32Cursor - t32Root) / 4);
    const std::uint32_t t32RootRes =
        (TypeTable32 << TypeShift) | static_cast<std::uint32_t>((t32TableStart - t32Root) / 4);
    Put32(table32Bytes, t32Root, t32RootRes);
    Put32(table32Bytes, t32Root + 4, t32IndexCount);
    Put32(table32Bytes, t32Root + 8, t32KeysTop);
    Put32(table32Bytes, t32Root + 12, t32BundleTop);
    Put32(table32Bytes, t32Root + 16, t32BundleTop);
    Put32(table32Bytes, t32Root + 20, 3);
    table32Bytes.resize(t32Cursor);
    UDataInfo t32Info{};
    std::memcpy(&t32Info, table32Bytes.data() + 4, sizeof(t32Info));
    ResourceData t32Res{};
    std::int32_t t32Status = 0;
    res_read_nid_postfix(
        &t32Res,
        &t32Info,
        table32Bytes.data() + HeaderSize,
        static_cast<std::int32_t>(table32Bytes.size() - HeaderSize),
        &t32Status);
    Require(t32Status == 0, "res_read URES_TABLE32 failed");
    const char* t32KeyOut = nullptr;
    Require(res_getTableItemByIndex_nid_postfix(&t32Res, t32RootRes, 1, &t32KeyOut) == rT32V1 &&
            t32KeyOut != nullptr && std::string_view(t32KeyOut) == "ok",
        "URES_TABLE32 accepts key terminated inside local key region");
    Require(Throws([&] { static_cast<void>(res_getTableItemByIndex_nid_postfix(&t32Res, t32RootRes, 0, &t32KeyOut)); }),
        "URES_TABLE32 rejects key whose terminator lies outside local key region");
    Require(Throws([&] { static_cast<void>(res_getTableItemByIndex_nid_postfix(&t32Res, t32RootRes, 2, &t32KeyOut)); }),
        "URES_TABLE32 rejects key starting outside local key region");
    Require(Throws([&] { static_cast<void>(res_getResource_nid_postfix(&t32Res, "bad")); }),
        "res_getResource rejects URES_TABLE32 key terminated outside local key region");

    const std::uint8_t* resBase = resBytes.data() + HeaderSize;
    const std::size_t resLen = resBytes.size() - HeaderSize;
    Require(PointerInRange(strPtr, resBase, resLen), "res_getStringNoTrace rebases pointer to guest buffer");
    Require(PointerInRange(outKey, resBase, resLen), "res_getTableItemByIndex rebases key pointer to guest buffer");
    Require(PointerInRange(nullIdxKey, resBase, resLen), "res_getTableItemByKey rebases key pointer to guest buffer");
    Require(PointerInRange(binPtr, resBase, resLen), "res_getBinaryNoTrace rebases pointer to guest buffer");
    Require(PointerInRange(ivecPtr, resBase, resLen), "res_getIntVectorNoTrace rebases pointer to guest buffer");
    Require(PointerInRange(aliasPtr, resBase, resLen), "res_getAlias rebases pointer to guest buffer");

    auto mutableBytes = BuildRichResB();
    UDataInfo mutInfo{};
    std::memcpy(&mutInfo, mutableBytes.data() + 4, sizeof(mutInfo));
    ResourceData mutRes{};
    std::int32_t mutStatus = 0;
    const std::uint8_t* mutBase = mutableBytes.data() + HeaderSize;
    const std::size_t mutLen = mutableBytes.size() - HeaderSize;
    res_read_nid_postfix(&mutRes, &mutInfo, mutBase, static_cast<std::int32_t>(mutLen), &mutStatus);
    Require(mutStatus == 0, "res_read mutableBytes");
    const std::uint32_t mutRoot = mutRes.rootRes;
    const std::uint32_t mutStr = res_getResource_nid_postfix(&mutRes, "str");
    const std::uint32_t mutArr = res_getResource_nid_postfix(&mutRes, "arr");
    const std::uint32_t mutBin = res_getResource_nid_postfix(&mutRes, "bin");
    const std::uint32_t mutIvec = res_getResource_nid_postfix(&mutRes, "ivec");
    const std::uint32_t mutAlias = res_getResource_nid_postfix(&mutRes, "al");
    const std::size_t mutTableOff = HeaderSize + static_cast<std::size_t>(mutRoot & 0x0fffffffu) * 4u;
    const std::size_t mutStrOff = HeaderSize + static_cast<std::size_t>(mutStr & 0x0fffffffu) * 4u;
    const std::size_t mutArrOff = HeaderSize + static_cast<std::size_t>(mutArr & 0x0fffffffu) * 4u;
    const std::size_t mutBinOff = HeaderSize + static_cast<std::size_t>(mutBin & 0x0fffffffu) * 4u;
    const std::size_t mutIvecOff = HeaderSize + static_cast<std::size_t>(mutIvec & 0x0fffffffu) * 4u;
    const std::size_t mutAliasOff = HeaderSize + static_cast<std::size_t>(mutAlias & 0x0fffffffu) * 4u;
    const auto originalMutableBytes = mutableBytes;

    std::atomic<bool> stopMutating{false};
    std::thread mutator([&] {
        bool corrupt = false;
        while (!stopMutating.load(std::memory_order_relaxed)) {
            corrupt = !corrupt;
            if (corrupt) {
                Put16(mutableBytes, mutTableOff, 0xFFFFu);
                Put16(mutableBytes, mutTableOff + 2u, 0xFFFEu);
                Put32(mutableBytes, mutStrOff, 0x7FFFFFFFu);
                Put32(mutableBytes, mutArrOff, 0x7FFFFFFFu);
                Put32(mutableBytes, mutBinOff, 0x7FFFFFFFu);
                Put32(mutableBytes, mutIvecOff, 0x7FFFFFFFu);
                Put32(mutableBytes, mutAliasOff, 0x7FFFFFFFu);
                Put32(mutableBytes, HeaderSize + (1u + URES_INDEX_BUNDLE_TOP) * 4u, 0x10000000u);
            } else {
                std::memcpy(mutableBytes.data() + mutTableOff, originalMutableBytes.data() + mutTableOff, 4u);
                std::memcpy(mutableBytes.data() + mutStrOff, originalMutableBytes.data() + mutStrOff, 4u);
                std::memcpy(mutableBytes.data() + mutArrOff, originalMutableBytes.data() + mutArrOff, 4u);
                std::memcpy(mutableBytes.data() + mutBinOff, originalMutableBytes.data() + mutBinOff, 4u);
                std::memcpy(mutableBytes.data() + mutIvecOff, originalMutableBytes.data() + mutIvecOff, 4u);
                std::memcpy(mutableBytes.data() + mutAliasOff, originalMutableBytes.data() + mutAliasOff, 4u);
                std::memcpy(
                    mutableBytes.data() + HeaderSize + (1u + URES_INDEX_BUNDLE_TOP) * 4u,
                    originalMutableBytes.data() + HeaderSize + (1u + URES_INDEX_BUNDLE_TOP) * 4u,
                    4u);
            }
        }
    });

    for (int iter = 0; iter < 500; ++iter) {
        try {
            static_cast<void>(res_getResource_nid_postfix(&mutRes, "str"));
        } catch (const std::invalid_argument&) {
        }
        try {
            static_cast<void>(res_countArrayItems_nid_postfix(&mutRes, mutArr));
        } catch (const std::invalid_argument&) {
        }
        try {
            static_cast<void>(res_getArrayItem_nid_postfix(&mutRes, mutArr, 0));
        } catch (const std::invalid_argument&) {
        }
        try {
            const char* k = nullptr;
            const std::uint32_t r = res_getTableItemByIndex_nid_postfix(&mutRes, mutRoot, 0, &k);
            if (r != RES_BOGUS && k != nullptr) {
                Require(PointerInRange(k, mutBase, mutLen), "concurrent res_getTableItemByIndex key in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            const char* k = "str";
            std::int32_t kIdx = -1;
            const std::uint32_t r = res_getTableItemByKey_nid_postfix(&mutRes, mutRoot, &kIdx, &k);
            if (r != RES_BOGUS && k != nullptr) {
                Require(PointerInRange(k, mutBase, mutLen), "concurrent res_getTableItemByKey key in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            std::int32_t l = 0;
            const char16_t* p = res_getStringNoTrace_nid_postfix(&mutRes, mutStr, &l);
            if (p != nullptr && l > 0) {
                Require(PointerInRange(p, mutBase, mutLen), "concurrent res_getStringNoTrace ptr in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            std::int32_t l = 0;
            const std::uint8_t* p = res_getBinaryNoTrace_nid_postfix(&mutRes, mutBin, &l);
            if (p != nullptr && l > 0) {
                Require(PointerInRange(p, mutBase, mutLen), "concurrent res_getBinaryNoTrace ptr in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            std::int32_t l = 0;
            const std::int32_t* p = res_getIntVectorNoTrace_nid_postfix(&mutRes, mutIvec, &l);
            if (p != nullptr && l > 0) {
                Require(PointerInRange(p, mutBase, mutLen), "concurrent res_getIntVectorNoTrace ptr in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            std::int32_t l = 0;
            const char16_t* p = res_getAlias_nid_postfix(&mutRes, mutAlias, &l);
            if (p != nullptr && l > 0) {
                Require(PointerInRange(p, mutBase, mutLen), "concurrent res_getAlias ptr in guest buffer");
            }
        } catch (const std::invalid_argument&) {
        }
        try {
            ResourceData raceReadRes{};
            std::int32_t raceReadStatus = 0;
            res_read_nid_postfix(&raceReadRes, &mutInfo, mutBase, static_cast<std::int32_t>(mutLen), &raceReadStatus);
        } catch (const std::invalid_argument&) {
        }
        try {
            ResourceData raceReadUnknownLen{};
            std::int32_t raceReadStatus = 0;
            res_read_nid_postfix(&raceReadUnknownLen, &mutInfo, mutBase, -1, &raceReadStatus);
        } catch (const std::invalid_argument&) {
        }
    }
    stopMutating.store(true, std::memory_order_relaxed);
    mutator.join();
}

void TestUresExports() {
    static const auto packageData = BuildCommonPackage();
    std::int32_t status = 0;
    udata_setAppData_nid_postfix("slice8pkg", packageData.data(), &status);
    Require(status == 0, "udata_setAppData failed");

    UResourceBundle* en = ures_open("slice8pkg", "en", &status);
    Require(en != nullptr && status == 0, "ures_open failed");

    std::int32_t len = 0;
    const char16_t* greeting = ures_getStringByKey(en, "greeting", &len, &status);
    Require(greeting != nullptr && status == 0 && Utf16ToAscii(greeting, len) == "Hello", "ures_getStringByKey");

    UResourceBundle* fallback = ures_getByKeyWithFallback_nid_postfix(en, "fallbackOnly", nullptr, &status);
    Require(fallback != nullptr && U_SUCCESS(static_cast<UErrorCode>(status)),
        "ures_getByKeyWithFallback status=" + std::to_string(status));
    ures_close(fallback);
    status = 0;

    UResourceBundle* directFallback = ures_getByKeyWithFallback_nid_postfix(en, "greeting", nullptr, &status);
    Require(directFallback != nullptr && status == 0, "ures_getByKeyWithFallback direct hit");
    const char* directFallbackKey = ures_getKey_nid_postfix(directFallback);
    Require(directFallbackKey != nullptr && std::string_view(directFallbackKey) == "greeting",
        "ures_getByKeyWithFallback direct hit keeps key alive");
    const char* scalarVer = ures_getVersionNumber_nid_postfix(directFallback);
    Require(scalarVer != nullptr && std::string_view(scalarVer) == "0", "scalar version before copy");
    UResourceBundle* scalarCopyByIndex = ures_getByIndex_nid_postfix(directFallback, 0, nullptr, &status);
    Require(scalarCopyByIndex != nullptr && status == 0, "ures_getByIndex scalar copy");
    UResourceBundle* scalarCopyNext = ures_getNextResource_nid_postfix(directFallback, nullptr, &status);
    Require(scalarCopyNext != nullptr && status == 0, "ures_getNextResource scalar copy");
    ures_close(directFallback);
    const char* copiedKeyByIndex = ures_getKey_nid_postfix(scalarCopyByIndex);
    const char* copiedKeyNext = ures_getKey_nid_postfix(scalarCopyNext);
    Require(copiedKeyByIndex != nullptr && std::string_view(copiedKeyByIndex) == "greeting",
        "ures_getByIndex scalar copy retains ownedKey after source closes");
    Require(copiedKeyNext != nullptr && std::string_view(copiedKeyNext) == "greeting",
        "ures_getNextResource scalar copy retains ownedKey after source closes");
    const char* copiedVer = ures_getVersionNumber_nid_postfix(scalarCopyByIndex);
    Require(copiedVer != nullptr && std::string_view(copiedVer) == "0",
        "scalar copy allocates independent version cache");
    ures_close(scalarCopyByIndex);
    ures_close(scalarCopyNext);
    status = 0;

    UResourceBundle* reusedHeap = ures_getByKey(en, "greeting", nullptr, &status);
    Require(reusedHeap != nullptr && status == 0, "ures_getByKey heap bundle for fillIn reuse");
    UResourceBundle* reusedResult = ures_getByKey(en, "greeting", reusedHeap, &status);
    Require(reusedResult == reusedHeap && status == 0, "reusing heap bundle as fillIn");
    ures_close(reusedHeap);
    status = 0;

    std::int32_t preflightUtf8Len = 1;
    std::int32_t preflightUtf8Status = 0;
    const char* roDest = "X";
    const char* preflightUtf8 = ures_getUTF8StringByKey_nid_postfix(
        en, "greeting", const_cast<char*>(roDest), &preflightUtf8Len, 1, &preflightUtf8Status);
    Require(preflightUtf8 == nullptr &&
            preflightUtf8Status == static_cast<std::int32_t>(U_BUFFER_OVERFLOW_ERROR) &&
            preflightUtf8Len == 5,
        "ures_getUTF8StringByKey overflow preflight does not require writable dest");

    std::uint8_t ver[4]{};
    ures_getVersion_nid_postfix(en, ver);
    Require(ver[0] == 2 && ver[1] == 5 && ver[2] == 0 && ver[3] == 0, "ures_getVersion");
    const char* verStr = ures_getVersionNumber_nid_postfix(en);
    Require(verStr != nullptr && std::string_view(verStr) == "2.5.0.0", "ures_getVersionNumber");

    UResourceBundle* items = ures_getByKey(en, "items", nullptr, &status);
    Require(items != nullptr && status == 0, "ures_getByKey items");

    std::int32_t countStatus = 0;
    Require(ures_countArrayItems_nid_postfix(en, "items", &countStatus) == 2 && countStatus == 0,
        "ures_countArrayItems on registered heap bundle");
    alignas(8) std::array<std::uint8_t, 200> nestedFillInStorage{};
    auto* nestedFillIn = reinterpret_cast<UResourceBundle*>(nestedFillInStorage.data());
    ures_initStackObject_nid_postfix(nestedFillIn);
    std::int32_t initCountStatus = 0;
    Require(ures_countArrayItems_nid_postfix(nestedFillIn, "subitems", &initCountStatus) == 0 &&
            initCountStatus == static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR),
        "ures_countArrayItems rejects init-only stack bundle");
    status = 0;
    UResourceBundle* nestedResult = ures_getByKey(en, "nested", nestedFillIn, &status);
    Require(nestedResult == nestedFillIn && status == 0, "ures_getByKey nested fillIn");
    countStatus = 0;
    Require(ures_countArrayItems_nid_postfix(nestedFillIn, "subitems", &countStatus) == 3 && countStatus == 0,
        "ures_countArrayItems on stack fill-in from ures_getByKey");
    countStatus = 0;
    Require(ures_countArrayItems_nid_postfix(nestedFillIn, "missing", &countStatus) == 0 &&
            countStatus == static_cast<std::int32_t>(U_MISSING_RESOURCE_ERROR),
        "ures_countArrayItems missing key on stack fill-in");
    {
        std::memset(nestedFillIn, 0xCC, sizeof(UResourceBundle));
        countStatus = 0;
        Require(ures_countArrayItems_nid_postfix(nestedFillIn, "subitems", &countStatus) == 3 && countStatus == 0,
            "mutating guest stack bytes does not affect host-owned stack bundle");
    }
    ures_close(nestedFillIn);
    status = 0;

    {
        alignas(8) std::array<std::uint8_t, sizeof(UResourceBundle)> forgedStorage{};
        std::memset(forgedStorage.data(), 0x5A, forgedStorage.size());
        auto* forged = reinterpret_cast<UResourceBundle*>(forgedStorage.data());
        std::int32_t forgedLen = 0;
        std::int32_t forgedStatus = 0;
        const char* forgedKeyOut = nullptr;
        std::uint8_t forgedVersion[4]{};
        char forgedSubPath[] = "greeting";
        Require(Throws([&] { static_cast<void>(ures_getStringByKey(forged, "greeting", &forgedLen, &forgedStatus)); }),
            "ures_getStringByKey rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getByKey(forged, "items", nullptr, &forgedStatus)); }),
            "ures_getByKey rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getByKeyWithFallback_nid_postfix(forged, "items", nullptr, &forgedStatus)); }),
            "ures_getByKeyWithFallback rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getNextResource_nid_postfix(forged, nullptr, &forgedStatus)); }),
            "ures_getNextResource rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getNextString_nid_postfix(forged, &forgedLen, &forgedKeyOut, &forgedStatus)); }),
            "ures_getNextString rejects forged guest bundle");
        Require(Throws([&] { ures_resetIterator_nid_postfix(forged); }),
            "ures_resetIterator rejects forged guest bundle");
        Require(Throws([&] { ures_getVersion_nid_postfix(forged, forgedVersion); }),
            "ures_getVersion rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getVersionNumber_nid_postfix(forged)); }),
            "ures_getVersionNumber rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getVersionNumberInternal_nid_postfix(forged)); }),
            "ures_getVersionNumberInternal rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getString_nid_postfix(forged, &forgedLen, &forgedStatus)); }),
            "ures_getString rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getStringByIndex_nid_postfix(forged, 0, &forgedLen, &forgedStatus)); }),
            "ures_getStringByIndex rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getBinary_nid_postfix(forged, &forgedLen, &forgedStatus)); }),
            "ures_getBinary rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getIntVector_nid_postfix(forged, &forgedLen, &forgedStatus)); }),
            "ures_getIntVector rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getByIndex_nid_postfix(forged, 0, nullptr, &forgedStatus)); }),
            "ures_getByIndex rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_getStringByKeyWithFallback_nid_postfix(forged, "greeting", &forgedLen, &forgedStatus)); }),
            "ures_getStringByKeyWithFallback rejects forged guest bundle");
        Require(Throws([&] { static_cast<void>(ures_findSubResource_nid_postfix(forged, forgedSubPath, nullptr, &forgedStatus)); }),
            "ures_findSubResource rejects forged guest bundle");
        Require(Throws([&] { ures_getVersionByKey_nid_postfix(forged, "greeting", forgedVersion, &forgedStatus); }),
            "ures_getVersionByKey rejects forged guest bundle");
        Require(Throws([&] { ures_close(forged); }),
            "ures_close rejects forged guest bundle");
    }

    std::array<char, 32> utf8Buf{};
    std::int32_t utf8Len = static_cast<std::int32_t>(utf8Buf.size());
    const char* utf8Item = ures_getUTF8StringByIndex_nid_postfix(items, 0, utf8Buf.data(), &utf8Len, 1, &status);
    Require(utf8Item != nullptr && status == 0 && std::string_view(utf8Item, static_cast<std::size_t>(utf8Len)) == "one",
        "ures_getUTF8StringByIndex on ures_getByKey result");

    const char* keyOut = nullptr;
    std::int32_t strLen = 0;
    const char16_t* s0 = ures_getNextString_nid_postfix(items, &strLen, &keyOut, &status);
    Require(s0 != nullptr && status == 0 && Utf16ToAscii(s0, strLen) == "one", "ures_getNextString 0");
    const char16_t* s1 = ures_getNextString_nid_postfix(items, &strLen, &keyOut, &status);
    Require(s1 != nullptr && status == 0 && Utf16ToAscii(s1, strLen) == "two", "ures_getNextString 1");

    ures_resetIterator_nid_postfix(items);
    UResourceBundle* child0 = ures_getNextResource_nid_postfix(items, nullptr, &status);
    Require(child0 != nullptr && status == 0, "ures_getNextResource after reset");
    ures_close(child0);

    alignas(8) std::array<std::uint8_t, 200> closedFillInStorage{};
    auto* closedFillIn = reinterpret_cast<UResourceBundle*>(closedFillInStorage.data());
    ures_initStackObject_nid_postfix(closedFillIn);
    std::int32_t initOnlyStatus = 0;
    std::int32_t initOnlyLen = static_cast<std::int32_t>(utf8Buf.size());
    Require(ures_getUTF8String_nid_postfix(closedFillIn, utf8Buf.data(), &initOnlyLen, 1, &initOnlyStatus) == nullptr &&
            initOnlyStatus == static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR),
        "ures_getUTF8String rejects init-only stack bundle");
    ures_close(closedFillIn);
    std::int32_t errStatus = 1;
    ures_openFillIn_nid_postfix(closedFillIn, "slice8pkg", "en", &errStatus);
    Require(Throws([&] { ures_close(closedFillIn); }), "failed ures_openFillIn must not re-register bundle");
    errStatus = 0;
    static_cast<void>(ures_getByIndex_nid_postfix(items, 999, closedFillIn, &errStatus));
    Require(errStatus > 0 && Throws([&] { ures_close(closedFillIn); }), "failed ures_getByIndex must not re-register fillIn");

    alignas(8) std::array<std::uint8_t, 200> stackVersionStorage{};
    auto* stackVersionBundle = reinterpret_cast<UResourceBundle*>(stackVersionStorage.data());
    ures_initStackObject_nid_postfix(stackVersionBundle);
    status = 0;
    ures_openFillIn_nid_postfix(stackVersionBundle, "slice8pkg", "en", &status);
    Require(status == 0, "ures_openFillIn for stack version test");
    const char* stackVer = ures_getVersionNumber_nid_postfix(stackVersionBundle);
    Require(stackVer != nullptr && std::string_view(stackVer) == "2.5.0.0", "ures_getVersionNumber on stack bundle");
    std::memset(stackVersionBundle, 0xAA, sizeof(UResourceBundle));
    const char* stackVerAfterMutation = ures_getVersionNumber_nid_postfix(stackVersionBundle);
    Require(stackVerAfterMutation != nullptr && std::string_view(stackVerAfterMutation) == "2.5.0.0",
        "ures_getVersionNumber ignores guest buffer mutation");
    const char* stackVerInternal = ures_getVersionNumberInternal_nid_postfix(stackVersionBundle);
    Require(stackVerInternal != nullptr && std::string_view(stackVerInternal) == "2.5.0.0",
        "ures_getVersionNumberInternal ignores guest buffer mutation");
    std::uint8_t dummyVer[4]{};
    ures_getVersion_nid_postfix(stackVersionBundle, dummyVer);
    Require(dummyVer[0] == 2 && dummyVer[1] == 5, "ures_getVersion ignores guest buffer mutation");
    std::int32_t mutatedLookupStatus = 0;
    static_cast<void>(ures_getByIndex_nid_postfix(items, 999, stackVersionBundle, &mutatedLookupStatus));
    Require(mutatedLookupStatus > 0, "ures_getByIndex on host-owned stack fillIn ignores guest buffer mutation");
    ures_close(stackVersionBundle);

    std::int32_t defaultLocStatus = 0;
    uloc_setDefault_nid_postfix("en", &defaultLocStatus);
    Require(defaultLocStatus == 0, "uloc_setDefault en");
    UResourceBundle* defaultOpened = ures_open("slice8pkg", nullptr, &defaultLocStatus);
    Require(defaultOpened != nullptr && defaultLocStatus == 0, "ures_open null locale uses guest default");
    const char* defaultVer = ures_getVersionNumber_nid_postfix(defaultOpened);
    Require(defaultVer != nullptr && std::string_view(defaultVer) == "2.5.0.0", "ures_open null locale opened en");
    ures_close(defaultOpened);
    UResourceBundle* defaultDirect = ures_openDirect_nid_postfix("slice8pkg", nullptr, &defaultLocStatus);
    Require(defaultDirect != nullptr && defaultLocStatus == 0, "ures_openDirect null locale uses guest default");
    const char* defaultDirectVer = ures_getVersionNumber_nid_postfix(defaultDirect);
    Require(defaultDirectVer != nullptr && std::string_view(defaultDirectVer) == "2.5.0.0",
        "ures_openDirect null locale opened en");
    ures_close(defaultDirect);
    uloc_setDefault_nid_postfix(nullptr, &defaultLocStatus);

    ures_close(items);
    ures_close(en);

    Require(Throws([&] { ures_close(en); }), "ures_close double close must throw");

    status = 0;
    UResourceBundle* direct = ures_openDirect_nid_postfix("slice8pkg", "root", &status);
    Require(direct != nullptr && status == 0, "ures_openDirect failed");
    const char* rootVer = ures_getVersionNumber_nid_postfix(direct);
    Require(rootVer != nullptr && std::string_view(rootVer) == "1.2.3.4", "ures_openDirect version");
    ures_close(direct);

    static const auto treePackageData = BuildCommonPackage("slice8treepkg", "sub");
    status = 0;
    udata_setAppData_nid_postfix("slice8treepkg", treePackageData.data(), &status);
    Require(status == 0, "udata_setAppData tree package failed");
    UResourceBundle* treeBundle = ures_open("slice8treepkg-sub", "en", &status);
    Require(treeBundle != nullptr && status == 0, "ures_open AppData pkg-tree failed");
    std::int32_t treeLen = 0;
    const char16_t* treeGreeting = ures_getStringByKey(treeBundle, "greeting", &treeLen, &status);
    Require(treeGreeting != nullptr && status == 0 && Utf16ToAscii(treeGreeting, treeLen) == "Hello",
        "ures_open AppData pkg-tree greeting");
    ures_close(treeBundle);
    status = 0;
    UResourceBundle* treeDirect = ures_openDirect_nid_postfix("slice8treepkg-sub", "root", &status);
    Require(treeDirect != nullptr && status == 0, "ures_openDirect AppData pkg-tree failed");
    const char* treeRootVer = ures_getVersionNumber_nid_postfix(treeDirect);
    Require(treeRootVer != nullptr && std::string_view(treeRootVer) == "1.2.3.4",
        "ures_openDirect AppData pkg-tree version");
    ures_close(treeDirect);
    status = 0;
    UResourceBundle* badTree = ures_open("slice8treepkg-../escape", "en", &status);
    Require(badTree == nullptr && status == static_cast<std::int32_t>(U_FILE_ACCESS_ERROR),
        "ures_open rejects unsafe AppData tree name");

    static const auto hyphenPackageData = BuildCommonPackage("example-data");
    status = 0;
    udata_setAppData_nid_postfix("example-data", hyphenPackageData.data(), &status);
    Require(status == 0, "udata_setAppData literal hyphenated package failed");
    static const auto prefixTreePackageData = BuildCommonPackage("example", "sub");
    status = 0;
    udata_setAppData_nid_postfix("example", prefixTreePackageData.data(), &status);
    Require(status == 0, "udata_setAppData prefix package failed");
    UResourceBundle* hyphenBundle = ures_open("example-data", "en", &status);
    Require(hyphenBundle != nullptr && status == 0, "ures_open literal hyphenated AppData package failed");
    std::int32_t hyphenLen = 0;
    const char16_t* hyphenGreeting = ures_getStringByKey(hyphenBundle, "greeting", &hyphenLen, &status);
    Require(hyphenGreeting != nullptr && status == 0 && Utf16ToAscii(hyphenGreeting, hyphenLen) == "Hello",
        "ures_open literal hyphenated AppData package greeting");
    ures_close(hyphenBundle);
    status = 0;
    UResourceBundle* hyphenDirect = ures_openDirect_nid_postfix("example-data", "root", &status);
    Require(hyphenDirect != nullptr && status == 0, "ures_openDirect literal hyphenated AppData package failed");
    const char* hyphenRootVer = ures_getVersionNumber_nid_postfix(hyphenDirect);
    Require(hyphenRootVer != nullptr && std::string_view(hyphenRootVer) == "1.2.3.4",
        "ures_openDirect literal hyphenated AppData package version");
    ures_close(hyphenDirect);
    status = 0;
    UResourceBundle* prefixTreeBundle = ures_open("example-sub", "en", &status);
    Require(prefixTreeBundle != nullptr && status == 0, "ures_open prefix pkg-tree alongside literal hyphenated package failed");
    std::int32_t prefixTreeLen = 0;
    const char16_t* prefixTreeGreeting = ures_getStringByKey(prefixTreeBundle, "greeting", &prefixTreeLen, &status);
    Require(prefixTreeGreeting != nullptr && status == 0 && Utf16ToAscii(prefixTreeGreeting, prefixTreeLen) == "Hello",
        "ures_open prefix pkg-tree greeting");
    ures_close(prefixTreeBundle);

    {
        alignas(8) std::array<std::uint8_t, 200> reservedStackStorage{};
        auto& reservedStack = *reinterpret_cast<UResourceBundle*>(reservedStackStorage.data());
        ures_initStackObject_nid_postfix(&reservedStack);
        {
            Icu::HostBundleCall call(nullptr, &reservedStack, false, "test_reserve_stack");
            Require(Throws([&] { ures_close(&reservedStack); }),
                "ures_close rejects reserved stack fill-in handle");
            Require(Throws([&] { ures_initStackObject_nid_postfix(&reservedStack); }),
                "ures_initStackObject rejects reserved stack fill-in handle");
            Require(Throws([&] { Icu::HostBundleCall second(nullptr, &reservedStack, false, "test_reserve_stack_dup"); }),
                "second HostBundleCall rejects reserved stack fill-in handle");
            call.CommitFillInFailure();
        }
        ures_close(&reservedStack);
    }

    {
        std::int32_t heapStatus = 0;
        UResourceBundle* reservedHeap = ures_open("slice8pkg", "en", &heapStatus);
        Require(reservedHeap != nullptr && heapStatus == 0, "ures_open for heap reservation test");
        {
            Icu::HostBundleCall call(nullptr, reservedHeap, false, "test_reserve_heap");
            Require(Throws([&] { ures_close(reservedHeap); }),
                "ures_close rejects reserved heap fill-in handle");
            Require(Throws([&] { Icu::HostBundleCall second(nullptr, reservedHeap, false, "test_reserve_heap_dup"); }),
                "second HostBundleCall rejects reserved heap fill-in handle");
        }
        ures_close(reservedHeap);
    }

    {
        alignas(8) std::array<std::uint8_t, 200> unregisteredStorage{};
        auto& unregisteredBundle = *reinterpret_cast<UResourceBundle*>(unregisteredStorage.data());
        {
            Icu::HostBundleCall call(nullptr, &unregisteredBundle, false, "test_reserve_unregistered");
            Require(!Icu::IsRegisteredResourceBundleHandle(&unregisteredBundle),
                "placeholder reservation is not reported as registered");
            Require(Throws([&] { ures_close(&unregisteredBundle); }),
                "ures_close rejects reserved unregistered fill-in handle");
            Require(Throws([&] { ures_initStackObject_nid_postfix(&unregisteredBundle); }),
                "ures_initStackObject rejects reserved unregistered fill-in handle");
            Require(Throws([&] { Icu::HostBundleCall second(nullptr, &unregisteredBundle, false, "test_reserve_unreg_dup"); }),
                "second HostBundleCall rejects reserved unregistered fill-in handle");
        }
        Require(!Icu::IsRegisteredResourceBundleHandle(&unregisteredBundle),
            "released unregistered reservation leaves handle unregistered");
        ures_initStackObject_nid_postfix(&unregisteredBundle);
        ures_close(&unregisteredBundle);
    }

    {
        alignas(8) std::array<std::uint8_t, 200> reusedStorage{};
        auto& reusedBundle = *reinterpret_cast<UResourceBundle*>(reusedStorage.data());
        ures_initStackObject_nid_postfix(&reusedBundle);
        {
            Icu::HostBundleCall call(nullptr, &reusedBundle, false, "test_commit_success_releases");
            call.Target()->fSize = 77;
            call.CommitFillInSuccess();
        }
        Require(ures_getSize_nid_postfix(&reusedBundle) == 77, "CommitFillInSuccess updates host bundle");
        Require(Icu::IsRegisteredResourceBundleHandle(&reusedBundle),
            "bundle remains registered after CommitFillInSuccess");
        ures_close(&reusedBundle);
    }

    const auto origResB = BuildRichResB();
    std::vector<std::uint8_t> swapped(origResB.size(), 0);
    std::vector<std::uint8_t> roundTripped(origResB.size(), 0);
    status = 0;
    Icu::DataSwapper* toOther = udata_openSwapper_nid_postfix(U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, !U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
    Require(toOther != nullptr && status == 0, "udata_openSwapper forward");
    const std::int32_t preflight = ures_swap_nid_postfix(reinterpret_cast<const UDataSwapper*>(toOther), origResB.data(), -1, nullptr, &status);
    Require(status == 0 && preflight > 0, "ures_swap preflight");
    const std::int32_t written = ures_swap_nid_postfix(
        reinterpret_cast<const UDataSwapper*>(toOther), origResB.data(), static_cast<std::int32_t>(origResB.size()), swapped.data(), &status);
    Require(status == 0 && written == static_cast<std::int32_t>(origResB.size()), "ures_swap forward");
    udata_closeSwapper_nid_postfix(toOther);

    Icu::DataSwapper* toNative = udata_openSwapper_nid_postfix(!U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
    Require(toNative != nullptr && status == 0, "udata_openSwapper reverse");
    const std::int32_t writtenBack = ures_swap_nid_postfix(
        reinterpret_cast<const UDataSwapper*>(toNative), swapped.data(), static_cast<std::int32_t>(swapped.size()), roundTripped.data(), &status);
    Require(status == 0 && writtenBack == static_cast<std::int32_t>(origResB.size()), "ures_swap reverse");
    udata_closeSwapper_nid_postfix(toNative);
    Require(roundTripped == origResB, "ures_swap roundtrip mismatch");

    {
        status = 0;
        Icu::DataSwapper* validatorSwapper = udata_openSwapper_nid_postfix(
            U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, !U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
        Require(validatorSwapper != nullptr && status == 0, "udata_openSwapper bounds test");
        auto* rawSwapper = reinterpret_cast<const UDataSwapper*>(validatorSwapper);

        auto expectRejectedSwap = [&](const std::vector<std::uint8_t>& badBundle, const std::string& label) {
            std::vector<std::uint8_t> outBuf(badBundle.size(), 0xA5u);
            std::int32_t swapErr = 0;
            const std::int32_t ret = ures_swap_nid_postfix(
                rawSwapper, badBundle.data(), static_cast<std::int32_t>(badBundle.size()), outBuf.data(), &swapErr);
            Require(ret == 0 && swapErr == static_cast<std::int32_t>(U_INDEX_OUTOFBOUNDS_ERROR),
                label + " status=" + std::to_string(swapErr));
            for (const std::uint8_t b : outBuf) {
                Require(b == 0xA5u, label + " must not write outData on rejection");
            }
        };

        auto badRootOff = origResB;
        Put32(badRootOff, HeaderSize, (TypeTable << TypeShift) | 0x000fffffu);
        expectRejectedSwap(badRootOff, "ures_swap rejects out-of-bounds root offset");

        auto badKeysTop = origResB;
        Put32(badKeysTop, HeaderSize + 8, 0x000fffffu);
        expectRejectedSwap(badKeysTop, "ures_swap rejects keysTop exceeding top");

        auto badArrCount = origResB;
        const std::uint32_t rootVal = *reinterpret_cast<const std::uint32_t*>(badArrCount.data() + HeaderSize);
        const std::size_t tablePos = HeaderSize + static_cast<std::size_t>(rootVal & 0x0fffffffu) * 4u;
        const std::uint32_t arrItem = *reinterpret_cast<const std::uint32_t*>(badArrCount.data() + tablePos + 12u + 4u);
        const std::size_t arrPos = HeaderSize + static_cast<std::size_t>(arrItem & 0x0fffffffu) * 4u;
        Put32(badArrCount, arrPos, 0x00ffffffu);
        expectRejectedSwap(badArrCount, "ures_swap rejects out-of-bounds array count");

        auto badStrLen = origResB;
        const std::uint32_t strItem = *reinterpret_cast<const std::uint32_t*>(badStrLen.data() + tablePos + 12u + 16u);
        const std::size_t strPos = HeaderSize + static_cast<std::size_t>(strItem & 0x0fffffffu) * 4u;
        Put32(badStrLen, strPos, 0x00ffffffu);
        expectRejectedSwap(badStrLen, "ures_swap rejects out-of-bounds string length");

        {
            static std::atomic<int> statefulReads{0};
            statefulReads.store(0, std::memory_order_relaxed);
            struct StatefulSwapper {
                std::int8_t inIsBigEndian;
                std::uint8_t inCharset;
                std::int8_t outIsBigEndian;
                std::uint8_t outCharset;
                std::uint16_t (APS5_VABI* readUInt16)(std::uint16_t);
                std::uint32_t (APS5_VABI* readUInt32)(std::uint32_t);
                void* compareInvChars;
                void* writeUInt16;
                void* writeUInt32;
                void* swapArray16;
                void* swapArray32;
                void* swapArray64;
                void* swapInvChars;
                void* printError;
                void* printErrorContext;
            };
            StatefulSwapper malicious{};
            std::memcpy(&malicious, validatorSwapper, sizeof(malicious));
            malicious.readUInt32 = [](std::uint32_t v) APS5_VABI -> std::uint32_t {
                const int call = statefulReads.fetch_add(1, std::memory_order_relaxed);
                return call > 5 ? 0x00ffffffu : v;
            };
            std::vector<std::uint8_t> safeOut(origResB.size(), 0);
            std::int32_t swapErr = 0;
            const std::int32_t safeWritten = ures_swap_nid_postfix(
                reinterpret_cast<const UDataSwapper*>(&malicious),
                origResB.data(),
                static_cast<std::int32_t>(origResB.size()),
                safeOut.data(),
                &swapErr);
            Require(swapErr == 0 && safeWritten == static_cast<std::int32_t>(origResB.size()),
                "ures_swap ignores stateful guest readUInt32 callback");
            Require(statefulReads.load(std::memory_order_relaxed) == 0,
                "ures_swap never invokes guest readUInt32 callback");
            Require(safeOut == swapped, "ures_swap output matches trusted host swapper");
        }

        udata_closeSwapper_nid_postfix(validatorSwapper);
    }

    std::int32_t failedSwapStatus = 1;
    Require(ures_swap_nid_postfix(reinterpret_cast<const UDataSwapper*>(static_cast<std::uintptr_t>(1)),
        origResB.data(), static_cast<std::int32_t>(origResB.size()), swapped.data(), &failedSwapStatus) == 0,
        "ures_swap failed status returns 0 before touching swapper");
    Require(uprv_ebcdicFromAscii_nid_postfix(reinterpret_cast<const UDataSwapper*>(static_cast<std::uintptr_t>(1)),
        origResB.data(), 4, swapped.data(), &failedSwapStatus) == 0,
        "uprv_ebcdicFromAscii failed status returns 0 before touching swapper");
}

void TestUresPathConfinement() {
    const std::filesystem::path hostTempRoot =
        std::filesystem::temp_directory_path() / "anyps5_icu_slice8_host_escape";
    std::error_code fsError;
    std::filesystem::remove_all(hostTempRoot, fsError);
    std::filesystem::create_directories(hostTempRoot, fsError);
    Require(!fsError, "create host escape temp dir");

    struct CleanupDir {
        std::filesystem::path hostDir;
        ~CleanupDir() {
            std::error_code ec;
            std::filesystem::remove_all(hostDir, ec);
        }
    } cleanup{hostTempRoot};

    const auto hostPkgBytes = BuildCommonPackage("escape_pkg");
    const std::filesystem::path hostDatPath = hostTempRoot / "escape_pkg.dat";
    {
        std::ofstream out(hostDatPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(hostPkgBytes.data()), static_cast<std::streamsize>(hostPkgBytes.size()));
        Require(out.good(), "write host escape package");
    }

    const auto hostResBytes = BuildLocaleResB(false);
    for (const char* name : {"escape_item.res", "escape_alias.res", "escape_parent.res"}) {
        std::ofstream out(hostTempRoot / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(hostResBytes.data()), static_cast<std::streamsize>(hostResBytes.size()));
        Require(out.good(), std::string("write host escape resource ") + name);
    }

    std::int32_t fileAccessStatus = 0;
    udata_setFileAccess_nid_postfix(0, &fileAccessStatus);
    Require(fileAccessStatus == 0, "udata_setFileAccess clamped to UDATA_NO_FILES");

    const std::string absHostPkg = (hostTempRoot / "escape_pkg").string();
    const std::filesystem::path relToHost =
        std::filesystem::relative(hostTempRoot / "escape_pkg", std::filesystem::current_path(), fsError);
    const std::string relEscapePkg =
        (!fsError && !relToHost.empty() && relToHost.string().find("..") != std::string::npos)
            ? relToHost.string()
            : std::string("../../../../../../../../tmp/anyps5_icu_slice8_host_escape/escape_pkg");
    const std::filesystem::path relItemToHost =
        std::filesystem::relative(hostTempRoot / "escape_item", std::filesystem::current_path(), fsError);
    const std::string relEscapeItem =
        (!fsError && !relItemToHost.empty() && relItemToHost.string().find("..") != std::string::npos)
            ? ("../" + relItemToHost.string())
            : std::string("../../../../../../../../../tmp/anyps5_icu_slice8_host_escape/escape_item");

    auto verifyRejected = [](const std::string& pkg, const std::string& label, std::int32_t expectedStatus) {
        auto matches = [expectedStatus](std::int32_t st) {
            return expectedStatus != 0 ? (st == expectedStatus) : (st > 0);
        };
        std::int32_t st = 0;
        UResourceBundle* opened = ures_open(pkg.c_str(), "en", &st);
        Require(opened == nullptr && matches(st), "ures_open must reject " + label);

        st = 0;
        UResourceBundle* direct = ures_openDirect_nid_postfix(pkg.c_str(), "en", &st);
        Require(direct == nullptr && matches(st), "ures_openDirect must reject " + label);

        st = 0;
        UResourceBundle* noDef = ures_openNoDefault_nid_postfix(pkg.c_str(), "en", &st);
        Require(noDef == nullptr && matches(st), "ures_openNoDefault must reject " + label);

        alignas(8) std::array<std::uint8_t, 200> fillBuf{};
        auto* fill = reinterpret_cast<UResourceBundle*>(fillBuf.data());
        ures_initStackObject_nid_postfix(fill);
        st = 0;
        ures_openFillIn_nid_postfix(fill, pkg.c_str(), "en", &st);
        Require(matches(st), "ures_openFillIn must reject " + label);
        ures_close(fill);

        ures_initStackObject_nid_postfix(fill);
        st = 0;
        ures_openDirectFillIn_nid_postfix(fill, pkg.c_str(), "en", &st);
        Require(matches(st), "ures_openDirectFillIn must reject " + label);
        ures_close(fill);
    };

    const auto fileAccessErr = static_cast<std::int32_t>(U_FILE_ACCESS_ERROR);
    verifyRejected(absHostPkg, "absolute host path", 0);
    verifyRejected("C:\\temp\\escape_pkg", "Windows absolute host path", fileAccessErr);
    verifyRejected(relEscapePkg, "../ escape path", fileAccessErr);
    verifyRejected("../escape_pkg", "leading ../ path", fileAccessErr);
    verifyRejected("/../escape_pkg", "root ../ escape path", fileAccessErr);
    verifyRejected("/../slice8pkg", "cached package ../ escape", fileAccessErr);
    verifyRejected("ICUDATA-../escape", "ICUDATA tree traversal", fileAccessErr);

    auto verifyLocaleRejected = [fileAccessErr](const std::string& localeName, const std::string& label) {
        std::int32_t st = 0;
        UResourceBundle* direct = ures_openDirect_nid_postfix("slice8pkg", localeName.c_str(), &st);
        Require(direct == nullptr && st == fileAccessErr, "ures_openDirect must reject locale " + label);

        st = 0;
        UResourceBundle* opened = ures_open("slice8pkg", localeName.c_str(), &st);
        Require(opened == nullptr && st == fileAccessErr, "ures_open must reject locale " + label);

        st = 0;
        UResourceBundle* noDef = ures_openNoDefault_nid_postfix("slice8pkg", localeName.c_str(), &st);
        Require(noDef == nullptr && st == fileAccessErr, "ures_openNoDefault must reject locale " + label);

        alignas(8) std::array<std::uint8_t, 200> fillBuf{};
        auto* fill = reinterpret_cast<UResourceBundle*>(fillBuf.data());
        ures_initStackObject_nid_postfix(fill);
        st = 0;
        ures_openDirectFillIn_nid_postfix(fill, "slice8pkg", localeName.c_str(), &st);
        Require(st == fileAccessErr, "ures_openDirectFillIn must reject locale " + label);
        ures_close(fill);

        ures_initStackObject_nid_postfix(fill);
        st = 0;
        ures_openFillIn_nid_postfix(fill, "slice8pkg", localeName.c_str(), &st);
        Require(st == fileAccessErr, "ures_openFillIn must reject locale " + label);
        ures_close(fill);
    };

    verifyLocaleRejected(relEscapeItem, "../ traversal to host .res");
    verifyLocaleRejected("../escape_item", "leading ../");
    verifyLocaleRejected("..\\escape_item", "leading ..\\");
    verifyLocaleRejected("sub/escape_item", "forward slash");
    verifyLocaleRejected("sub\\escape_item", "backslash");
    verifyLocaleRejected("/etc/passwd", "absolute posix path");
    verifyLocaleRejected("C:\\escape_item", "Windows drive path");
    verifyLocaleRejected("C:escape_item", "Windows drive prefix");
    verifyLocaleRejected("..", "dot-dot");
    verifyLocaleRejected(".", "dot");

    std::int32_t guestOpenStatus = 0;
    UResourceBundle* missingExplicitPath = ures_open("/slice8pkg", "en", &guestOpenStatus);
    Require(missingExplicitPath == nullptr && guestOpenStatus == static_cast<std::int32_t>(U_MISSING_RESOURCE_ERROR),
        "explicit path without .dat must not fall back to udata_setAppData by basename");

    guestOpenStatus = 0;
    UResourceBundle* emptyDirect = ures_openDirect_nid_postfix("slice8pkg", "", &guestOpenStatus);
    Require(emptyDirect != nullptr && guestOpenStatus == 0, "ures_openDirect empty item opens root");
    ures_close(emptyDirect);

    {
        constexpr const char* kwLocale = "en@timezone=America/Los_Angeles";
        std::int32_t kwStatus = 0;
        UResourceBundle* kwOpen = ures_open("slice8pkg", kwLocale, &kwStatus);
        Require(kwOpen != nullptr && kwStatus == 0, "ures_open preserves keyword-bearing locale");
        std::int32_t kwLen = 0;
        const char16_t* kwStr = ures_getStringByKey(kwOpen, "greeting", &kwLen, &kwStatus);
        Require(kwStr != nullptr && kwStatus == 0 && Utf16ToAscii(kwStr, kwLen) == "Hello",
            "ures_open keyword-bearing locale reads en");
        ures_close(kwOpen);

        kwStatus = 0;
        UResourceBundle* kwNoDef = ures_openNoDefault_nid_postfix("slice8pkg", kwLocale, &kwStatus);
        Require(kwNoDef != nullptr && kwStatus == 0, "ures_openNoDefault preserves keyword-bearing locale");
        ures_close(kwNoDef);

        alignas(8) std::array<std::uint8_t, 200> kwFillBuf{};
        auto* kwFill = reinterpret_cast<UResourceBundle*>(kwFillBuf.data());
        ures_initStackObject_nid_postfix(kwFill);
        kwStatus = 0;
        ures_openFillIn_nid_postfix(kwFill, "slice8pkg", kwLocale, &kwStatus);
        Require(kwStatus == 0, "ures_openFillIn preserves keyword-bearing locale");
        ures_close(kwFill);

        kwStatus = 0;
        UResourceBundle* kwDirect = ures_openDirect_nid_postfix("slice8pkg", kwLocale, &kwStatus);
        Require(kwDirect == nullptr && kwStatus == fileAccessErr,
            "ures_openDirect still rejects slash in raw item name");

        ures_initStackObject_nid_postfix(kwFill);
        kwStatus = 0;
        ures_openDirectFillIn_nid_postfix(kwFill, "slice8pkg", kwLocale, &kwStatus);
        Require(kwStatus == fileAccessErr,
            "ures_openDirectFillIn still rejects slash in raw item name");
        ures_close(kwFill);
    }

    {
        const std::string escapeAliasTarget = "../escape_alias";
        const std::string escapeParentTarget = "../escape_parent";
        const std::string oversizedAliasTarget(120u, 'a');
        static const std::vector<std::uint8_t> aliasPkgBytes = BuildCustomCommonPackage(
            "slice8aliaspkg",
            {
                {"root.res", BuildLocaleResB(true)},
                {"en.res", BuildLocaleResB(false)},
                {"fr.res", BuildAliasResB("en")},
                {"de.res", BuildAliasResB(escapeAliasTarget)},
                {"es.res", BuildAliasResB("de")},
                {"it.res", BuildAliasResB(oversizedAliasTarget)},
                {"ja.res", BuildAliasResB("ko")},
                {"ko.res", BuildAliasResB("ja")},
                {"pt_BR.res", BuildParentResB("en")},
                {"ru_RU.res", BuildParentResB(escapeParentTarget)},
            });
        std::int32_t regStatus = 0;
        udata_setAppData_nid_postfix("slice8aliaspkg", aliasPkgBytes.data(), &regStatus);
        Require(regStatus == 0, "udata_setAppData slice8aliaspkg status=" + std::to_string(regStatus));

        std::int32_t okStatus = 0;
        UResourceBundle* okAlias = ures_openDirect_nid_postfix("slice8aliaspkg", "fr", &okStatus);
        Require(okAlias != nullptr && okStatus == 0,
            "valid in-package %%ALIAS opens status=" + std::to_string(okStatus));
        std::int32_t okLen = 0;
        const char16_t* okGreeting = ures_getStringByKey(okAlias, "greeting", &okLen, &okStatus);
        Require(okGreeting != nullptr && okStatus == 0 && Utf16ToAscii(okGreeting, okLen) == "Hello",
            "valid in-package %%ALIAS reads target bundle");
        ures_close(okAlias);

        okStatus = 0;
        UResourceBundle* okParent = ures_open("slice8aliaspkg", "pt_BR", &okStatus);
        Require(okParent != nullptr && okStatus == 0,
            "valid in-package %%Parent opens status=" + std::to_string(okStatus));
        okLen = 0;
        const char16_t* parentGreeting = ures_getStringByKey(okParent, "greeting", &okLen, &okStatus);
        Require(parentGreeting != nullptr && U_SUCCESS(static_cast<UErrorCode>(okStatus)) &&
                Utf16ToAscii(parentGreeting, okLen) == "Hello",
            "valid in-package %%Parent falls back to en");
        ures_close(okParent);

        auto verifyAliasRejected = [](const char* item, std::int32_t expectedStatus, const std::string& label) {
            std::int32_t st = 0;
            UResourceBundle* direct = ures_openDirect_nid_postfix("slice8aliaspkg", item, &st);
            Require(direct == nullptr && st == expectedStatus, "ures_openDirect rejects " + label);

            st = 0;
            UResourceBundle* opened = ures_open("slice8aliaspkg", item, &st);
            Require(opened == nullptr && st == expectedStatus, "ures_open rejects " + label);

            st = 0;
            UResourceBundle* noDef = ures_openNoDefault_nid_postfix("slice8aliaspkg", item, &st);
            Require(noDef == nullptr && st == expectedStatus, "ures_openNoDefault rejects " + label);

            alignas(8) std::array<std::uint8_t, 200> fillBuf{};
            auto* fill = reinterpret_cast<UResourceBundle*>(fillBuf.data());
            ures_initStackObject_nid_postfix(fill);
            st = 0;
            ures_openDirectFillIn_nid_postfix(fill, "slice8aliaspkg", item, &st);
            Require(st == expectedStatus, "ures_openDirectFillIn rejects " + label);
            ures_close(fill);

            ures_initStackObject_nid_postfix(fill);
            st = 0;
            ures_openFillIn_nid_postfix(fill, "slice8aliaspkg", item, &st);
            Require(st == expectedStatus, "ures_openFillIn rejects " + label);
            ures_close(fill);
        };

        const auto invalidFmtErr = static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR);
        const auto tooManyAliasesErr = static_cast<std::int32_t>(U_TOO_MANY_ALIASES_ERROR);
        verifyAliasRejected("de", fileAccessErr, "out-of-package %%ALIAS");
        verifyAliasRejected("es", fileAccessErr, "multi-hop out-of-package %%ALIAS");
        verifyAliasRejected("ru_RU", fileAccessErr, "out-of-package %%Parent");
        verifyAliasRejected("it", invalidFmtErr, "oversized %%ALIAS");
        verifyAliasRejected("ja", tooManyAliasesErr, "cyclic %%ALIAS");
    }

    {
        std::filesystem::path guestRootHost;
        Require(ResolvePathInDirectoryError_nid_no_patch(nullptr, "/", guestRootHost) == 0,
            "resolve guest root for resource-level alias secondary package tests");
        const std::filesystem::path admittedDatPath = guestRootHost / "slice8sec_admitted.dat";
        const std::filesystem::path chainDatPath = guestRootHost / "slice8sec_chain.dat";
        const std::filesystem::path outsideDatPath = hostTempRoot / "slice8sec_outside.dat";
        struct CleanupFiles {
            std::filesystem::path a;
            std::filesystem::path b;
            ~CleanupFiles() {
                std::error_code ec;
                std::filesystem::remove(a, ec);
                std::filesystem::remove(b, ec);
            }
        } cleanupDatFiles{admittedDatPath, chainDatPath};

        const auto admittedPkgBytes = BuildCommonPackage("slice8sec_admitted");
        {
            std::ofstream out(admittedDatPath, std::ios::binary);
            out.write(reinterpret_cast<const char*>(admittedPkgBytes.data()),
                static_cast<std::streamsize>(admittedPkgBytes.size()));
            Require(out.good(), "write admitted secondary .dat inside guest root");
        }

        const auto chainPkgBytes = BuildCustomCommonPackage(
            "slice8sec_chain",
            {
                {"root.res", BuildLocaleResB(true)},
                {"en.res", BuildResourceAliasResB("ext", "/unadmitted_tertiary/en/greeting")},
            });
        {
            std::ofstream out(chainDatPath, std::ios::binary);
            out.write(reinterpret_cast<const char*>(chainPkgBytes.data()),
                static_cast<std::streamsize>(chainPkgBytes.size()));
            Require(out.good(), "write chaining secondary .dat inside guest root");
        }

        const auto outsidePkgBytes = BuildCommonPackage("slice8sec_outside");
        {
            std::ofstream out(outsideDatPath, std::ios::binary);
            out.write(reinterpret_cast<const char*>(outsidePkgBytes.data()),
                static_cast<std::streamsize>(outsidePkgBytes.size()));
            Require(out.good(), "write unadmitted secondary .dat outside guest root");
        }

        static const std::vector<std::uint8_t> resAliasPkgBytes = BuildCustomCommonPackage(
            "slice8resaliaspkg",
            {
                {"root.res", BuildLocaleResB(true)},
                {"en.res", BuildResourceAliasResB("ext", "/slice8sec_outside/en/greeting")},
                {"de.res", BuildResourceAliasResB("ext", "/unadmitted_secondary/en/greeting", true)},
                {"fr.res", BuildResourceAliasResB("ext", "/slice8sec_admitted/en/greeting")},
                {"es.res", BuildResourceAliasResB("ext", "/slice8sec_chain/en/ext")},
                {"it.res", BuildResourceAliasResB("ext", "/slice8sec_admitted/../escape/greeting")},
                {"pt.res", BuildResourceAliasResB("ext", "/bad:pkg/en/greeting")},
            });
        std::int32_t regStatus = 0;
        udata_setAppData_nid_postfix("slice8resaliaspkg", resAliasPkgBytes.data(), &regStatus);
        Require(regStatus == 0, "udata_setAppData slice8resaliaspkg status=" + std::to_string(regStatus));

        auto verifyResAliasRejected = [](const char* item, const std::string& label) {
            std::int32_t st = 0;
            UResourceBundle* direct = ures_openDirect_nid_postfix("slice8resaliaspkg", item, &st);
            Require(direct == nullptr && st == fileAccessErr, "ures_openDirect rejects " + label);

            st = 0;
            UResourceBundle* opened = ures_open("slice8resaliaspkg", item, &st);
            Require(opened == nullptr && st == fileAccessErr, "ures_open rejects " + label);

            st = 0;
            UResourceBundle* noDef = ures_openNoDefault_nid_postfix("slice8resaliaspkg", item, &st);
            Require(noDef == nullptr && st == fileAccessErr, "ures_openNoDefault rejects " + label);

            alignas(8) std::array<std::uint8_t, 200> fillBuf{};
            auto* fill = reinterpret_cast<UResourceBundle*>(fillBuf.data());
            ures_initStackObject_nid_postfix(fill);
            st = 0;
            ures_openDirectFillIn_nid_postfix(fill, "slice8resaliaspkg", item, &st);
            Require(st == fileAccessErr, "ures_openDirectFillIn rejects " + label);
            ures_close(fill);

            ures_initStackObject_nid_postfix(fill);
            st = 0;
            ures_openFillIn_nid_postfix(fill, "slice8resaliaspkg", item, &st);
            Require(st == fileAccessErr, "ures_openFillIn rejects " + label);
            ures_close(fill);
        };

        verifyResAliasRejected("en", "resource-level alias to unadmitted secondary package");
        verifyResAliasRejected("de", "nested array resource-level alias to unadmitted secondary package");
        verifyResAliasRejected("es", "transitive resource-level alias to unadmitted tertiary package");
        verifyResAliasRejected("it", "resource-level alias with traversal locale");
        verifyResAliasRejected("pt", "resource-level alias with unsafe package characters");

        std::int32_t okStatus = 0;
        UResourceBundle* admittedAlias = ures_openDirect_nid_postfix("slice8resaliaspkg", "fr", &okStatus);
        Require(admittedAlias != nullptr && okStatus == 0,
            "resource-level alias to admitted guest-root .dat opens status=" + std::to_string(okStatus));
        std::int32_t extLen = 0;
        const char16_t* extStr = ures_getStringByKey(admittedAlias, "ext", &extLen, &okStatus);
        Require(extStr != nullptr && okStatus == 0 && Utf16ToAscii(extStr, extLen) == "Hello",
            "resource-level alias resolves string from admitted guest-root .dat");
        ures_close(admittedAlias);

        std::int32_t findStatus = 0;
        UResourceBundle* badFound = ures_findResource_nid_postfix("/slice8sec_outside/en/greeting", nullptr, &findStatus);
        Require(badFound == nullptr && findStatus > 0, "ures_findResource rejects unadmitted secondary package");

        findStatus = 0;
        UResourceBundle* goodFound = ures_findResource_nid_postfix("/slice8sec_admitted/en/greeting", nullptr, &findStatus);
        Require(goodFound != nullptr && findStatus == 0,
            "ures_findResource opens admitted guest-root .dat status=" + std::to_string(findStatus));
        std::int32_t foundLen = 0;
        const char16_t* foundStr = ures_getString_nid_postfix(goodFound, &foundLen, &findStatus);
        Require(foundStr != nullptr && findStatus == 0 && Utf16ToAscii(foundStr, foundLen) == "Hello",
            "ures_findResource reads string from admitted guest-root .dat");
        ures_close(goodFound);
    }

    {
        auto buildGreetingResB = [](std::string_view greeting) {
            std::vector<std::uint8_t> bytes(512, 0);
            PutHeader(bytes, 0, "ResB");
            const std::size_t root = HeaderSize;
            std::size_t cursor = root + 4;
            const auto kGreeting = PutKey(bytes, root, cursor, "greeting");
            cursor = Align4(cursor);
            const std::uint32_t rGreeting = PutStringResource(bytes, root, cursor, greeting, TypeString);
            cursor = Align4(cursor);
            const std::size_t tableStart = cursor;
            Put16(bytes, cursor, 1);
            Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kGreeting));
            cursor += 4;
            Put32(bytes, cursor, rGreeting);
            cursor += 4;
            Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
            bytes.resize(Align4(cursor));
            return bytes;
        };

        const auto appBytes = BuildCustomCommonPackage(
            "slice8clash",
            {{"en.res", buildGreetingResB("FromAppData")}, {"root.res", buildGreetingResB("RootApp")}});
        const auto dirABytes = BuildCustomCommonPackage(
            "slice8clash",
            {{"en.res", buildGreetingResB("FromDirA")}, {"root.res", buildGreetingResB("RootA")}});
        const auto dirBBytes = BuildCustomCommonPackage(
            "slice8clash",
            {{"en.res", buildGreetingResB("FromDirB")}, {"root.res", buildGreetingResB("RootB")}});
        const auto dirAUpdatedBytes = BuildCustomCommonPackage(
            "slice8clash",
            {{"en.res", buildGreetingResB("FromDirAUpdated")}, {"root.res", buildGreetingResB("RootA2")}});

        static std::vector<std::uint8_t> persistentAppBytes = appBytes;
        std::int32_t regStatus = 0;
        udata_setAppData_nid_postfix("slice8clash", persistentAppBytes.data(), &regStatus);
        Require(regStatus == 0, "udata_setAppData slice8clash");

        std::filesystem::path guestRoot;
        Require(ResolvePathInDirectoryError_nid_no_patch(nullptr, ".", guestRoot) == 0, "resolve guest cwd");
        std::string uniqueDirName;
        std::filesystem::path uniqueRoot;
        bool createdUniqueRoot = false;
        const auto pidToken =
#ifdef _WIN32
            static_cast<unsigned long long>(GetCurrentProcessId());
#else
            static_cast<unsigned long long>(getpid());
#endif
        for (int attempt = 0; attempt < 128; ++attempt) {
            uniqueDirName = "slice8_fixture_" + std::to_string(pidToken) + "_" + std::to_string(attempt);
            uniqueRoot = guestRoot / uniqueDirName;
            std::error_code createEc;
            if (std::filesystem::create_directory(uniqueRoot, createEc) && !createEc) {
                createdUniqueRoot = true;
                break;
            }
        }
        Require(createdUniqueRoot, "exclusively create unique fixture parent directory");
        struct DirGuard {
            std::filesystem::path root;
            ~DirGuard() {
                std::error_code ec;
                std::filesystem::remove_all(root, ec);
            }
        } dirGuard{uniqueRoot};

        const auto dirA = uniqueRoot / "a";
        const auto dirB = uniqueRoot / "b";
        const auto dirReserved = uniqueRoot / "reserved";
        Require(std::filesystem::create_directory(dirA), "create dirA");
        Require(std::filesystem::create_directory(dirB), "create dirB");
        Require(std::filesystem::create_directory(dirReserved), "create dirReserved");

        auto writeFile = [](const std::filesystem::path& p, const std::vector<std::uint8_t>& data) {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
            Require(out.good(), "write test .dat file");
        };
        writeFile(dirA / "slice8clash.dat", dirABytes);
        writeFile(dirB / "slice8clash.dat", dirBBytes);

        auto openGreeting = [](const char* pkg) -> std::string {
            std::int32_t st = 0;
            UResourceBundle* b = ures_open(pkg, "en", &st);
            Require(b != nullptr && st == 0, std::string("ures_open ") + pkg + " status=" + std::to_string(st));
            std::int32_t len = 0;
            const char16_t* s = ures_getStringByKey(b, "greeting", &len, &st);
            Require(s != nullptr && st == 0, std::string("ures_getStringByKey ") + pkg);
            const std::string text = Utf16ToAscii(s, len);
            ures_close(b);
            return text;
        };

        const std::string pkgA = uniqueDirName + "/a/slice8clash";
        const std::string pkgB = uniqueDirName + "/b/slice8clash";
        Require(openGreeting("slice8clash") == "FromAppData", "bare name selects AppData package");
        Require(openGreeting(pkgA.c_str()) == "FromDirA", "dirA path selects dirA bytes despite AppData clash");
        Require(openGreeting(pkgB.c_str()) == "FromDirB", "dirB path selects dirB bytes despite same basename");

        writeFile(dirA / "slice8clash.dat", dirAUpdatedBytes);
        Require(openGreeting(pkgA.c_str()) == "FromDirAUpdated",
            "reopening modified .dat selects updated bytes");

        {
            const Icu::ScopedRetainedDatBudgetForTest tightBudget(dirABytes.size() * 2u + 512u);
            const auto budgetBytes1 = BuildCustomCommonPackage(
                "slice8budget",
                {{"en.res", buildGreetingResB("BudgetOne")}, {"root.res", buildGreetingResB("BudgetRoot1")}});
            const auto budgetBytes2 = BuildCustomCommonPackage(
                "slice8budget",
                {{"en.res", buildGreetingResB("BudgetTwo")}, {"root.res", buildGreetingResB("BudgetRoot2")}});
            const auto budgetPath = dirA / "slice8budget.dat";
            const std::string budgetPkg = uniqueDirName + "/a/slice8budget";
            writeFile(budgetPath, budgetBytes1);
            Require(openGreeting(budgetPkg.c_str()) == "BudgetOne", "first budget package opens within budget");
            Require(openGreeting(budgetPkg.c_str()) == "BudgetOne", "identical bytes reuse cache without consuming budget");
            writeFile(budgetPath, budgetBytes2);
            std::int32_t budgetStatus = 0;
            UResourceBundle* overBudget = ures_open(budgetPkg.c_str(), "en", &budgetStatus);
            Require(overBudget == nullptr && budgetStatus == static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR),
                "reopening changed package beyond retained-byte budget returns U_MEMORY_ALLOCATION_ERROR");
        }

        {
            std::vector<std::uint8_t> aliasedToc(HeaderSize + 4u + 16u * 8u + 128u, 0u);
            PutHeader(aliasedToc, 0, "CmnD");
            const std::size_t toc = HeaderSize;
            constexpr std::uint32_t entryCount = 16u;
            Put32(aliasedToc, toc, entryCount);
            const std::uint32_t sharedNameOffset = 4u + entryCount * 8u;
            const std::string longName = "slice8aliasbomb/" + std::string(96u, 'x') + ".res";
            std::memcpy(aliasedToc.data() + toc + sharedNameOffset, longName.data(), longName.size() + 1u);
            const std::uint32_t dataOff = static_cast<std::uint32_t>(sharedNameOffset + longName.size() + 1u);
            for (std::uint32_t i = 0; i < entryCount; ++i) {
                Put32(aliasedToc, toc + 4u + i * 8u, sharedNameOffset);
                Put32(aliasedToc, toc + 8u + i * 8u, dataOff);
            }
            writeFile(dirA / "slice8aliasbomb.dat", aliasedToc);
            std::int32_t bombStatus = 0;
            const std::string bombPkg = uniqueDirName + "/a/slice8aliasbomb";
            UResourceBundle* bombBundle = ures_open(bombPkg.c_str(), "en", &bombStatus);
            Require(bombBundle == nullptr && bombStatus == static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR),
                "aliased TOC names exceeding cumulative budget are rejected");
        }

        {
            const auto internalAliasPkg = BuildCustomCommonPackage(
                "slice8internalalias",
                {{"en.res", BuildResourceAliasResB("ext", "/__anyps5_dat_1/en/greeting")},
                 {"root.res", buildGreetingResB("InternalAliasRoot")}});
            static std::vector<std::uint8_t> persistentInternalAlias = internalAliasPkg;
            std::int32_t regInternalAlias = 0;
            udata_setAppData_nid_postfix("slice8internalalias", persistentInternalAlias.data(), &regInternalAlias);
            Require(regInternalAlias == 0, "udata_setAppData slice8internalalias");
            std::int32_t stInternalAlias = 0;
            UResourceBundle* internalAliasBundle = ures_openDirect_nid_postfix("slice8internalalias", "en", &stInternalAlias);
            Require(internalAliasBundle == nullptr && stInternalAlias == fileAccessErr,
                "alias targeting reserved internal package name is rejected");
        }

        const auto icuNativeDat = BuildCustomCommonPackage(
            U_ICUDATA_NAME,
            {{"en.res", buildGreetingResB("SpoofedIcu")}, {"root.res", buildGreetingResB("SpoofedRoot")}});
        const auto icu68Dat = BuildCustomCommonPackage(
            "icudt68l",
            {{"en.res", buildGreetingResB("Spoofed68")}, {"root.res", buildGreetingResB("Spoofed68Root")}});
        const auto icuAliasDat = BuildCustomCommonPackage(
            "ICUDATA",
            {{"en.res", buildGreetingResB("SpoofedAlias")}, {"root.res", buildGreetingResB("SpoofedAliasRoot")}});
        writeFile(dirReserved / (std::string(U_ICUDATA_NAME) + ".dat"), icuNativeDat);
        writeFile(dirReserved / "icudt68l.dat", icu68Dat);
        writeFile(dirReserved / "ICUDATA.dat", icuAliasDat);

        const std::string reservedPrefix = uniqueDirName + "/reserved/";
        const std::vector<std::string> reservedPaths = {
            reservedPrefix + U_ICUDATA_NAME,
            reservedPrefix + U_ICUDATA_NAME + ".dat",
            reservedPrefix + U_ICUDATA_NAME + "-coll",
            reservedPrefix + "icudt68l",
            reservedPrefix + "icudt68l.dat",
            reservedPrefix + "ICUDATA",
            reservedPrefix + "ICUDATA.dat",
        };
        for (const auto& reservedPkg : reservedPaths) {
            std::int32_t st = 0;
            UResourceBundle* b = ures_open(reservedPkg.c_str(), "en", &st);
            Require(b == nullptr && st == fileAccessErr,
                "ures_open refuses reserved ICU data basename on file route: " + reservedPkg);
            st = 0;
            UResourceBundle* d = ures_openDirect_nid_postfix(reservedPkg.c_str(), "en", &st);
            Require(d == nullptr && st == fileAccessErr,
                "ures_openDirect refuses reserved ICU data basename on file route: " + reservedPkg);
        }

        std::unordered_set<UResourceBundle*> seenHandles;
        for (int i = 0; i < 64; ++i) {
            std::int32_t st = 0;
            UResourceBundle* h = ures_open("slice8pkg", "en", &st);
            Require(h != nullptr && st == 0, "generational handle open");
            Require(seenHandles.insert(h).second, "closed heap handle must never be reused");
            ures_close(h);
        }
        std::int32_t hSt = 0;
        UResourceBundle* firstHandle = ures_open("slice8pkg", "en", &hSt);
        Require(firstHandle != nullptr && hSt == 0, "open firstHandle");
        ures_close(firstHandle);
        UResourceBundle* secondHandle = ures_open("slice8pkg", "en", &hSt);
        Require(secondHandle != nullptr && hSt == 0 && secondHandle != firstHandle, "open distinct secondHandle");
        Require(Throws([&] { ures_close(firstHandle); }), "stale second close of firstHandle must throw");
        Require(Throws([&] {
            std::int32_t locSt = 0;
            static_cast<void>(ures_getLocale_nid_postfix(firstHandle, &locSt));
        }), "stale heap handle rejected by ures_getLocale");
        std::int32_t gLen = 0;
        const char16_t* stillAlive = ures_getStringByKey(secondHandle, "greeting", &gLen, &hSt);
        Require(stillAlive != nullptr && hSt == 0 && Utf16ToAscii(stillAlive, gLen) == "Hello",
            "secondHandle remains valid after stale close of firstHandle");
        ures_close(secondHandle);

        auto buildTwoAliasResB = [](std::string_view key1, std::string_view target1,
                                    std::string_view key2, std::string_view target2) {
            std::vector<std::uint8_t> bytes(512u + key1.size() + key2.size() + (target1.size() + target2.size()) * 2u, 0);
            PutHeader(bytes, 0, "ResB");
            const std::size_t root = HeaderSize;
            std::size_t cursor = root + 4;
            const auto k1 = PutKey(bytes, root, cursor, key1);
            const auto k2 = PutKey(bytes, root, cursor, key2);
            cursor = Align4(cursor);
            const std::uint32_t r1 = PutStringResource(bytes, root, cursor, target1, TypeAlias);
            const std::uint32_t r2 = PutStringResource(bytes, root, cursor, target2, TypeAlias);
            cursor = Align4(cursor);
            const std::size_t tableStart = cursor;
            Put16(bytes, cursor, 2);
            Put16(bytes, cursor + 2, static_cast<std::uint16_t>(k1));
            Put16(bytes, cursor + 4, static_cast<std::uint16_t>(k2));
            Put16(bytes, cursor + 6, 0);
            cursor += 8;
            Put32(bytes, cursor, r1);
            Put32(bytes, cursor + 4, r2);
            cursor += 8;
            Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
            bytes.resize(Align4(cursor));
            return bytes;
        };

        const auto stagedSecPath = guestRoot / "slice8_staged_sec.dat";
        const auto transSecPath = guestRoot / "slice8_trans_sec.dat";
        const auto truncAliasPath = guestRoot / "slice8_trunc_alias.dat";
        struct ExtraFileGuard {
            std::filesystem::path f1;
            std::filesystem::path f2;
            std::filesystem::path f3;
            ~ExtraFileGuard() {
                std::error_code ec;
                std::filesystem::remove(f1, ec);
                std::filesystem::remove(f2, ec);
                std::filesystem::remove(f3, ec);
            }
        } extraGuard{stagedSecPath, transSecPath, truncAliasPath};

        const auto stagedSecV1 = BuildCustomCommonPackage(
            "slice8_staged_sec",
            {{"en.res", buildGreetingResB("StagedV1")}, {"root.res", buildGreetingResB("StagedRootV1")}});
        const auto stagedSecV2 = BuildCustomCommonPackage(
            "slice8_staged_sec",
            {{"en.res", buildGreetingResB("StagedV2")}, {"root.res", buildGreetingResB("StagedRootV2")}});
        writeFile(stagedSecPath, stagedSecV1);

        const auto rejectedPrimaryDat = BuildCustomCommonPackage(
            "slice8_rejected_primary",
            {{"en.res", buildTwoAliasResB("a1", "/slice8_staged_sec/en/greeting", "a2", "/slice8_missing_sec/en/greeting")},
             {"root.res", buildGreetingResB("PrimaryRoot")}});
        writeFile(dirA / "slice8_rejected_primary.dat", rejectedPrimaryDat);

        {
            std::int32_t st = 0;
            const std::string rejectedPrimaryPkg = uniqueDirName + "/a/slice8_rejected_primary";
            UResourceBundle* rejected = ures_open(rejectedPrimaryPkg.c_str(), "en", &st);
            Require(rejected == nullptr && st == fileAccessErr,
                "rejected multi-alias bundle open fails with U_FILE_ACCESS_ERROR");
            UErrorCode nativeErr = U_ZERO_ERROR;
            UDataMemory* nativeMem = udata_open("slice8_staged_sec", "res", "en", &nativeErr);
            if (nativeMem) udata_close(nativeMem);
            Require(nativeMem == nullptr && U_FAILURE(nativeErr),
                "rejected multi-alias open must not leave first secondary package registered in ICU");
        }

        const auto transSecDat = BuildCustomCommonPackage(
            "slice8_trans_sec",
            {{"en.res", BuildResourceAliasResB("badlink", "/slice8_missing_sec/en/greeting")},
             {"root.res", buildGreetingResB("TransRoot")}});
        writeFile(transSecPath, transSecDat);
        const auto transPrimaryDat = BuildCustomCommonPackage(
            "slice8_trans_primary",
            {{"en.res", BuildResourceAliasResB("link", "/slice8_trans_sec/en/badlink")},
             {"root.res", buildGreetingResB("TransPrimaryRoot")}});
        writeFile(dirA / "slice8_trans_primary.dat", transPrimaryDat);

        {
            std::int32_t st = 0;
            const std::string transPrimaryPkg = uniqueDirName + "/a/slice8_trans_primary";
            UResourceBundle* rejected = ures_open(transPrimaryPkg.c_str(), "en", &st);
            Require(rejected == nullptr && st == fileAccessErr,
                "rejected transitive-alias bundle open fails with U_FILE_ACCESS_ERROR");
            UErrorCode nativeErr = U_ZERO_ERROR;
            UDataMemory* nativeMem = udata_open("slice8_trans_sec", "res", "en", &nativeErr);
            if (nativeMem) udata_close(nativeMem);
            Require(nativeMem == nullptr && U_FAILURE(nativeErr),
                "rejected transitive-alias open must not leave intermediate secondary package registered in ICU");
        }

        writeFile(stagedSecPath, stagedSecV2);
        const auto validPrimaryDat = BuildCustomCommonPackage(
            "slice8_valid_primary",
            {{"en.res", BuildResourceAliasResB("link", "/slice8_staged_sec/en/greeting")},
             {"root.res", buildGreetingResB("ValidPrimaryRoot")}});
        writeFile(dirA / "slice8_valid_primary.dat", validPrimaryDat);

        {
            std::int32_t st = 0;
            const std::string validPrimaryPkg = uniqueDirName + "/a/slice8_valid_primary";
            UResourceBundle* valid = ures_open(validPrimaryPkg.c_str(), "en", &st);
            Require(valid != nullptr && st == 0,
                "subsequent valid open with updated secondary package bytes succeeds after earlier rejected open");
            std::int32_t linkLen = 0;
            const char16_t* linkStr = ures_getStringByKey(valid, "link", &linkLen, &st);
            Require(linkStr != nullptr && st == 0 && Utf16ToAscii(linkStr, linkLen) == "StagedV2",
                "subsequent valid open binds to V2 secondary package bytes");
            ures_close(valid);
        }

        const std::vector<std::uint8_t> trunc4 = {0x20, 0x00, 0xda, 0x27};
        const std::vector<std::uint8_t> trunc12 = {0x20, 0x00, 0xda, 0x27, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00};
        std::vector<std::uint8_t> truncHdr(24, 0);
        Put16(truncHdr, 0, 64);
        truncHdr[2] = 0xda;
        truncHdr[3] = 0x27;
        Put16(truncHdr, 4, 20);
        truncHdr[8] = U_IS_BIG_ENDIAN;
        truncHdr[9] = U_CHARSET_FAMILY;
        truncHdr[10] = U_SIZEOF_UCHAR;
        std::memcpy(truncHdr.data() + 12, "CmnD", 4);
        truncHdr[16] = 1;
        std::vector<std::uint8_t> truncToc(34, 0);
        PutHeader(truncToc, 0, "CmnD");

        writeFile(dirA / "slice8_trunc_4.dat", trunc4);
        writeFile(dirA / "slice8_trunc_12.dat", trunc12);
        writeFile(dirA / "slice8_trunc_hdr.dat", truncHdr);
        writeFile(dirA / "slice8_trunc_toc.dat", truncToc);
        writeFile(truncAliasPath, trunc12);

        const std::string dirAPrefix = uniqueDirName + "/a/";
        const std::vector<std::string> truncatedPackages = {
            dirAPrefix + "slice8_trunc_4",
            dirAPrefix + "slice8_trunc_12",
            dirAPrefix + "slice8_trunc_hdr",
            dirAPrefix + "slice8_trunc_toc",
        };
        const auto invalidFmtErr = static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR);
        for (const auto& truncPkg : truncatedPackages) {
            std::int32_t st = 0;
            UResourceBundle* b = ures_open(truncPkg.c_str(), "en", &st);
            Require(b == nullptr && st == invalidFmtErr,
                "ures_open cleanly rejects truncated .dat file: " + truncPkg);
            st = 0;
            UResourceBundle* d = ures_openDirect_nid_postfix(truncPkg.c_str(), "en", &st);
            Require(d == nullptr && st == invalidFmtErr,
                "ures_openDirect cleanly rejects truncated .dat file: " + truncPkg);
        }

        const auto refTruncAliasDat = BuildCustomCommonPackage(
            "slice8_ref_trunc_alias",
            {{"en.res", BuildResourceAliasResB("link", "/slice8_trunc_alias/en/greeting")},
             {"root.res", buildGreetingResB("RefTruncRoot")}});
        writeFile(dirA / "slice8_ref_trunc_alias.dat", refTruncAliasDat);
        {
            std::int32_t st = 0;
            const std::string refTruncAliasPkg = uniqueDirName + "/a/slice8_ref_trunc_alias";
            UResourceBundle* b = ures_open(refTruncAliasPkg.c_str(), "en", &st);
            Require(b == nullptr && st == fileAccessErr,
                "ures_open cleanly rejects truncated secondary alias .dat file");
        }

        {
            auto buildFuncEqResB = [](std::string_view defaultVal) {
                std::vector<std::uint8_t> bytes(512, 0);
                PutHeader(bytes, 0, "ResB");
                const std::size_t root = HeaderSize;
                std::size_t cursor = root + 4;
                const auto kCal = PutKey(bytes, root, cursor, "calendar");
                const auto kDef = PutKey(bytes, root, cursor, "default");
                const auto kVal = PutKey(bytes, root, cursor, defaultVal);
                cursor = Align4(cursor);
                const std::uint32_t rDef = PutStringResource(bytes, root, cursor, defaultVal, TypeString);
                const std::uint32_t rVal = PutStringResource(bytes, root, cursor, "ok", TypeString);
                cursor = Align4(cursor);
                const std::size_t subStart = cursor;
                Put16(bytes, cursor, 2);
                Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kDef));
                Put16(bytes, cursor + 4, static_cast<std::uint16_t>(kVal));
                Put16(bytes, cursor + 6, 0);
                cursor += 8;
                Put32(bytes, cursor, rDef);
                Put32(bytes, cursor + 4, rVal);
                cursor += 8;
                const std::uint32_t rCal = (TypeTable << TypeShift) | static_cast<std::uint32_t>((subStart - root) / 4);
                cursor = Align4(cursor);
                const std::size_t tableStart = cursor;
                Put16(bytes, cursor, 1);
                Put16(bytes, cursor + 2, static_cast<std::uint16_t>(kCal));
                cursor += 4;
                Put32(bytes, cursor, rCal);
                cursor += 4;
                Put32(bytes, root, (TypeTable << TypeShift) | static_cast<std::uint32_t>((tableStart - root) / 4));
                bytes.resize(Align4(cursor));
                return bytes;
            };
            static std::vector<std::uint8_t> persistentFuncEq = BuildCustomCommonPackage(
                "slice8funceq",
                {{"de.res", buildFuncEqResB("german")}, {"root.res", buildFuncEqResB("gregorian")}});
            std::int32_t regFuncEq = 0;
            udata_setAppData_nid_postfix("slice8funceq", persistentFuncEq.data(), &regFuncEq);
            Require(regFuncEq == 0, "udata_setAppData slice8funceq");

            std::int32_t defStatus = 0;
            uloc_setDefault_nid_postfix("de_DE", &defStatus);
            Require(defStatus <= 0, "uloc_setDefault de_DE");
            struct ResetDefaultGuard {
                ~ResetDefaultGuard() {
                    std::int32_t st = 0;
                    uloc_setDefault_nid_postfix(nullptr, &st);
                }
            } resetDefaultGuard;

            std::array<char, 64> nullOut{};
            std::array<char, 64> emptyOut{};
            std::int32_t nullStatus = 0;
            std::int32_t emptyStatus = 0;
            const std::int32_t nullLen = ures_getFunctionalEquivalent_nid_postfix(
                nullOut.data(), static_cast<std::int32_t>(nullOut.size()),
                "slice8funceq", "calendar", "calendar", nullptr, nullptr, 0, &nullStatus);
            const std::int32_t emptyLen = ures_getFunctionalEquivalent_nid_postfix(
                emptyOut.data(), static_cast<std::int32_t>(emptyOut.size()),
                "slice8funceq", "calendar", "calendar", "", nullptr, 0, &emptyStatus);
            Require(nullStatus <= 0 && nullLen > 0, "ures_getFunctionalEquivalent null locid uses default");
            Require(emptyStatus <= 0 && emptyLen > 0, "ures_getFunctionalEquivalent empty locid succeeds");
            Require(std::string_view(nullOut.data()) == "de@calendar=german",
                "ures_getFunctionalEquivalent null locid resolves default locale de_DE");
            Require(std::string_view(emptyOut.data()) == "root@calendar=gregorian",
                "ures_getFunctionalEquivalent explicit empty locid resolves root locale");
        }
    }
}

struct KeyValue {
    std::int32_t key;
    std::int32_t order;
};

std::int32_t APS5_VABI AdversarialAlwaysLessComparator(const void*, const void*, const void*) {
    return -1;
}

std::int32_t APS5_VABI CompareKeyValue(const void* context, const void* left, const void* right) {
    const int sign = context ? *static_cast<const int*>(context) : 1;
    const auto* a = static_cast<const KeyValue*>(left);
    const auto* b = static_cast<const KeyValue*>(right);
    if (a->key < b->key) return -sign;
    if (a->key > b->key) return sign;
    return 0;
}

struct CharNameCollector {
    int count = 0;
};

struct GuestUSetAdder {
    USet* set;
    void (APS5_VABI* add)(USet*, std::int32_t);
    void (APS5_VABI* addRange)(USet*, std::int32_t, std::int32_t);
    void (APS5_VABI* addString)(USet*, const char16_t*, std::int32_t);
    void (APS5_VABI* remove)(USet*, std::int32_t);
    void (APS5_VABI* removeRange)(USet*, std::int32_t, std::int32_t);
};

static_assert(sizeof(GuestUSetAdder) == sizeof(USetAdder));

void APS5_VABI AdderAdd(USet* set, std::int32_t c) {
    static_cast<void>(c);
    reinterpret_cast<CharNameCollector*>(set)->count++;
}

void APS5_VABI AdderAddRange(USet* set, std::int32_t start, std::int32_t end) {
    reinterpret_cast<CharNameCollector*>(set)->count += static_cast<int>(end - start + 1);
}

void APS5_VABI AdderAddString(USet* set, const char16_t* s, std::int32_t length) {
    static_cast<void>(s);
    static_cast<void>(length);
    reinterpret_cast<CharNameCollector*>(set)->count++;
}

void APS5_VABI AdderRemove(USet* set, std::int32_t c) {
    static_cast<void>(set);
    static_cast<void>(c);
}

void APS5_VABI AdderRemoveRange(USet* set, std::int32_t start, std::int32_t end) {
    static_cast<void>(set);
    static_cast<void>(start);
    static_cast<void>(end);
}

void U_CALLCONV NativeAdderAdd(USet* set, UChar32 c) {
    static_cast<void>(c);
    reinterpret_cast<CharNameCollector*>(set)->count++;
}

void U_CALLCONV NativeAdderAddRange(USet* set, UChar32 start, UChar32 end) {
    reinterpret_cast<CharNameCollector*>(set)->count += static_cast<int>(end - start + 1);
}

void U_CALLCONV NativeAdderAddString(USet* set, const UChar* s, std::int32_t length) {
    static_cast<void>(s);
    static_cast<void>(length);
    reinterpret_cast<CharNameCollector*>(set)->count++;
}

void U_CALLCONV NativeAdderRemove(USet* set, UChar32 c) {
    static_cast<void>(set);
    static_cast<void>(c);
}

void U_CALLCONV NativeAdderRemoveRange(USet* set, UChar32 start, UChar32 end) {
    static_cast<void>(set);
    static_cast<void>(start);
    static_cast<void>(end);
}

void TestUprvExports() {
    Require(uprv_compareASCIIPropertyNames_nid_postfix("General_Category", "general-category") == 0, "compareASCIIPropertyNames eq");
    Require(uprv_compareASCIIPropertyNames_nid_postfix("General Category", "generalcategory") == 0, "compareASCIIPropertyNames space");
    Require(uprv_compareASCIIPropertyNames_nid_postfix("Alpha", "Beta") < 0, "compareASCIIPropertyNames lt");
    Require(uprv_compareASCIIPropertyNames_nid_postfix("Beta", "Alpha") > 0, "compareASCIIPropertyNames gt");

    std::int32_t status = 0;
    Icu::DataSwapper* swapper = udata_openSwapper_nid_postfix(U_IS_BIG_ENDIAN, U_ASCII_FAMILY, U_IS_BIG_ENDIAN, U_EBCDIC_FAMILY, &status);
    Require(swapper != nullptr && status == 0, "openSwapper ebcdic");
    const char ascii[] = "Hello-123";
    std::array<std::uint8_t, 9> ebcdic{};
    const std::int32_t swappedLen = uprv_ebcdicFromAscii_nid_postfix(reinterpret_cast<const UDataSwapper*>(swapper), ascii, 9, ebcdic.data(), &status);
    Require(status == 0 && swappedLen == 9, "uprv_ebcdicFromAscii len");
    const std::array<std::uint8_t, 9> expectedEbcdic{0xC8, 0x85, 0x93, 0x93, 0x96, 0x60, 0xF1, 0xF2, 0xF3};
    Require(ebcdic == expectedEbcdic, "uprv_ebcdicFromAscii bytes");
    udata_closeSwapper_nid_postfix(swapper);

    Require(uprv_getMaxCharNameLength_nid_postfix() >= 0, "uprv_getMaxCharNameLength");

    CharNameCollector collector{};
    GuestUSetAdder adder{};
    adder.set = reinterpret_cast<USet*>(&collector);
    adder.add = AdderAdd;
    adder.addRange = AdderAddRange;
    adder.addString = AdderAddString;
    adder.remove = AdderRemove;
    adder.removeRange = AdderRemoveRange;
    uprv_getCharNameCharacters_nid_postfix(reinterpret_cast<const USetAdder*>(&adder));
    CharNameCollector nativeCollector{};
    USetAdder nativeAdder{};
    nativeAdder.set = reinterpret_cast<USet*>(&nativeCollector);
    nativeAdder.add = NativeAdderAdd;
    nativeAdder.addRange = NativeAdderAddRange;
    nativeAdder.addString = NativeAdderAddString;
    nativeAdder.remove = NativeAdderRemove;
    nativeAdder.removeRange = NativeAdderRemoveRange;
    uprv_getCharNameCharacters(&nativeAdder);
    Require(collector.count == nativeCollector.count, "uprv_getCharNameCharacters matches native count");

    GuestUSetAdder nullAddAdder = adder;
    nullAddAdder.add = nullptr;
    Require(Throws([&] {
        uprv_getCharNameCharacters_nid_postfix(reinterpret_cast<const USetAdder*>(&nullAddAdder));
    }), "uprv_getCharNameCharacters rejects null add callback");

    std::array<char16_t, 16> numBuf{};
    const std::int32_t decLen = uprv_itou_nid_postfix(numBuf.data(), 16, 42, 10, 5);
    Require(decLen == 5 && Utf16ToAscii(numBuf.data(), decLen) == "00042", "uprv_itou dec");
    const std::int32_t hexLen = uprv_itou_nid_postfix(numBuf.data(), 16, 0xBEEFu, 16, 1);
    Require(hexLen == 4 && Utf16ToAscii(numBuf.data(), hexLen) == "BEEF", "uprv_itou hex");

    Require(uprv_pathIsAbsolute_nid_postfix("/usr/bin") != 0, "uprv_pathIsAbsolute abs");
    Require(uprv_pathIsAbsolute_nid_postfix("relative/path") == 0, "uprv_pathIsAbsolute rel");
    Require(uprv_pathIsAbsolute_nid_postfix("") == 0, "uprv_pathIsAbsolute empty");
    Require(uprv_pathIsAbsolute_nid_postfix(nullptr) == 0, "uprv_pathIsAbsolute null");

    std::array<KeyValue, 6> items{{{3, 0}, {1, 1}, {2, 2}, {1, 3}, {3, 4}, {2, 5}}};
    int ascending = 1;
    status = 0;
    uprv_sortArray_nid_postfix(items.data(), 6, sizeof(KeyValue), CompareKeyValue, &ascending, 1, &status);
    Require(status == 0, "uprv_sortArray stable status");
    Require(items[0].key == 1 && items[0].order == 1, "uprv_sortArray stable [0]");
    Require(items[1].key == 1 && items[1].order == 3, "uprv_sortArray stable [1]");
    Require(items[2].key == 2 && items[2].order == 2, "uprv_sortArray stable [2]");
    Require(items[3].key == 2 && items[3].order == 5, "uprv_sortArray stable [3]");
    Require(items[4].key == 3 && items[4].order == 0, "uprv_sortArray stable [4]");
    Require(items[5].key == 3 && items[5].order == 4, "uprv_sortArray stable [5]");

    int descending = -1;
    uprv_sortArray_nid_postfix(items.data(), 6, sizeof(KeyValue), CompareKeyValue, &descending, 0, &status);
    Require(status == 0 && items[0].key == 3 && items[5].key == 1, "uprv_sortArray unstable desc");

    std::int32_t comparatorErrorStatus = 0;
    std::array<KeyValue, 2> pairItems{{{2, 0}, {1, 1}}};
    auto setStatusComparator = +[](const void* ctx, const void* left, const void* right) APS5_VABI -> std::int32_t {
        *const_cast<std::int32_t*>(static_cast<const std::int32_t*>(ctx)) =
            static_cast<std::int32_t>(U_INTERNAL_PROGRAM_ERROR);
        const auto* a = static_cast<const KeyValue*>(left);
        const auto* b = static_cast<const KeyValue*>(right);
        return (a->key < b->key) ? -1 : (a->key > b->key ? 1 : 0);
    };
    uprv_sortArray_nid_postfix(
        pairItems.data(), 2, sizeof(KeyValue), setStatusComparator, &comparatorErrorStatus, 0, &comparatorErrorStatus);
    Require(comparatorErrorStatus == static_cast<std::int32_t>(U_INTERNAL_PROGRAM_ERROR),
        "uprv_sortArray preserves comparator-written caller status");

    std::array<KeyValue, 5> sorted{{{10, 0}, {20, 1}, {20, 2}, {30, 3}, {50, 4}}};
    KeyValue target20{20, 0};
    KeyValue target10{10, 0};
    KeyValue target25{25, 0};
    Require(uprv_stableBinarySearch_nid_postfix(reinterpret_cast<char*>(sorted.data()), 5, &target20, sizeof(KeyValue), CompareKeyValue, &ascending) == 2, "uprv_stableBinarySearch dup");
    Require(uprv_stableBinarySearch_nid_postfix(reinterpret_cast<char*>(sorted.data()), 5, &target10, sizeof(KeyValue), CompareKeyValue, &ascending) == 0, "uprv_stableBinarySearch first");
    Require(uprv_stableBinarySearch_nid_postfix(reinterpret_cast<char*>(sorted.data()), 5, &target25, sizeof(KeyValue), CompareKeyValue, &ascending) < 0, "uprv_stableBinarySearch missing");
    Require(uprv_stableBinarySearch_nid_postfix(reinterpret_cast<char*>(sorted.data()), 0, &target10, sizeof(KeyValue), CompareKeyValue, &ascending) == -1, "uprv_stableBinarySearch empty");

    std::int32_t overflowStatus = 0;
    uprv_sortArray_nid_postfix(items.data(), 3, 1073741824, CompareKeyValue, &ascending, 0, &overflowStatus);
    Require(overflowStatus == static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR), "uprv_sortArray rejects int32 overflow");
    bool threwOverflow = false;
    try {
        static_cast<void>(uprv_stableBinarySearch_nid_postfix(
            reinterpret_cast<char*>(sorted.data()), 131072, &target20, 32768, CompareKeyValue, &ascending));
    } catch (const std::invalid_argument& ex) {
        threwOverflow = std::string_view(ex.what()).find("overflowing search size") != std::string_view::npos;
    }
    Require(threwOverflow, "uprv_stableBinarySearch rejects int32 overflow specifically");

    std::array<std::int32_t, 4> builtinInts{30, -5, 12, 0};
    std::int32_t builtinSortStatus = 0;
    uprv_sortArray_nid_postfix(
        builtinInts.data(), 4, sizeof(std::int32_t), uprv_int32Comparator_nid_postfix, nullptr, 1, &builtinSortStatus);
    Require(builtinSortStatus == 0 && builtinInts[0] == -5 && builtinInts[3] == 30,
        "uprv_sortArray accepts builtin uprv_int32Comparator");
    std::int32_t searchInt = 12;
    Require(uprv_stableBinarySearch_nid_postfix(
                reinterpret_cast<char*>(builtinInts.data()),
                4,
                &searchInt,
                sizeof(std::int32_t),
                uprv_int32Comparator_nid_postfix,
                nullptr) == 2,
        "uprv_stableBinarySearch accepts builtin uprv_int32Comparator");

    std::array<std::uint32_t, 3> builtinU32{9u, 2u, 5u};
    builtinSortStatus = 0;
    uprv_sortArray_nid_postfix(
        builtinU32.data(), 3, sizeof(std::uint32_t), uprv_uint32Comparator_nid_postfix, nullptr, 0, &builtinSortStatus);
    Require(builtinSortStatus == 0 && builtinU32[0] == 2u && builtinU32[2] == 9u,
        "uprv_sortArray accepts builtin uprv_uint32Comparator");

    std::array<std::uint16_t, 3> builtinU16{7u, 1u, 4u};
    builtinSortStatus = 0;
    uprv_sortArray_nid_postfix(
        builtinU16.data(), 3, sizeof(std::uint16_t), uprv_uint16Comparator_nid_postfix, nullptr, 0, &builtinSortStatus);
    Require(builtinSortStatus == 0 && builtinU16[0] == 1u && builtinU16[2] == 7u,
        "uprv_sortArray accepts builtin uprv_uint16Comparator");

    using GuestCmp = std::int32_t (APS5_VABI*)(const void*, const void*, const void*);
    auto verifyComparatorRejected = [&](GuestCmp badCmp, const std::string& label) {
        std::int32_t st = 0;
        Require(ThrowsGuestFault([&] {
            uprv_sortArray_nid_postfix(items.data(), 6, sizeof(KeyValue), badCmp, &ascending, 1, &st);
        }), "uprv_sortArray rejects " + label);
        st = 0;
        Require(ThrowsGuestFault([&] {
            uprv_sortArray_nid_postfix(items.data(), 1, sizeof(KeyValue), badCmp, &ascending, 1, &st);
        }), "uprv_sortArray(len=1) rejects " + label);
        Require(ThrowsGuestFault([&] {
            static_cast<void>(uprv_stableBinarySearch_nid_postfix(
                reinterpret_cast<char*>(sorted.data()), 5, &target20, sizeof(KeyValue), badCmp, &ascending));
        }), "uprv_stableBinarySearch rejects " + label);
        Require(ThrowsGuestFault([&] {
            static_cast<void>(uprv_stableBinarySearch_nid_postfix(
                reinterpret_cast<char*>(sorted.data()), 0, &target20, sizeof(KeyValue), badCmp, &ascending));
        }), "uprv_stableBinarySearch(len=0) rejects " + label);
    };

    verifyComparatorRejected(reinterpret_cast<GuestCmp>(static_cast<std::uintptr_t>(1)), "non-executable comparator");
    verifyComparatorRejected(reinterpret_cast<GuestCmp>(&u_cleanup_nid_postfix), "host libSceIcu comparator");
    verifyComparatorRejected(reinterpret_cast<GuestCmp>(&GuestExecutableAddress_nid_no_patch), "host libc comparator");
    verifyComparatorRejected(reinterpret_cast<GuestCmp>(&std::free), "host C runtime comparator");
    {
        void* anonExec = nullptr;
#ifdef _WIN32
        anonExec = ::VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
        anonExec = ::mmap(nullptr, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (anonExec == MAP_FAILED) anonExec = nullptr;
#endif
        Require(anonExec != nullptr, "allocate anonymous executable mapping for comparator test");
        struct AnonGuard {
            void* ptr;
            ~AnonGuard() {
#ifdef _WIN32
                if (ptr) ::VirtualFree(ptr, 0, MEM_RELEASE);
#else
                if (ptr) ::munmap(ptr, 4096);
#endif
            }
        } anonGuard{anonExec};
        verifyComparatorRejected(reinterpret_cast<GuestCmp>(anonExec), "anonymous executable comparator");

        GuestUSetAdder badAdder = adder;
        badAdder.add = reinterpret_cast<void (APS5_VABI*)(USet*, std::int32_t)>(anonExec);
        Require(ThrowsGuestFault([&] {
            uprv_getCharNameCharacters_nid_postfix(reinterpret_cast<const USetAdder*>(&badAdder));
        }), "uprv_getCharNameCharacters rejects anonymous executable add callback");

        GuestUSetAdder hostRangeAdder = adder;
        hostRangeAdder.addRange = reinterpret_cast<void (APS5_VABI*)(USet*, std::int32_t, std::int32_t)>(&u_cleanup_nid_postfix);
        Require(ThrowsGuestFault([&] {
            uprv_getCharNameCharacters_nid_postfix(reinterpret_cast<const USetAdder*>(&hostRangeAdder));
        }), "uprv_getCharNameCharacters rejects host libSceIcu addRange callback");
    }

    {
        std::array<std::int32_t, 16> advValues{16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
        std::int32_t advStatus = 0;
        uprv_sortArray_nid_postfix(
            advValues.data(),
            static_cast<std::int32_t>(advValues.size()),
            static_cast<std::int32_t>(sizeof(std::int32_t)),
            AdversarialAlwaysLessComparator,
            nullptr,
            0,
            &advStatus);
        Require(advStatus == 0, "uprv_sortArray bounds-safe under adversarial unstable comparator");
        uprv_sortArray_nid_postfix(
            advValues.data(),
            static_cast<std::int32_t>(advValues.size()),
            static_cast<std::int32_t>(sizeof(std::int32_t)),
            AdversarialAlwaysLessComparator,
            nullptr,
            1,
            &advStatus);
        Require(advStatus == 0, "uprv_sortArray bounds-safe under adversarial stable comparator");

        std::array<std::uint16_t, 4> narrow{4, 3, 2, 1};
        std::int32_t narrowStatus = 0;
        uprv_sortArray_nid_postfix(
            narrow.data(),
            static_cast<std::int32_t>(narrow.size()),
            static_cast<std::int32_t>(sizeof(std::uint16_t)),
            uprv_int32Comparator_nid_postfix,
            nullptr,
            0,
            &narrowStatus);
        Require(narrowStatus == static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR),
            "uprv_sortArray rejects itemSize narrower than builtin comparator width");
        std::uint16_t needle = 2;
        Require(Throws([&] {
            static_cast<void>(uprv_stableBinarySearch_nid_postfix(
                reinterpret_cast<char*>(narrow.data()),
                static_cast<std::int32_t>(narrow.size()),
                &needle,
                static_cast<std::int32_t>(sizeof(std::uint16_t)),
                uprv_int32Comparator_nid_postfix,
                nullptr));
        }), "uprv_stableBinarySearch rejects itemSize narrower than builtin comparator width");
    }

    std::array<char16_t, 64> hugeCapBuf{};
    const std::int32_t hugeCapLen = uprv_itou_nid_postfix(hugeCapBuf.data(), 1000000000, 42u, 10u, 4);
    Require(hugeCapLen == 4 && Utf16ToAscii(hugeCapBuf.data(), hugeCapLen) == "0042",
        "uprv_itou bounds host buffer for huge capacity");

    Require(setenv_nid_postfix("TZ", "EST5", 1) == 0, "setenv TZ=EST5");
    uprv_tzset_nid_postfix();
    Require(uprv_timezone_nid_postfix() == 5 * 3600, "uprv_tzset applies guest TZ=EST5");
    Require(setenv_nid_postfix("TZ", "UTC0", 1) == 0, "setenv TZ=UTC0");
    uprv_tzset_nid_postfix();
    Require(uprv_timezone_nid_postfix() == 0, "uprv_tzset applies guest TZ=UTC0");
    Require(uprv_tzname_nid_postfix(0) != nullptr, "uprv_tzname(0)");
    Require(uprv_tzname_nid_postfix(1) != nullptr, "uprv_tzname(1)");
    Require(Throws([&] { static_cast<void>(uprv_tzname_nid_postfix(-1)); }), "uprv_tzname(-1) throws");
    Require(Throws([&] { static_cast<void>(uprv_tzname_nid_postfix(2)); }), "uprv_tzname(2) throws");
}

int CleanupCounterA = 0;
int CleanupCounterB = 0;

std::int8_t APS5_VABI CleanupFuncA() {
    CleanupCounterA++;
    return 1;
}

std::int8_t APS5_VABI CleanupFuncB() {
    CleanupCounterB++;
    return 1;
}

std::int8_t APS5_VABI CleanupFuncThrows() {
    throw std::runtime_error("simulated cleanup failure");
}

std::atomic<int> TrackedAllocCalls{0};
std::atomic<int> TrackedFreeCalls{0};

void* APS5_VABI TrackedAlloc(const void*, std::size_t size) {
    TrackedAllocCalls.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size);
}

void* APS5_VABI TrackedRealloc(const void*, void* ptr, std::size_t size) {
    return std::realloc(ptr, size);
}

void APS5_VABI TrackedFree(const void*, void* ptr) {
    TrackedFreeCalls.fetch_add(1, std::memory_order_relaxed);
    std::free(ptr);
}

bool CustomAllocatorActive() {
    const int allocBefore = TrackedAllocCalls.load(std::memory_order_relaxed);
    const int freeBefore = TrackedFreeCalls.load(std::memory_order_relaxed);
    try {
        void* ptr = uprv_malloc_nid_postfix(16);
        if (!ptr) return false;
        static_cast<void>(uprv_realloc_nid_postfix(ptr, 0));
    } catch (const std::exception&) {
        return false;
    }
    const int allocAfter = TrackedAllocCalls.load(std::memory_order_relaxed);
    const int freeAfter = TrackedFreeCalls.load(std::memory_order_relaxed);
    return allocAfter > allocBefore && freeAfter > freeBefore;
}

std::mutex BlockingCleanupMutex;
std::condition_variable BlockingCleanupCv;
bool BlockingCleanupEntered = false;
bool BlockingCleanupRelease = false;
std::atomic<bool> BlockingCleanupSawCustomAllocator{false};
std::atomic<bool> BlockingCleanupFinished{false};
std::atomic<int> ReplacementCleanupCalls{0};
std::atomic<bool> ReplacementCleanupRanAfterBlocking{false};
std::atomic<bool> ReplacementCleanupSawCustomAllocator{false};
std::atomic<bool> ReentrantCleanupSawCustomAllocator{false};

std::int8_t APS5_VABI CleanupFuncBlocking() {
    {
        const std::lock_guard lock(BlockingCleanupMutex);
        BlockingCleanupEntered = true;
    }
    BlockingCleanupCv.notify_all();
    {
        std::unique_lock lock(BlockingCleanupMutex);
        BlockingCleanupCv.wait(lock, [] { return BlockingCleanupRelease; });
    }
    BlockingCleanupSawCustomAllocator.store(CustomAllocatorActive(), std::memory_order_release);
    BlockingCleanupFinished.store(true, std::memory_order_release);
    return 1;
}

std::int8_t APS5_VABI CleanupFuncReplacement() {
    ReplacementCleanupRanAfterBlocking.store(
        BlockingCleanupFinished.load(std::memory_order_acquire), std::memory_order_release);
    ReplacementCleanupSawCustomAllocator.store(CustomAllocatorActive(), std::memory_order_release);
    ReplacementCleanupCalls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

std::int8_t APS5_VABI CleanupFuncCallsGlobal() {
    u_cleanup_nid_postfix();
    ReentrantCleanupSawCustomAllocator.store(CustomAllocatorActive(), std::memory_order_release);
    return 1;
}

std::mutex CrossSlotMutex;
std::condition_variable CrossSlotCv;
int CrossSlotArrived = 0;
std::atomic<bool> CrossSlotRegisterReplacements{false};
std::atomic<bool> CrossSlot4Finished{false};
std::atomic<bool> CrossSlot5Finished{false};
std::atomic<int> CrossSlot4ReplacementCalls{0};
std::atomic<int> CrossSlot5ReplacementCalls{0};
std::atomic<bool> CrossSlot4ReplacementAfterOriginal{false};
std::atomic<bool> CrossSlot5ReplacementAfterOriginal{false};

std::int8_t APS5_VABI CrossSlot4Replacement() {
    CrossSlot4ReplacementAfterOriginal.store(
        CrossSlot4Finished.load(std::memory_order_acquire), std::memory_order_release);
    CrossSlot4ReplacementCalls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

std::int8_t APS5_VABI CrossSlot5Replacement() {
    CrossSlot5ReplacementAfterOriginal.store(
        CrossSlot5Finished.load(std::memory_order_acquire), std::memory_order_release);
    CrossSlot5ReplacementCalls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int CrossSlotRegistered = 0;

std::int8_t APS5_VABI CrossSlotFunc4() {
    {
        std::unique_lock lock(CrossSlotMutex);
        ++CrossSlotArrived;
        CrossSlotCv.notify_all();
        CrossSlotCv.wait(lock, [] { return CrossSlotArrived >= 2; });
    }
    if (CrossSlotRegisterReplacements.load(std::memory_order_acquire)) {
        ucln_registerCleanup_nid_postfix(4, CrossSlot4Replacement);
        std::unique_lock lock(CrossSlotMutex);
        ++CrossSlotRegistered;
        CrossSlotCv.notify_all();
        CrossSlotCv.wait(lock, [] { return CrossSlotRegistered >= 2; });
    }
    ucln_cleanupOne_nid_postfix(5);
    CrossSlot4Finished.store(true, std::memory_order_release);
    return 1;
}

std::int8_t APS5_VABI CrossSlotFunc5() {
    {
        std::unique_lock lock(CrossSlotMutex);
        ++CrossSlotArrived;
        CrossSlotCv.notify_all();
        CrossSlotCv.wait(lock, [] { return CrossSlotArrived >= 2; });
    }
    if (CrossSlotRegisterReplacements.load(std::memory_order_acquire)) {
        ucln_registerCleanup_nid_postfix(5, CrossSlot5Replacement);
        std::unique_lock lock(CrossSlotMutex);
        ++CrossSlotRegistered;
        CrossSlotCv.notify_all();
        CrossSlotCv.wait(lock, [] { return CrossSlotRegistered >= 2; });
    }
    ucln_cleanupOne_nid_postfix(4);
    CrossSlot5Finished.store(true, std::memory_order_release);
    return 1;
}

std::mutex PendingLeakMutex;
std::condition_variable PendingLeakCv;
bool PendingLeakOwnerEntered = false;
bool PendingLeakNestedDone = false;
std::atomic<int> PendingLeakSuccessorCalls{0};

std::int8_t APS5_VABI PendingLeakSuccessor() {
    PendingLeakSuccessorCalls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

std::int8_t APS5_VABI PendingLeakOwnerFunc() {
    {
        std::unique_lock lock(PendingLeakMutex);
        PendingLeakOwnerEntered = true;
        PendingLeakCv.notify_all();
        PendingLeakCv.wait(lock, [] { return PendingLeakNestedDone; });
    }
    return 1;
}

std::int8_t APS5_VABI PendingLeakNestedRequester() {
    {
        std::unique_lock lock(PendingLeakMutex);
        PendingLeakCv.wait(lock, [] { return PendingLeakOwnerEntered; });
    }
    ucln_cleanupOne_nid_postfix(4);
    ucln_registerCleanup_nid_postfix(4, PendingLeakSuccessor);
    {
        const std::lock_guard lock(PendingLeakMutex);
        PendingLeakNestedDone = true;
    }
    PendingLeakCv.notify_all();
    return 1;
}

std::atomic<int> EarlierSlotRepassCalls{0};
std::atomic<bool> EarlierSlotRepassSawCustomAllocator{false};

std::int8_t APS5_VABI CleanupFuncEarlierRepass() {
    EarlierSlotRepassSawCustomAllocator.store(CustomAllocatorActive(), std::memory_order_release);
    EarlierSlotRepassCalls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

std::int8_t APS5_VABI CleanupFuncRegistersEarlierSlot() {
    ucln_registerCleanup_nid_postfix(2, CleanupFuncEarlierRepass);
    return 1;
}

void ResetBlockingCleanupState() {
    const std::lock_guard lock(BlockingCleanupMutex);
    BlockingCleanupEntered = false;
    BlockingCleanupRelease = false;
    BlockingCleanupSawCustomAllocator.store(false, std::memory_order_relaxed);
    BlockingCleanupFinished.store(false, std::memory_order_relaxed);
    ReplacementCleanupCalls.store(0, std::memory_order_relaxed);
    ReplacementCleanupRanAfterBlocking.store(false, std::memory_order_relaxed);
    ReplacementCleanupSawCustomAllocator.store(false, std::memory_order_relaxed);
}

void WaitForBlockingCleanupEntry() {
    std::unique_lock lock(BlockingCleanupMutex);
    BlockingCleanupCv.wait(lock, [] { return BlockingCleanupEntered; });
}

void ReleaseBlockingCleanup() {
    {
        const std::lock_guard lock(BlockingCleanupMutex);
        BlockingCleanupRelease = true;
    }
    BlockingCleanupCv.notify_all();
}

void TestUclnExports() {
    CleanupCounterA = 0;
    CleanupCounterB = 0;
    ucln_registerCleanup_nid_postfix(4, CleanupFuncA);
    ucln_registerCleanup_nid_postfix(5, CleanupFuncB);

    ucln_cleanupOne_nid_postfix(5);
    Require(CleanupCounterB == 1 && CleanupCounterA == 0, "ucln_cleanupOne(5)");

    ucln_cleanupOne_nid_postfix(5);
    Require(CleanupCounterB == 1, "ucln_cleanupOne(5) idempotent");

    ucln_cleanupOne_nid_postfix(-1);
    ucln_cleanupOne_nid_postfix(999);
    ucln_registerCleanup_nid_postfix(-1, CleanupFuncA);
    ucln_registerCleanup_nid_postfix(999, CleanupFuncA);
    Require(ThrowsGuestFault([&] {
        ucln_registerCleanup_nid_postfix(4, reinterpret_cast<std::int8_t (APS5_VABI*)()>(static_cast<std::uintptr_t>(1)));
    }), "ucln_registerCleanup rejects non-executable callback");
    Require(ThrowsGuestFault([&] {
        ucln_registerCleanup_nid_postfix(4, reinterpret_cast<std::int8_t (APS5_VABI*)()>(&u_cleanup_nid_postfix));
    }), "ucln_registerCleanup rejects host libSceIcu callback");
    Require(ThrowsGuestFault([&] {
        ucln_registerCleanup_nid_postfix(4, reinterpret_cast<std::int8_t (APS5_VABI*)()>(&GuestExecutableAddress_nid_no_patch));
    }), "ucln_registerCleanup rejects host libc callback");
    Require(ThrowsGuestFault([&] {
        ucln_registerCleanup_nid_postfix(4, reinterpret_cast<std::int8_t (APS5_VABI*)()>(&std::free));
    }), "ucln_registerCleanup rejects host C runtime callback");

#ifdef _WIN32
    void* anonExec = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Require(anonExec != nullptr, "allocate anonymous executable page for ucln test");
    static_cast<std::uint8_t*>(anonExec)[0] = 0xC3;
    DWORD oldProt = 0;
    Require(VirtualProtect(anonExec, 4096, PAGE_EXECUTE_READ, &oldProt) != 0, "protect anonymous executable page");
#else
    const std::size_t execPageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
    void* anonExec = mmap(nullptr, execPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(anonExec != MAP_FAILED, "map anonymous executable page for ucln test");
    static_cast<std::uint8_t*>(anonExec)[0] = 0xC3;
    Require(mprotect(anonExec, execPageSize, PROT_READ | PROT_EXEC) == 0, "protect anonymous executable page");
#endif
    Require(ThrowsGuestFault([&] {
        ucln_registerCleanup_nid_postfix(4, reinterpret_cast<std::int8_t (APS5_VABI*)()>(anonExec));
    }), "ucln_registerCleanup rejects anonymous executable mapping callback");
#ifdef _WIN32
    VirtualFree(anonExec, 0, MEM_RELEASE);
#else
    munmap(anonExec, execPageSize);
#endif
    Require(CleanupCounterA == 0, "rejected host callback registrations did not invoke CleanupFuncA");

    u_setDataDirectory_nid_postfix("/tmp/icu-test-dir");
    ucln_registerCleanup_nid_postfix(3, CleanupFuncThrows);
    Require(Throws([&] { u_cleanup_nid_postfix(); }), "u_cleanup propagates cleanup callback exception");
    Require(CleanupCounterA == 1, "u_cleanup invokes remaining ucln callbacks despite earlier throw");
    Require(std::string_view(u_getDataDirectory_nid_postfix()).empty(), "u_cleanup resets data directory despite callback throw");

    {
        std::int32_t memStatus = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TrackedAlloc, TrackedRealloc, TrackedFree, &memStatus);
        Require(memStatus == 0 && CustomAllocatorActive(), "custom allocator active before concurrent cleanup");

        ResetBlockingCleanupState();
        ucln_registerCleanup_nid_postfix(4, CleanupFuncBlocking);
        std::atomic<bool> globalFinished{false};
        std::thread singleSlotThread([] { ucln_cleanupOne_nid_postfix(4); });
        WaitForBlockingCleanupEntry();

        std::thread globalThread([&] {
            u_cleanup_nid_postfix();
            globalFinished.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        Require(!globalFinished.load(std::memory_order_acquire),
            "u_cleanup waits for in-flight ucln_cleanupOne before resetting hooks");

        ReleaseBlockingCleanup();
        singleSlotThread.join();
        globalThread.join();
        Require(globalFinished.load(std::memory_order_acquire), "u_cleanup completed after ucln_cleanupOne");
        Require(BlockingCleanupSawCustomAllocator.load(std::memory_order_acquire),
            "in-flight ucln_cleanupOne retained custom allocator hooks until completion");
        Require(!CustomAllocatorActive(), "u_cleanup reset custom allocator hooks after ucln_cleanupOne finished");
    }

    {
        std::int32_t memStatus = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TrackedAlloc, TrackedRealloc, TrackedFree, &memStatus);
        Require(memStatus == 0 && CustomAllocatorActive(), "custom allocator active before replacement test");

        ResetBlockingCleanupState();
        ucln_registerCleanup_nid_postfix(4, CleanupFuncBlocking);
        std::atomic<bool> globalFinished{false};
        std::thread singleSlotThread([] { ucln_cleanupOne_nid_postfix(4); });
        WaitForBlockingCleanupEntry();

        ucln_registerCleanup_nid_postfix(4, CleanupFuncReplacement);
        std::thread globalThread([&] {
            u_cleanup_nid_postfix();
            globalFinished.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        Require(!globalFinished.load(std::memory_order_acquire),
            "u_cleanup waits for in-flight callback even after registration replacement");
        Require(ReplacementCleanupCalls.load(std::memory_order_acquire) == 0,
            "replacement callback does not overlap in-flight callback on same slot");

        ReleaseBlockingCleanup();
        singleSlotThread.join();
        globalThread.join();
        Require(BlockingCleanupSawCustomAllocator.load(std::memory_order_acquire),
            "original in-flight callback retained custom allocator hooks after replacement");
        Require(ReplacementCleanupCalls.load(std::memory_order_acquire) == 1,
            "u_cleanup ran replacement callback after original finished");
        Require(ReplacementCleanupRanAfterBlocking.load(std::memory_order_acquire),
            "replacement callback ran strictly after original callback finished");
        Require(ReplacementCleanupSawCustomAllocator.load(std::memory_order_acquire),
            "replacement callback retained custom allocator hooks before reset");
        Require(!CustomAllocatorActive(), "u_cleanup reset custom allocator hooks after replacement finished");
    }

    {
        std::int32_t memStatus = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TrackedAlloc, TrackedRealloc, TrackedFree, &memStatus);
        Require(memStatus == 0 && CustomAllocatorActive(), "custom allocator active before clear-replacement test");

        ResetBlockingCleanupState();
        ucln_registerCleanup_nid_postfix(4, CleanupFuncBlocking);
        std::atomic<bool> globalFinished{false};
        std::thread singleSlotThread([] { ucln_cleanupOne_nid_postfix(4); });
        WaitForBlockingCleanupEntry();

        ucln_registerCleanup_nid_postfix(4, nullptr);
        std::thread globalThread([&] {
            u_cleanup_nid_postfix();
            globalFinished.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        Require(!globalFinished.load(std::memory_order_acquire),
            "u_cleanup still waits for in-flight callback after registration is cleared to null");

        ReleaseBlockingCleanup();
        singleSlotThread.join();
        globalThread.join();
        Require(BlockingCleanupSawCustomAllocator.load(std::memory_order_acquire),
            "in-flight callback retained custom allocator hooks after registration was cleared");
        Require(!CustomAllocatorActive(), "u_cleanup reset custom allocator hooks after cleared slot finished");
    }

    {
        std::int32_t memStatus = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TrackedAlloc, TrackedRealloc, TrackedFree, &memStatus);
        Require(memStatus == 0 && CustomAllocatorActive(), "custom allocator active before reentrant test");

        ReentrantCleanupSawCustomAllocator.store(false, std::memory_order_relaxed);
        ucln_registerCleanup_nid_postfix(4, CleanupFuncCallsGlobal);
        ucln_cleanupOne_nid_postfix(4);
        Require(ReentrantCleanupSawCustomAllocator.load(std::memory_order_acquire),
            "reentrant u_cleanup inside ucln_cleanupOne defers allocator reset until callback returns");
        Require(!CustomAllocatorActive(),
            "deferred u_cleanup resets allocator hooks after ucln_cleanupOne callback returns");
    }

    {
        {
            const std::lock_guard lock(CrossSlotMutex);
            CrossSlotArrived = 0;
        }
        CrossSlotRegisterReplacements.store(false, std::memory_order_relaxed);
        CrossSlot4Finished.store(false, std::memory_order_relaxed);
        CrossSlot5Finished.store(false, std::memory_order_relaxed);
        ucln_registerCleanup_nid_postfix(4, CrossSlotFunc4);
        ucln_registerCleanup_nid_postfix(5, CrossSlotFunc5);
        std::thread t4([] { ucln_cleanupOne_nid_postfix(4); });
        std::thread t5([] { ucln_cleanupOne_nid_postfix(5); });
        t4.join();
        t5.join();
        Require(CrossSlot4Finished.load(std::memory_order_acquire) &&
                CrossSlot5Finished.load(std::memory_order_acquire),
            "cross-slot nested cleanup without replacements completes without deadlock");
    }

    {
        {
            const std::lock_guard lock(CrossSlotMutex);
            CrossSlotArrived = 0;
            CrossSlotRegistered = 0;
        }
        CrossSlotRegisterReplacements.store(true, std::memory_order_relaxed);
        CrossSlot4Finished.store(false, std::memory_order_relaxed);
        CrossSlot5Finished.store(false, std::memory_order_relaxed);
        CrossSlot4ReplacementCalls.store(0, std::memory_order_relaxed);
        CrossSlot5ReplacementCalls.store(0, std::memory_order_relaxed);
        CrossSlot4ReplacementAfterOriginal.store(false, std::memory_order_relaxed);
        CrossSlot5ReplacementAfterOriginal.store(false, std::memory_order_relaxed);
        ucln_registerCleanup_nid_postfix(4, CrossSlotFunc4);
        ucln_registerCleanup_nid_postfix(5, CrossSlotFunc5);
        std::thread t4([] { ucln_cleanupOne_nid_postfix(4); });
        std::thread t5([] { ucln_cleanupOne_nid_postfix(5); });
        t4.join();
        t5.join();
        Require(CrossSlot4ReplacementCalls.load(std::memory_order_acquire) == 1 &&
                CrossSlot5ReplacementCalls.load(std::memory_order_acquire) == 1,
            "deferred cross-slot cleanup drains replacements");
        Require(CrossSlot4ReplacementAfterOriginal.load(std::memory_order_acquire) &&
                CrossSlot5ReplacementAfterOriginal.load(std::memory_order_acquire),
            "deferred cross-slot replacements run strictly after original callbacks finish");
    }

    {
        std::int32_t memStatus = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TrackedAlloc, TrackedRealloc, TrackedFree, &memStatus);
        Require(memStatus == 0 && CustomAllocatorActive(), "custom allocator active before earlier-slot repass test");

        EarlierSlotRepassCalls.store(0, std::memory_order_relaxed);
        EarlierSlotRepassSawCustomAllocator.store(false, std::memory_order_relaxed);
        ucln_registerCleanup_nid_postfix(6, CleanupFuncRegistersEarlierSlot);
        u_cleanup_nid_postfix();
        Require(EarlierSlotRepassCalls.load(std::memory_order_acquire) == 1,
            "u_cleanup revisits earlier slot registered by a later callback");
        Require(EarlierSlotRepassSawCustomAllocator.load(std::memory_order_acquire),
            "earlier-slot callback registered during u_cleanup ran before allocator hooks were removed");
        Require(!CustomAllocatorActive(),
            "u_cleanup reset custom allocator hooks after earlier-slot repass finished");
    }

    {
        {
            const std::lock_guard lock(PendingLeakMutex);
            PendingLeakOwnerEntered = false;
            PendingLeakNestedDone = false;
        }
        PendingLeakSuccessorCalls.store(0, std::memory_order_relaxed);
        ucln_registerCleanup_nid_postfix(4, PendingLeakOwnerFunc);
        ucln_registerCleanup_nid_postfix(5, PendingLeakNestedRequester);
        std::thread tOwner([] { ucln_cleanupOne_nid_postfix(4); });
        std::thread tNested([] { ucln_cleanupOne_nid_postfix(5); });
        tOwner.join();
        tNested.join();
        Require(PendingLeakSuccessorCalls.load(std::memory_order_acquire) == 0,
            "nested cleanup on busy slot with no replacement must not clean up a subsequent registration");
        ucln_cleanupOne_nid_postfix(4);
        Require(PendingLeakSuccessorCalls.load(std::memory_order_acquire) == 1,
            "subsequent registration remains intact until explicitly cleaned up");
    }
}

void* APS5_VABI TestAlloc(const void*, std::size_t size) {
    return std::malloc(size);
}

void* APS5_VABI TestRealloc(const void*, void* ptr, std::size_t size) {
    return std::realloc(ptr, size);
}

void APS5_VABI TestFree(const void*, void* ptr) {
    std::free(ptr);
}

}

int main() {
    std::int32_t memStatus = 0;
    u_setMemoryFunctions_nid_postfix(nullptr, TestAlloc, TestRealloc, TestFree, &memStatus);
    Require(memStatus == 0, "u_setMemoryFunctions");
    TestResDataExports();
    TestUresExports();
    TestUresPathConfinement();
    TestUprvExports();
    TestUclnExports();
    return 0;
}
