#define U_DISABLE_RENAMING 1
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
#include <fstream>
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

constexpr std::int32_t Done = -1;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t IndexOutOfBounds = 8;
constexpr std::int32_t OverlapAttr = 0;
constexpr std::int32_t CanonicalMatchAttr = 1;
constexpr std::int32_t ElementComparisonAttr = 2;
constexpr std::int32_t OffVal = 0;
constexpr std::int32_t OnVal = 1;
constexpr std::int32_t AttributeValueCount = 5;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "ICU StringSearch behavior test failed: %s\n", message);
    std::abort();
}

template <typename Fn>
void RequireFault(Fn fn, const char* message) {
    errno = EINVAL;
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& e) {
        threw = std::string_view(e.what()).find("called with an input the console module faults on")
                != std::string_view::npos;
    }
    Require(threw, message);
    Require(errno == EINVAL, "errno preserved on fault");
}

class ReadOnlyPage {
public:
    ReadOnlyPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        bytes = info.dwPageSize;
        data = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Require(data != nullptr, "VirtualAlloc");
#else
        const long page = sysconf(_SC_PAGESIZE);
        Require(page > 0, "sysconf page size");
        bytes = static_cast<std::size_t>(page);
        data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(data != nullptr && data != MAP_FAILED, "mmap");
#endif
    }

    ~ReadOnlyPage() {
#ifdef _WIN32
        VirtualFree(data, 0, MEM_RELEASE);
#else
        munmap(data, bytes);
#endif
    }

    template <typename T>
    T* Set(const T& value) {
        std::memcpy(data, &value, sizeof(value));
        return static_cast<T*>(data);
    }

    void Protect() {
#ifdef _WIN32
        DWORD prev{};
        Require(VirtualProtect(data, bytes, PAGE_READONLY, &prev) != 0, "VirtualProtect");
#else
        Require(mprotect(data, bytes, PROT_READ) == 0, "mprotect");
#endif
    }

private:
    void* data = nullptr;
    std::size_t bytes = 0;
};

std::vector<std::uint8_t> ReadFileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    Require(in.good(), "open collation data file");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> BuildCommonData(const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& files) {
    auto sorted = files;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    constexpr std::size_t headerSize = 32;
    const std::size_t tocOffset = headerSize;
    std::size_t cursor = tocOffset + 4 + 8 * sorted.size();
    std::vector<std::size_t> nameOffsets;
    for (const auto& f : sorted) {
        nameOffsets.push_back(cursor - tocOffset);
        cursor += f.first.size() + 1;
    }
    std::vector<std::size_t> dataOffsets;
    for (const auto& f : sorted) {
        cursor = (cursor + 15) & ~std::size_t{15};
        dataOffsets.push_back(cursor - tocOffset);
        cursor += f.second.size();
    }
    std::vector<std::uint8_t> pkg(cursor, 0);
    DataHeader dh{};
    dh.dataHeader.headerSize = 32;
    dh.dataHeader.magic1 = 0xda;
    dh.dataHeader.magic2 = 0x27;
    dh.info.size = sizeof(UDataInfo);
    dh.info.isBigEndian = U_IS_BIG_ENDIAN;
    dh.info.charsetFamily = U_CHARSET_FAMILY;
    dh.info.sizeofUChar = sizeof(char16_t);
    dh.info.dataFormat[0] = 'C';
    dh.info.dataFormat[1] = 'm';
    dh.info.dataFormat[2] = 'n';
    dh.info.dataFormat[3] = 'D';
    dh.info.formatVersion[0] = 1;
    std::memcpy(pkg.data(), &dh, sizeof(dh));
    const auto count = static_cast<std::uint32_t>(sorted.size());
    std::memcpy(pkg.data() + tocOffset, &count, sizeof(count));
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto nOff = static_cast<std::uint32_t>(nameOffsets[i]);
        const auto dOff = static_cast<std::uint32_t>(dataOffsets[i]);
        std::memcpy(pkg.data() + tocOffset + 4 + 8 * i, &nOff, sizeof(nOff));
        std::memcpy(pkg.data() + tocOffset + 8 + 8 * i, &dOff, sizeof(dOff));
        std::memcpy(pkg.data() + tocOffset + nOff, sorted[i].first.c_str(), sorted[i].first.size() + 1);
        std::memcpy(pkg.data() + tocOffset + dOff, sorted[i].second.data(), sorted[i].second.size());
    }
    return pkg;
}

extern "C" {
struct UDataSwapper;
UDataSwapper* udata_openSwapperForInputData_78(const void* data, std::int32_t length, std::int8_t outIsBigEndian,
                                               std::uint8_t outCharset, UErrorCode* pErrorCode);
void udata_closeSwapper_78(UDataSwapper* ds);
std::int32_t ures_swap_78(const UDataSwapper* ds, const void* inData, std::int32_t length, void* outData,
                          UErrorCode* pErrorCode);
std::int32_t ubrk_swap_78(const UDataSwapper* ds, const void* inData, std::int32_t length, void* outData,
                          UErrorCode* pErrorCode);
}

std::vector<std::uint8_t> SwapDataFile(const std::string& path, bool isBrk) {
    auto bytes = ReadFileBytes(path);
    UErrorCode err = U_ZERO_ERROR;
    UDataSwapper* ds = udata_openSwapperForInputData_78(
        bytes.data(), static_cast<std::int32_t>(bytes.size()), U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &err);
    Require(U_SUCCESS(err) && ds != nullptr, "open swapper for ICU data file");
    std::vector<std::uint8_t> out(bytes.size());
    const std::int32_t swapped = isBrk
        ? ubrk_swap_78(ds, bytes.data(), static_cast<std::int32_t>(bytes.size()), out.data(), &err)
        : ures_swap_78(ds, bytes.data(), static_cast<std::int32_t>(bytes.size()), out.data(), &err);
    udata_closeSwapper_78(ds);
    Require(U_SUCCESS(err) && swapped > 0 && swapped <= static_cast<std::int32_t>(bytes.size()), "swap ICU data file");
    return out;
}

void InstallCollationData() {
    const std::string ucaPath = ANYPS5_ICU_UCA_DATA_FILE;
    const std::string collDir = ANYPS5_ICU_COLL_DATA_DIR;
    const std::string brkDir = ANYPS5_ICU_BRKITR_DATA_DIR;
    const std::string prefix = std::string(U_ICUDATA_NAME) + "/";
    static const std::vector<std::uint8_t> commonData = BuildCommonData({
        {prefix + "coll/ucadata.icu", ReadFileBytes(ucaPath)},
        {prefix + "coll/root.res", SwapDataFile(collDir + "/root.res", false)},
        {prefix + "coll/en.res", SwapDataFile(collDir + "/en.res", false)},
        {prefix + "brkitr/root.res", SwapDataFile(brkDir + "/root.res", false)},
        {prefix + "brkitr/en.res", SwapDataFile(brkDir + "/en.res", false)},
        {prefix + "brkitr/char.brk", SwapDataFile(brkDir + "/char.brk", true)},
    });
    std::int32_t status = 0;
    udata_setCommonData_nid_postfix(commonData.data(), &status);
    Require(status == 0, "udata_setCommonData for collation");
}

void TestBasicSearch() {
    const char16_t pattern[] = u"cat";
    const char16_t text[] = u"the cat sat on the catnip";
    std::int32_t status = 0;
    UStringSearch* search = usearch_open_nid_postfix(pattern, -1, text, -1, "en", nullptr, &status);
    Require(status <= 0 && search != nullptr, "usearch_open succeeded");
    Require(usearch_getCollator_nid_postfix(search) != nullptr, "usearch_getCollator non-null");
    Require(usearch_getMatchedLength_nid_postfix(search) == 0, "matchedLength 0 before search");

    status = 0;
    const std::int32_t firstPos = usearch_next_nid_postfix(search, &status);
    Require(firstPos == 4 && status <= 0, "first match at 4");
    Require(usearch_getMatchedLength_nid_postfix(search) == 3, "first match length 3");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 19 && status <= 0, "second match at 19");
    Require(usearch_getMatchedLength_nid_postfix(search) == 3, "second match length 3");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == Done && status <= 0, "third next is DONE");
    Require(usearch_getMatchedLength_nid_postfix(search) == 0, "matchedLength 0 after DONE");

    usearch_reset_nid_postfix(search);
    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 4 && status == 0, "match at 4 after reset");

    status = 0;
    usearch_setOffset_nid_postfix(search, 10, &status);
    Require(status == 0, "setOffset 10");
    Require(usearch_next_nid_postfix(search, &status) == 19 && status == 0, "match at 19 after setOffset");

    status = 0;
    usearch_setOffset_nid_postfix(search, 999, &status);
    Require(status == IndexOutOfBounds, "setOffset out of bounds");

    status = 0;
    usearch_setPattern_nid_postfix(search, u"sat", 3, &status);
    Require(status == 0, "setPattern sat");
    usearch_reset_nid_postfix(search);
    Require(usearch_next_nid_postfix(search, &status) == 8 && status == 0, "match sat at 8");

    status = 0;
    usearch_setText_nid_postfix(search, u"sat and sat", -1, &status);
    Require(status == 0, "setText succeeded");
    Require(usearch_next_nid_postfix(search, &status) == 0 && status == 0, "new text first match at 0");
    Require(usearch_next_nid_postfix(search, &status) == 8 && status == 0, "new text second match at 8");
}

void TestAttributesAndOverlap() {
    std::int32_t status = 0;
    UStringSearch* search = usearch_open_nid_postfix(u"aa", 2, u"aaaa", 4, "root", nullptr, &status);
    Require(status <= 0 && search != nullptr, "open overlap test");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 0 && status == 0, "non-overlap match 0");
    Require(usearch_next_nid_postfix(search, &status) == 2 && status == 0, "non-overlap match 2");
    Require(usearch_next_nid_postfix(search, &status) == Done && status == 0, "non-overlap done");

    usearch_reset_nid_postfix(search);
    status = 0;
    usearch_setAttribute_nid_postfix(search, OverlapAttr, OnVal, &status);
    Require(status == 0, "enable overlap");

    Require(usearch_next_nid_postfix(search, &status) == 0 && status == 0, "overlap match 0");
    Require(usearch_next_nid_postfix(search, &status) == 1 && status == 0, "overlap match 1");
    Require(usearch_next_nid_postfix(search, &status) == 2 && status == 0, "overlap match 2");
    Require(usearch_next_nid_postfix(search, &status) == Done && status == 0, "overlap done");

    status = 0;
    usearch_setAttribute_nid_postfix(search, CanonicalMatchAttr, OnVal, &status);
    Require(status == 0, "set canonical match");
    usearch_setAttribute_nid_postfix(search, ElementComparisonAttr, OffVal, &status);
    Require(status == 0, "set element comparison");

    status = 0;
    usearch_setAttribute_nid_postfix(search, OverlapAttr, AttributeValueCount, &status);
    Require(status == IllegalArgument, "AttributeValueCount sets IllegalArgument");
}

void TestWithBreakIterator() {
    std::int32_t status = 0;
    UBreakIterator* bi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
    Require(status == 0 && bi != nullptr, "openRules for StringSearch");

    status = 0;
    UStringSearch* search = usearch_open_nid_postfix(u"cat", -1, u"catnip cat", -1, "en", bi, &status);
    Require(status <= 0 && search != nullptr, "usearch_open with break iterator");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 7 && status == 0, "break iterator skips catnip, matches cat at 7");
    Require(usearch_next_nid_postfix(search, &status) == Done && status == 0, "done after word match");

    status = 0;
    UBreakIterator* clonedBi = ubrk_safeClone_nid_postfix(bi, nullptr, nullptr, &status);
    Require(status == 0 && clonedBi != nullptr, "safeClone bound break iterator");

    status = 0;
    usearch_setText_nid_postfix(search, u"dog cat dog", -1, &status);
    Require(status == 0, "usearch_setText updates bound break iterator text");

    Require(ubrk_first(clonedBi) == 0, "clonedBi first on original text");
    Require(ubrk_next(clonedBi) == 6, "clonedBi sees catnip length 6 from original text");
    Require(ubrk_next(clonedBi) == 7, "clonedBi sees space at 7");
    Require(ubrk_next(clonedBi) == 10, "clonedBi sees cat end at 10");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 4 && status == 0, "search finds cat at 4 in updated text");

    status = 0;
    usearch_setPattern_nid_postfix(search, u"", 0, &status);
    Require(status == IllegalArgument, "empty setPattern sets IllegalArgument");
    status = 0;
    usearch_reset_nid_postfix(search);
    Require(usearch_next_nid_postfix(search, &status) == 4 && status == 0, "search remains usable after setPattern error");

    status = 0;
    usearch_setText_nid_postfix(search, u"bad", -2, &status);
    Require(status == IllegalArgument, "negative setText sets IllegalArgument");
    status = 0;
    usearch_reset_nid_postfix(search);
    Require(usearch_next_nid_postfix(search, &status) == 4 && status == 0, "search remains usable after setText error");

    ubrk_close(clonedBi);
    ubrk_close(bi);

    status = 0;
    UBreakIterator* standaloneBi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, u"alpha beta", -1, nullptr,
                                                              &status);
    Require(status == 0 && standaloneBi != nullptr, "open standalone break iterator");
    Require(ubrk_first(standaloneBi) == 0 && ubrk_next(standaloneBi) == 5, "advance standalone break iterator to 5");
    const std::int32_t beforePos = ubrk_current(standaloneBi);
    Require(beforePos == 5, "standalone break iterator current is 5 before failed open");
    status = 0;
    Require(usearch_open_nid_postfix(u"", 0, u"something different", -1, "en", standaloneBi, &status) == nullptr
                && status == IllegalArgument,
            "failed usearch_open with standalone break iterator returns null");
    Require(ubrk_current(standaloneBi) == beforePos,
            "standalone break iterator cursor preserved after pre-bind failed usearch_open");
    Require(ubrk_last(standaloneBi) == 10, "standalone break iterator text binding preserved after failed usearch_open");

    Require(ubrk_first(standaloneBi) == 0 && ubrk_next(standaloneBi) == 5, "re-advance standalone break iterator to 5");
    {
        ReadOnlyPage roPage;
        auto* roStatus = roPage.Set<std::int32_t>(0);
        roPage.Protect();
        RequireFault(
            [&] {
                usearch_open_nid_postfix(u"diff", -1, u"something different", -1, "en_US_NONEXISTENT", standaloneBi,
                                         roStatus);
            },
            "post-bind status write failure faults cleanly");
    }
    Require(ubrk_current(standaloneBi) == 5,
            "standalone break iterator cursor restored after post-bind failed usearch_open");
    Require(ubrk_last(standaloneBi) == 10,
            "standalone break iterator text restored after post-bind failed usearch_open");
    ubrk_close(standaloneBi);
}

void TestInvalidGuestPointers() {
    std::int32_t status = 0;
    RequireFault([&] { usearch_open_nid_postfix(u"a", 1, u"a", 1, reinterpret_cast<const char*>(0x10), nullptr, &status); },
                 "bad locale faults");
    RequireFault([&] { usearch_open_nid_postfix(reinterpret_cast<const char16_t*>(0x10), 2, u"ab", 2, "en", nullptr, &status); },
                 "bad pattern faults");
    RequireFault([&] { usearch_open_nid_postfix(u"a", 1, reinterpret_cast<const char16_t*>(0x10), 2, "en", nullptr, &status); },
                 "bad text faults");
    RequireFault([&] { usearch_open_nid_postfix(u"a", 1, u"a", 1, "en", reinterpret_cast<UBreakIterator*>(0x10), &status); },
                 "fake breakIterator faults");

    status = 0;
    Require(usearch_open_nid_postfix(nullptr, 0, u"abc", 3, "en", nullptr, &status) == nullptr && status == IllegalArgument,
            "null pattern IllegalArgument");
    status = 0;
    Require(usearch_open_nid_postfix(u"a", 1, nullptr, 0, "en", nullptr, &status) == nullptr && status == IllegalArgument,
            "null text IllegalArgument");
    status = 0;
    Require(usearch_open_nid_postfix(u"", 0, u"abc", 3, "en", nullptr, &status) == nullptr && status == IllegalArgument,
            "empty pattern IllegalArgument");
}

}

int main() {
    InstallCollationData();
    TestBasicSearch();
    TestAttributesAndOverlap();
    TestWithBreakIterator();
    TestInvalidGuestPointers();
    std::puts("ICU StringSearch behavior tests passed");
    return 0;
}
