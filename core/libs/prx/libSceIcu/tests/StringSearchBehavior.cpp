#define U_DISABLE_RENAMING 1
#include "prx/libSceIcu/libSceIcu.hpp"
#include "ucmndata.h"
#include "unicode/udata.h"
#include <algorithm>
#include <array>
#include <atomic>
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
#include <thread>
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
constexpr std::int32_t BufferOverflow = 15;
constexpr std::uint32_t GuestUTextMagic = 0x345ad82cu;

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

struct GuestUTextFuncs {
    std::int32_t tableSize;
    std::int32_t reserved1;
    std::int32_t reserved2;
    std::int32_t reserved3;
    void* (APS5_VABI* clone)(void*, const void*, std::int8_t, std::int32_t*);
    std::int64_t (APS5_VABI* nativeLength)(void*);
    std::int8_t (APS5_VABI* access)(void*, std::int64_t, std::int8_t);
    std::int32_t (APS5_VABI* extract)(void*, std::int64_t, std::int64_t, char16_t*, std::int32_t, std::int32_t*);
    std::int32_t (APS5_VABI* replace)(void*, std::int64_t, std::int64_t, const char16_t*, std::int32_t, std::int32_t*);
    void (APS5_VABI* copy)(void*, std::int64_t, std::int64_t, std::int64_t, std::int8_t, std::int32_t*);
    std::int64_t (APS5_VABI* mapOffsetToNative)(const void*);
    std::int32_t (APS5_VABI* mapNativeIndexToUTF16)(const void*, std::int64_t);
    void (APS5_VABI* close)(void*);
    void (APS5_VABI* spare1)(void*);
    void (APS5_VABI* spare2)(void*);
    void (APS5_VABI* spare3)(void*);
};

struct GuestUTextLayout {
    std::uint32_t magic;
    std::int32_t flags;
    std::int32_t providerProperties;
    std::int32_t sizeOfStruct;
    std::int64_t chunkNativeLimit;
    std::int32_t extraSize;
    std::int32_t nativeIndexingLimit;
    std::int64_t chunkNativeStart;
    std::int32_t chunkOffset;
    std::int32_t chunkLength;
    const char16_t* chunkContents;
    const GuestUTextFuncs* pFuncs;
    void* pExtra;
    const void* context;
    const void* p;
    const void* q;
    const void* r;
    void* privP;
    std::int64_t a;
    std::int32_t b;
    std::int32_t c;
    std::int64_t privA;
    std::int32_t privB;
    std::int32_t privC;
};

std::int64_t APS5_VABI GuestNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    return ut->a;
}

std::int8_t APS5_VABI GuestAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    const std::int64_t length = ut->a;
    ut->chunkContents = static_cast<const char16_t*>(ut->context);
    ut->chunkNativeStart = 0;
    ut->chunkNativeLimit = length;
    ut->chunkLength = static_cast<std::int32_t>(length);
    ut->nativeIndexingLimit = static_cast<std::int32_t>(length);
    if (forward) {
        if (index < 0) index = 0;
        if (index >= length) {
            ut->chunkOffset = static_cast<std::int32_t>(length);
            return 0;
        }
        ut->chunkOffset = static_cast<std::int32_t>(index);
        return 1;
    }
    if (index <= 0) {
        ut->chunkOffset = 0;
        return 0;
    }
    if (index > length) index = length;
    ut->chunkOffset = static_cast<std::int32_t>(index);
    return 1;
}

std::int32_t APS5_VABI GuestExtract(void* utPtr, std::int64_t start, std::int64_t limit, char16_t* dest,
                                    std::int32_t destCapacity, std::int32_t* status) {
    if (*status > 0) return 0;
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    const std::int64_t length = ut->a;
    if (start < 0) start = 0;
    if (limit > length) limit = length;
    if (limit < start) limit = start;
    const auto count = static_cast<std::int32_t>(limit - start);
    if (dest && destCapacity > 0 && count > 0) {
        const auto toCopy = count < destCapacity ? count : destCapacity;
        std::memcpy(dest, static_cast<const char16_t*>(ut->context) + start,
                    static_cast<std::size_t>(toCopy) * sizeof(char16_t));
    }
    if (count > destCapacity) *status = BufferOverflow;
    return count;
}

std::int64_t APS5_VABI GuestMapOffsetToNative(const void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    return ut->chunkNativeStart + ut->chunkOffset;
}

std::int32_t APS5_VABI GuestMapNativeIndexToUTF16(const void* utPtr, std::int64_t nativeIndex) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    return static_cast<std::int32_t>(nativeIndex - ut->chunkNativeStart);
}

const GuestUTextFuncs g_guestUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

GuestUTextLayout MakeGuestUText(std::u16string_view text) {
    GuestUTextLayout ut{};
    ut.magic = GuestUTextMagic;
    ut.flags = 4;
    ut.sizeOfStruct = static_cast<std::int32_t>(sizeof(GuestUTextLayout));
    ut.context = text.data();
    ut.a = static_cast<std::int64_t>(text.size());
    ut.chunkContents = text.data();
    ut.chunkNativeStart = 0;
    ut.chunkNativeLimit = static_cast<std::int64_t>(text.size());
    ut.chunkLength = static_cast<std::int32_t>(text.size());
    ut.nativeIndexingLimit = static_cast<std::int32_t>(text.size());
    ut.chunkOffset = 0;
    ut.pFuncs = &g_guestUTextFuncs;
    return ut;
}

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

    status = 0;
    UBreakIterator* utextBi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
    Require(status == 0 && utextBi != nullptr, "open break iterator for guest UText test");
    const std::u16string guestText = u"alpha beta";
    GuestUTextLayout guestUt = MakeGuestUText(guestText);
    status = 0;
    ubrk_setUText(utextBi, reinterpret_cast<UText*>(&guestUt), &status);
    Require(status == 0, "setUText on break iterator");
    Require(ubrk_first(utextBi) == 0 && ubrk_next(utextBi) == 5, "advance guest UText break iterator to 5");
    {
        ReadOnlyPage roPage;
        auto* roStatus = roPage.Set<std::int32_t>(0);
        roPage.Protect();
        RequireFault(
            [&] {
                usearch_open_nid_postfix(u"diff", -1, u"something different", -1, "en_US_NONEXISTENT", utextBi,
                                         roStatus);
            },
            "status write failure with guest UText break iterator faults cleanly");
    }
    Require(ubrk_current(utextBi) == 5, "guest UText break iterator cursor preserved after failed usearch_open");
    Require(ubrk_last(utextBi) == 10, "guest UText break iterator length preserved after failed usearch_open");
    Require(ubrk_first(utextBi) == 0 && ubrk_next(utextBi) == 5 && ubrk_next(utextBi) == 6 && ubrk_next(utextBi) == 10,
            "guest UText break iterator boundaries preserved after failed usearch_open");
    ubrk_close(utextBi);

    status = 0;
    UBreakIterator* emptyBi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
    Require(status == 0 && emptyBi != nullptr, "open empty break iterator");
    Require(ubrk_last(emptyBi) == 0 && ubrk_current(emptyBi) == 0, "empty break iterator initially empty");
    {
        ReadOnlyPage roPage;
        auto* roStatus = roPage.Set<std::int32_t>(0);
        roPage.Protect();
        RequireFault(
            [&] {
                usearch_open_nid_postfix(u"diff", -1, u"something different", -1, "en_US_NONEXISTENT", emptyBi,
                                         roStatus);
            },
            "status write failure with empty break iterator faults cleanly");
    }
    Require(ubrk_last(emptyBi) == 0 && ubrk_current(emptyBi) == 0 && ubrk_next(emptyBi) == Done,
            "empty break iterator state preserved after failed usearch_open");
    ubrk_close(emptyBi);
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

UStringSearch* g_reentrantSearch = nullptr;
UCollator* g_reentrantCollator = nullptr;
UBreakIterator* g_reentrantSearchBi = nullptr;
int g_reentryMode = 0;

std::int8_t APS5_VABI GuestSearchReentrantAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    if (g_reentryMode == 1 && g_reentrantSearch) {
        (void)usearch_getMatchedLength_nid_postfix(g_reentrantSearch);
    } else if (g_reentryMode == 2 && g_reentrantCollator) {
        (void)ucol_getStrength_nid_postfix(g_reentrantCollator);
    } else if (g_reentryMode == 3 && g_reentrantSearchBi) {
        (void)ubrk_current(g_reentrantSearchBi);
    } else if (g_reentryMode == 4 && g_reentrantSearchBi) {
        std::int32_t nestedStatus = 0;
        (void)usearch_open_nid_postfix(u"cat", -1, u"cat", -1, "en", g_reentrantSearchBi, &nestedStatus);
    }
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    if (g_reentryMode == 0 && index >= 0 && index < 2) {
        ut->chunkContents = static_cast<const char16_t*>(ut->context);
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = 2;
        ut->chunkLength = 2;
        ut->nativeIndexingLimit = 2;
        ut->chunkOffset = static_cast<std::int32_t>(index);
        return 1;
    }
    return GuestAccess(utPtr, index, forward);
}

std::atomic<bool> g_concurrentActive{false};
std::atomic<int> g_concurrentCallbackCalls{0};
std::thread::id g_concurrentBreakThreadId{};
UCollator* g_concurrentCollator = nullptr;
UStringSearch* g_concurrentSearch = nullptr;

std::int8_t APS5_VABI GuestConcurrentAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    if (g_concurrentActive.load(std::memory_order_acquire)
        && std::this_thread::get_id() == g_concurrentBreakThreadId) {
        if (g_concurrentCollator) {
            const auto strength = ucol_getStrength_nid_postfix(g_concurrentCollator);
            ucol_setStrength_nid_postfix(g_concurrentCollator,
                                         static_cast<UColAttributeValue>(strength == 0 ? 2 : 0));
        }
        if (g_concurrentSearch) {
            (void)usearch_getMatchedLength_nid_postfix(g_concurrentSearch);
        }
        g_concurrentCallbackCalls.fetch_add(1, std::memory_order_relaxed);
    }
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    const auto* data = static_cast<const char16_t*>(ut->context);
    const std::int64_t total = ut->a;
    if (index < 0 || index >= total) return 0;
    const std::int64_t start = index >= 2 ? 2 : 0;
    const std::int64_t limit = start == 0 ? std::min<std::int64_t>(2, total) : total;
    ut->chunkContents = data + start;
    ut->chunkNativeStart = start;
    ut->chunkNativeLimit = limit;
    ut->chunkLength = static_cast<std::int32_t>(limit - start);
    ut->nativeIndexingLimit = ut->chunkLength;
    ut->chunkOffset = static_cast<std::int32_t>(index - start);
    return 1;
}

const GuestUTextFuncs g_concurrentUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestConcurrentAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

const GuestUTextFuncs g_searchReentrantUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestSearchReentrantAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

std::atomic<bool> g_crossSearchActive{false};
std::atomic<int> g_crossSearchCallbackCalls{0};
UStringSearch* g_crossSearchA = nullptr;
UStringSearch* g_crossSearchB = nullptr;

std::int64_t APS5_VABI GuestCrossSearchNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (g_crossSearchActive.load(std::memory_order_acquire)) {
        g_crossSearchCallbackCalls.fetch_add(1, std::memory_order_relaxed);
        UStringSearch* other = ut->b == 1 ? g_crossSearchB : g_crossSearchA;
        if (other) {
            usearch_reset_nid_postfix(other);
        }
    }
    return ut->a;
}

const GuestUTextFuncs g_crossSearchUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestCrossSearchNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

void TestCodeRabbitRegressions() {
    std::int32_t status = 0;

    RequireFault([&] { usearch_open_nid_postfix(reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, u"abc", 3, "en", nullptr, &status); },
                 "usearch_open huge bad pattern faults without upfront allocation");
    RequireFault([&] { usearch_open_nid_postfix(u"a", 1, reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, "en", nullptr, &status); },
                 "usearch_open huge bad text faults without upfront allocation");

    status = 0;
    UStringSearch* search = usearch_open_nid_postfix(u"CAT", -1, u"the cat sat", -1, "en", nullptr, &status);
    Require(status <= 0 && search != nullptr, "open search for borrowed collator test");

    RequireFault([&] { usearch_setPattern_nid_postfix(search, reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, &status); },
                 "usearch_setPattern huge bad pattern faults without upfront allocation");
    RequireFault([&] { usearch_setText_nid_postfix(search, reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, &status); },
                 "usearch_setText huge bad text faults without upfront allocation");

    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == Done && status == 0,
            "default tertiary collator does not match CAT to cat");

    UCollator* borrowed = usearch_getCollator_nid_postfix(search);
    Require(borrowed != nullptr, "usearch_getCollator returns registered collator");
    Require(ucol_getStrength_nid_postfix(borrowed) == 2, "borrowed collator starts at tertiary strength");
    ucol_setStrength_nid_postfix(borrowed, static_cast<UColAttributeValue>(0));
    Require(ucol_getStrength_nid_postfix(borrowed) == 0, "ucol_setStrength updates borrowed collator");

    usearch_reset_nid_postfix(search);
    status = 0;
    Require(usearch_next_nid_postfix(search, &status) == 4 && status <= 0,
            "primary strength on borrowed collator makes CAT match cat");

    RequireFault([&] { ucol_close_nid_postfix(borrowed); },
                 "ucol_close rejects borrowed collator");
    Require(ucol_getStrength_nid_postfix(borrowed) == 0,
            "borrowed collator remains registered and usable after failed ucol_close");

    status = 0;
    UBreakIterator* bi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
    Require(status == 0 && bi != nullptr, "open break iterator for reentry and retention tests");
    status = 0;
    UStringSearch* biSearch = usearch_open_nid_postfix(u"cat", -1, u"catnip cat", -1, "en", bi, &status);
    Require(status <= 0 && biSearch != nullptr, "open search with break iterator");

    for (int i = 0; i < 3; ++i) {
        status = 0;
        usearch_setText_nid_postfix(biSearch, u"bad", -2, &status);
        Require(status == IllegalArgument, "repeated invalid setText returns IllegalArgument");
        status = 0;
        usearch_setPattern_nid_postfix(biSearch, u"", 0, &status);
        Require(status == IllegalArgument, "repeated empty setPattern returns IllegalArgument");
    }
    status = 0;
    usearch_reset_nid_postfix(biSearch);
    Require(usearch_next_nid_postfix(biSearch, &status) == 7 && status == 0,
            "search and bound break iterator remain valid after repeated failed setters");

    const std::u16string reText = u"ab cd cat";
    GuestUTextLayout reUt = MakeGuestUText(reText);
    reUt.chunkNativeLimit = 2;
    reUt.chunkLength = 2;
    reUt.nativeIndexingLimit = 2;
    reUt.pFuncs = &g_searchReentrantUTextFuncs;
    status = 0;
    ubrk_setUText(bi, reinterpret_cast<UText*>(&reUt), &status);
    Require(status == 0, "attach reentrant UText to bound break iterator");

    g_reentrantSearch = biSearch;
    g_reentrantCollator = usearch_getCollator_nid_postfix(biSearch);
    g_reentrantSearchBi = bi;

    for (int mode = 1; mode <= 4; ++mode) {
        g_reentryMode = mode;
        usearch_reset_nid_postfix(biSearch);
        status = 0;
        RequireFault([&] { usearch_next_nid_postfix(biSearch, &status); },
                     "reentrant ICU call from bound break iterator callback faults without deadlocking");
    }

    g_reentryMode = 0;
    g_reentrantSearch = nullptr;
    g_reentrantCollator = nullptr;
    g_reentrantSearchBi = nullptr;

    {
        status = 0;
        UBreakIterator* concBi = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && concBi != nullptr, "open break iterator for concurrent lock-order test");
        status = 0;
        UStringSearch* concSearch = usearch_open_nid_postfix(u"cat", -1, u"ab cd cat", -1, "en", concBi, &status);
        Require(status <= 0 && concSearch != nullptr, "open search for concurrent lock-order test");
        UCollator* concColl = usearch_getCollator_nid_postfix(concSearch);
        Require(concColl != nullptr, "borrowed collator for concurrent lock-order test");

        const std::u16string concText = u"ab cd cat";
        GuestUTextLayout concUt = MakeGuestUText(concText);
        concUt.chunkNativeLimit = 2;
        concUt.chunkLength = 2;
        concUt.nativeIndexingLimit = 2;
        concUt.pFuncs = &g_concurrentUTextFuncs;
        status = 0;
        ubrk_setUText(concBi, reinterpret_cast<UText*>(&concUt), &status);
        Require(status == 0, "attach concurrent UText to bound break iterator");

        g_concurrentCollator = concColl;
        g_concurrentSearch = concSearch;
        g_concurrentCallbackCalls.store(0, std::memory_order_relaxed);
        std::atomic<bool> startFlag{false};
        std::atomic<bool> failed{false};

        std::thread breakThread([&] {
            g_concurrentBreakThreadId = std::this_thread::get_id();
            g_concurrentActive.store(true, std::memory_order_release);
            while (!startFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < 200; ++i) {
                try {
                    (void)ubrk_first(concBi);
                    (void)ubrk_last(concBi);
                } catch (const std::runtime_error& e) {
                    if (std::string_view(e.what()).find("called with an input the console module faults on")
                        == std::string_view::npos) {
                        failed.store(true, std::memory_order_release);
                    }
                } catch (...) {
                    failed.store(true, std::memory_order_release);
                }
            }
            g_concurrentActive.store(false, std::memory_order_release);
        });

        std::thread searchThread([&] {
            while (!startFlag.load(std::memory_order_acquire)) {}
            try {
                for (int i = 0; i < 200; ++i) {
                    std::int32_t tStatus = 0;
                    usearch_reset_nid_postfix(concSearch);
                    (void)usearch_next_nid_postfix(concSearch, &tStatus);
                    if (tStatus > 0) failed.store(true, std::memory_order_release);
                }
            } catch (...) {
                failed.store(true, std::memory_order_release);
            }
        });

        std::thread collatorThread([&] {
            while (!startFlag.load(std::memory_order_acquire)) {}
            try {
                for (int i = 0; i < 200; ++i) {
                    const auto s = ucol_getStrength_nid_postfix(concColl);
                    ucol_setStrength_nid_postfix(concColl, static_cast<UColAttributeValue>(s == 0 ? 2 : 0));
                }
            } catch (...) {
                failed.store(true, std::memory_order_release);
            }
        });

        while (!g_concurrentActive.load(std::memory_order_acquire)) {}
        startFlag.store(true, std::memory_order_release);
        breakThread.join();
        searchThread.join();
        collatorThread.join();

        g_concurrentCollator = nullptr;
        g_concurrentSearch = nullptr;
        Require(!failed.load(std::memory_order_acquire),
                "concurrent bound iterator UText->collator and search calls complete without deadlock or fault");
        Require(g_concurrentCallbackCalls.load(std::memory_order_relaxed) > 0,
                "concurrent UText callback invoked borrowed collator under iterator lock");
        ubrk_close(concBi);
    }

    {
        status = 0;
        UBreakIterator* biA = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biA != nullptr, "open biA for cross-iterator search deadlock test");
        status = 0;
        UBreakIterator* biB = ubrk_openRules_nid_postfix(u"[A-Za-z]+ {200};\n", -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biB != nullptr, "open biB for cross-iterator search deadlock test");

        status = 0;
        UStringSearch* searchA = usearch_open_nid_postfix(u"cat", -1, u"ab cd cat", -1, "en", biA, &status);
        Require(status <= 0 && searchA != nullptr, "open searchA bound to biA");
        status = 0;
        UStringSearch* searchB = usearch_open_nid_postfix(u"cat", -1, u"ab cd cat", -1, "en", biB, &status);
        Require(status <= 0 && searchB != nullptr, "open searchB bound to biB");

        const std::u16string crossText = u"ab cd cat";
        GuestUTextLayout utA = MakeGuestUText(crossText);
        utA.b = 1;
        utA.pFuncs = &g_crossSearchUTextFuncs;
        GuestUTextLayout utB = MakeGuestUText(crossText);
        utB.b = 2;
        utB.pFuncs = &g_crossSearchUTextFuncs;
        status = 0;
        ubrk_setUText(biA, reinterpret_cast<UText*>(&utA), &status);
        Require(status == 0, "attach cross-search UText to biA");
        status = 0;
        ubrk_setUText(biB, reinterpret_cast<UText*>(&utB), &status);
        Require(status == 0, "attach cross-search UText to biB");

        g_crossSearchA = searchA;
        g_crossSearchB = searchB;
        g_crossSearchCallbackCalls.store(0, std::memory_order_relaxed);
        std::atomic<bool> startFlag{false};
        std::atomic<bool> unexpectedError{false};
        g_crossSearchActive.store(true, std::memory_order_release);

        auto worker = [&](UBreakIterator* self) {
            while (!startFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < 200; ++i) {
                try {
                    (void)ubrk_last(self);
                } catch (const std::runtime_error& e) {
                    if (std::string_view(e.what()).find("called with an input the console module faults on")
                        == std::string_view::npos) {
                        unexpectedError.store(true, std::memory_order_release);
                    }
                } catch (...) {
                    unexpectedError.store(true, std::memory_order_release);
                }
            }
        };

        std::thread tA(worker, biA);
        std::thread tB(worker, biB);
        startFlag.store(true, std::memory_order_release);
        tA.join();
        tB.join();
        g_crossSearchActive.store(false, std::memory_order_release);
        g_crossSearchA = nullptr;
        g_crossSearchB = nullptr;

        Require(!unexpectedError.load(std::memory_order_acquire),
                "cross-iterator ubrk_last -> usearch_reset completes or faults cleanly without deadlock");
        Require(g_crossSearchCallbackCalls.load(std::memory_order_relaxed) > 0,
                "cross-iterator search callbacks executed");

        status = 0;
        usearch_setText_nid_postfix(searchA, u"catnip cat", -1, &status);
        Require(status == 0 && usearch_next_nid_postfix(searchA, &status) == 7 && status == 0,
                "searchA remains usable after cross-iterator contention test");
        status = 0;
        usearch_setText_nid_postfix(searchB, u"catnip cat", -1, &status);
        Require(status == 0 && usearch_next_nid_postfix(searchB, &status) == 7 && status == 0,
                "searchB remains usable after cross-iterator contention test");
        ubrk_close(biA);
        ubrk_close(biB);
    }

    status = 0;
    usearch_setText_nid_postfix(biSearch, u"catnip cat", -1, &status);
    Require(status == 0 && usearch_next_nid_postfix(biSearch, &status) == 7 && status == 0,
            "search remains usable after reentrant callback faults");
    ubrk_close(bi);
}

}

int main() {
    InstallCollationData();
    TestBasicSearch();
    TestAttributesAndOverlap();
    TestWithBreakIterator();
    TestInvalidGuestPointers();
    TestCodeRabbitRegressions();
    std::puts("ICU StringSearch behavior tests passed");
    return 0;
}
