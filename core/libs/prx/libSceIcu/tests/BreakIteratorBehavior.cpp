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
#include <type_traits>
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

static_assert(std::is_same_v<decltype(&ubrk_open), UBreakIterator* (APS5_VABI*)(std::int32_t, const char*, const char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_close), void (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_countAvailable), std::int32_t (APS5_VABI*)()>);
static_assert(std::is_same_v<decltype(&ubrk_getAvailable), const char* (APS5_VABI*)(std::int32_t)>);
static_assert(std::is_same_v<decltype(&ubrk_setText), void (APS5_VABI*)(UBreakIterator*, const char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_setUText), void (APS5_VABI*)(UBreakIterator*, UText*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_current), std::int32_t (APS5_VABI*)(const UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_first), std::int32_t (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_last), std::int32_t (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_next), std::int32_t (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_previous), std::int32_t (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_following), std::int32_t (APS5_VABI*)(UBreakIterator*, std::int32_t)>);
static_assert(std::is_same_v<decltype(&ubrk_preceding), std::int32_t (APS5_VABI*)(UBreakIterator*, std::int32_t)>);
static_assert(std::is_same_v<decltype(&ubrk_isBoundary), std::int8_t (APS5_VABI*)(UBreakIterator*, std::int32_t)>);
static_assert(std::is_same_v<decltype(&ubrk_getRuleStatus), std::int32_t (APS5_VABI*)(UBreakIterator*)>);
static_assert(std::is_same_v<decltype(&ubrk_openRules_nid_postfix), UBreakIterator* (APS5_VABI*)(const char16_t*, std::int32_t, const char16_t*, std::int32_t, UParseError*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_openBinaryRules_nid_postfix), UBreakIterator* (APS5_VABI*)(const std::uint8_t*, std::int32_t, const char16_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_getBinaryRules_nid_postfix), std::int32_t (APS5_VABI*)(UBreakIterator*, std::uint8_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_safeClone_nid_postfix), UBreakIterator* (APS5_VABI*)(const UBreakIterator*, void*, std::int32_t*, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_getRuleStatusVec_nid_postfix), std::int32_t (APS5_VABI*)(UBreakIterator*, std::int32_t*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_getLocaleByType_nid_postfix), const char* (APS5_VABI*)(const UBreakIterator*, std::int32_t, std::int32_t*)>);
static_assert(std::is_same_v<decltype(&ubrk_refreshUText_nid_postfix), void (APS5_VABI*)(UBreakIterator*, UText*, std::int32_t*)>);

namespace {

constexpr std::int32_t Done = -1;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t InvalidFormat = 3;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t UnsupportedError = 16;
constexpr std::int32_t SafeCloneAllocatedWarning = -126;
constexpr std::size_t HeaderWords = 7;

struct ParseErrorBuf {
    std::int32_t line;
    std::int32_t offset;
    char16_t preContext[16];
    char16_t postContext[16];
};

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "ICU BreakIterator test failed: %s\n", message);
    std::fflush(stderr);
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

constexpr std::uint32_t GuestUTextMagic = 0x345ad82cu;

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

std::vector<std::int32_t> CollectBreaks(UBreakIterator* bi) {
    std::vector<std::int32_t> breaks;
    std::int32_t pos = ubrk_first(bi);
    while (pos != Done) {
        breaks.push_back(pos);
        pos = ubrk_next(bi);
    }
    return breaks;
}

void TestRulesAndIteration() {
    const char16_t rules[] = u"[A-Za-z]+ {200};\n[0-9]+ {100};\n";
    const char16_t text[] = u"abc 123 def";
    std::int32_t status = 0;
    ParseErrorBuf parseErr{};
    UBreakIterator* bi = ubrk_openRules_nid_postfix(
        rules, -1, text, -1, reinterpret_cast<UParseError*>(&parseErr), &status);
    Require(status == 0 && bi != nullptr, "ubrk_openRules succeeded");

    const auto breaks = CollectBreaks(bi);
    const std::vector<std::int32_t> expected{0, 3, 4, 7, 8, 11};
    Require(breaks == expected, "rule breaks match expected positions");

    Require(ubrk_first(bi) == 0, "ubrk_first");
    Require(ubrk_current(bi) == 0, "ubrk_current at start");
    Require(ubrk_next(bi) == 3, "ubrk_next to 3");
    Require(ubrk_getRuleStatus(bi) == 200, "word rule status 200");

    std::int32_t statusVec[4]{};
    status = 0;
    const std::int32_t vecCount = ubrk_getRuleStatusVec_nid_postfix(bi, statusVec, 4, &status);
    Require(status == 0 && vecCount == 1 && statusVec[0] == 200, "getRuleStatusVec returns 200");

    status = 0;
    const std::int32_t overflowCount = ubrk_getRuleStatusVec_nid_postfix(bi, statusVec, 0, &status);
    Require(status == BufferOverflow && overflowCount == 1, "getRuleStatusVec overflow");

    Require(ubrk_next(bi) == 4, "ubrk_next to 4");
    Require(ubrk_next(bi) == 7, "ubrk_next to 7");
    Require(ubrk_getRuleStatus(bi) == 100, "number rule status 100");
    Require(ubrk_previous(bi) == 4, "ubrk_previous to 4");
    Require(ubrk_last(bi) == 11, "ubrk_last to 11");
    Require(ubrk_following(bi, 4) == 7, "ubrk_following(4) == 7");
    Require(ubrk_preceding(bi, 7) == 4, "ubrk_preceding(7) == 4");
    Require(ubrk_isBoundary(bi, 3) != 0, "isBoundary(3) true");
    Require(ubrk_isBoundary(bi, 1) == 0, "isBoundary(1) false");

    const char16_t text2[] = u"99 hi";
    status = 0;
    ubrk_setText(bi, text2, 5, &status);
    Require(status == 0, "ubrk_setText succeeded");
    const std::vector<std::int32_t> expected2{0, 2, 3, 5};
    Require(CollectBreaks(bi) == expected2, "setText breaks match");

    status = 0;
    const std::int32_t binLen = ubrk_getBinaryRules_nid_postfix(bi, nullptr, 0, &status);
    Require(status == 0 && binLen > 0, "getBinaryRules preflight");

    std::vector<std::uint8_t> smallBuf(4);
    status = 0;
    const std::int32_t binOverflow = ubrk_getBinaryRules_nid_postfix(bi, smallBuf.data(), 4, &status);
    Require(status == BufferOverflow && binOverflow == binLen, "getBinaryRules overflow");

    std::vector<std::uint8_t> binBuf(static_cast<std::size_t>(binLen));
    status = 0;
    const std::int32_t binWritten = ubrk_getBinaryRules_nid_postfix(bi, binBuf.data(), binLen, &status);
    Require(status == 0 && binWritten == binLen, "getBinaryRules copy");

    status = 0;
    UBreakIterator* fromBin = ubrk_openBinaryRules_nid_postfix(binBuf.data(), binLen, text, -1, &status);
    Require(status == 0 && fromBin != nullptr, "openBinaryRules succeeded");
    Require(CollectBreaks(fromBin) == expected, "binary rules breaks match original");

    std::int32_t cloneSize = 0;
    status = 0;
    Require(ubrk_safeClone_nid_postfix(fromBin, nullptr, &cloneSize, &status) == nullptr, "safeClone preflight null");
    Require(status == 0 && cloneSize == 1, "safeClone preflight size");

    cloneSize = 64;
    status = 0;
    UBreakIterator* cloned = ubrk_safeClone_nid_postfix(fromBin, nullptr, &cloneSize, &status);
    Require(cloned != nullptr && status == SafeCloneAllocatedWarning && cloneSize == 1, "safeClone with bufferSize");

    status = 0;
    UBreakIterator* cloned2 = ubrk_safeClone_nid_postfix(fromBin, nullptr, nullptr, &status);
    Require(cloned2 != nullptr && status == 0, "safeClone without bufferSize");

    ubrk_close(fromBin);
    Require(CollectBreaks(cloned) == expected, "cloned survives closing original");
    Require(CollectBreaks(cloned2) == expected, "cloned2 survives closing original");

    ubrk_close(cloned);
    ubrk_close(cloned2);
    ubrk_close(bi);
    ubrk_close(nullptr);
}

void TestUTextBridge() {
    const char16_t rules[] = u"[A-Za-z]+ {200};\n[0-9]+ {100};\n";
    std::int32_t status = 0;
    UBreakIterator* bi = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
    Require(status == 0 && bi != nullptr, "openRules for UText test");

    const std::u16string textA = u"foo 42";
    GuestUTextLayout utA = MakeGuestUText(textA);
    status = 0;
    ubrk_setUText(bi, reinterpret_cast<UText*>(&utA), &status);
    Require(status == 0, "ubrk_setUText succeeded");
    Require(ubrk_first(bi) == 0, "UText first == 0");
    Require(ubrk_next(bi) == 3, "UText next == 3");
    Require(ubrk_getRuleStatus(bi) == 200, "UText rule status 200");

    const std::u16string textB = u"foo 42";
    GuestUTextLayout utB = MakeGuestUText(textB);
    status = 0;
    ubrk_refreshUText_nid_postfix(bi, reinterpret_cast<UText*>(&utB), &status);
    Require(status == 0, "ubrk_refreshUText succeeded");
    Require(ubrk_current(bi) == 3, "refreshUText preserves position");
    Require(ubrk_next(bi) == 4, "UText next after refresh == 4");
    Require(ubrk_next(bi) == 6, "UText next after refresh == 6");
    Require(ubrk_getRuleStatus(bi) == 100, "UText rule status 100");

    status = 0;
    ubrk_refreshUText_nid_postfix(bi, nullptr, &status);
    Require(status == IllegalArgument, "refreshUText null sets IllegalArgument");

    ubrk_close(bi);
}

void TestErrorsAndGuestPointers() {
    const char16_t badRules[] = u"[[unterminated";
    ParseErrorBuf parseErr{};
    std::int32_t status = 0;
    Require(ubrk_openRules_nid_postfix(badRules, -1, nullptr, 0, reinterpret_cast<UParseError*>(&parseErr), &status) == nullptr,
            "invalid rules returns null");
    Require(status > 0, "invalid rules sets error status");

    Require(ubrk_openRules_nid_postfix(u"[a-z]+;", -1, nullptr, 0, nullptr, nullptr) == nullptr,
            "openRules null status returns null");
    Require(ubrk_safeClone_nid_postfix(nullptr, nullptr, nullptr, nullptr) == nullptr,
            "safeClone null status returns null");

    status = 0;
    Require(ubrk_open(99, "en", nullptr, 0, &status) == nullptr && status == IllegalArgument,
            "ubrk_open invalid type");

    status = 0;
    Require(ubrk_openBinaryRules_nid_postfix(nullptr, 10, nullptr, 0, &status) == nullptr && status == IllegalArgument,
            "openBinaryRules null ptr");

    status = 0;
    Require(ubrk_openBinaryRules_nid_postfix(reinterpret_cast<const std::uint8_t*>("abc"), -1, nullptr, 0, &status) == nullptr
                && status == IllegalArgument,
            "openBinaryRules negative len");

    status = 0;
    Require(ubrk_getLocaleByType_nid_postfix(nullptr, 0, &status) == nullptr && status == IllegalArgument,
            "getLocaleByType null bi");

    status = 0;
    Require(ubrk_getBinaryRules_nid_postfix(nullptr, nullptr, 0, &status) == 0 && status == IllegalArgument,
            "getBinaryRules null bi");

    status = 0;
    UBreakIterator* bi = ubrk_openRules_nid_postfix(u"[a-z]+;", -1, u"abc", 3, nullptr, &status);
    Require(status == 0 && bi != nullptr, "openRules for pointer checks");

    auto* badStatus = reinterpret_cast<std::int32_t*>(0x10);
    RequireFault([&] { ubrk_open(0, "en", nullptr, 0, nullptr); }, "ubrk_open null status faults");
    RequireFault([&] { ubrk_open(0, "en", nullptr, 0, badStatus); }, "ubrk_open bad status faults");
    RequireFault([&] { ubrk_open(0, reinterpret_cast<const char*>(0x10), nullptr, 0, &status); }, "ubrk_open bad locale faults");
    RequireFault([&] { ubrk_setText(bi, reinterpret_cast<const char16_t*>(0x10), 4, &status); }, "ubrk_setText bad text faults");
    RequireFault([&] { ubrk_setUText(bi, nullptr, &status); }, "ubrk_setUText null text faults");
    RequireFault([&] { ubrk_setUText(bi, reinterpret_cast<UText*>(0x10), &status); }, "ubrk_setUText bad text faults");
    RequireFault([&] { ubrk_refreshUText_nid_postfix(bi, reinterpret_cast<UText*>(0x10), &status); }, "ubrk_refreshUText bad text faults");
    RequireFault([&] { ubrk_openBinaryRules_nid_postfix(reinterpret_cast<const std::uint8_t*>(0x10), 8, nullptr, 0, &status); },
                 "ubrk_openBinaryRules bad ptr faults");
    RequireFault([&] { ubrk_getRuleStatusVec_nid_postfix(bi, reinterpret_cast<std::int32_t*>(0x10), 4, &status); },
                 "ubrk_getRuleStatusVec bad out faults");
    status = 0;
    const std::int32_t binLen = ubrk_getBinaryRules_nid_postfix(bi, nullptr, 0, &status);
    Require(status == 0 && binLen > 0, "preflight binary rules len for bad out");
    RequireFault([&] { ubrk_getBinaryRules_nid_postfix(bi, reinterpret_cast<std::uint8_t*>(0x10), binLen, &status); },
                 "ubrk_getBinaryRules bad out faults");

    auto* fakeBi = reinterpret_cast<UBreakIterator*>(0x10);
    RequireFault([&] { ubrk_close(fakeBi); }, "ubrk_close fake handle faults");
    RequireFault([&] { ubrk_current(fakeBi); }, "ubrk_current fake handle faults");
    RequireFault([&] { ubrk_first(fakeBi); }, "ubrk_first fake handle faults");
    RequireFault([&] { ubrk_last(fakeBi); }, "ubrk_last fake handle faults");
    RequireFault([&] { ubrk_next(fakeBi); }, "ubrk_next fake handle faults");
    RequireFault([&] { ubrk_previous(fakeBi); }, "ubrk_previous fake handle faults");
    RequireFault([&] { ubrk_following(fakeBi, 0); }, "ubrk_following fake handle faults");
    RequireFault([&] { ubrk_preceding(fakeBi, 0); }, "ubrk_preceding fake handle faults");
    RequireFault([&] { ubrk_isBoundary(fakeBi, 0); }, "ubrk_isBoundary fake handle faults");
    RequireFault([&] { ubrk_getRuleStatus(fakeBi); }, "ubrk_getRuleStatus fake handle faults");

    {
        ReadOnlyPage page;
        auto* roStatus = page.Set<std::int32_t>(0);
        page.Protect();
        RequireFault([&] { ubrk_open(99, "en", nullptr, 0, roStatus); }, "ubrk_open read-only status faults");
        Require(*roStatus == 0, "ro status unchanged");
    }

    ubrk_close(bi);
    RequireFault([&] { ubrk_close(bi); }, "double close faults");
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

std::vector<std::uint8_t> ReadFileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    Require(in.good(), "open brk data file");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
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

void TestLocaleOpenWithData() {
    const std::string dir = ANYPS5_ICU_BRKITR_DATA_DIR;
    const std::string prefix = std::string(U_ICUDATA_NAME) + "/";
    static const std::vector<std::uint8_t> commonData = BuildCommonData({
        {prefix + "brkitr/root.res", SwapDataFile(dir + "/root.res", false)},
        {prefix + "brkitr/en.res", SwapDataFile(dir + "/en.res", false)},
        {prefix + "brkitr/res_index.res", SwapDataFile(dir + "/res_index.res", false)},
        {prefix + "brkitr/char.brk", SwapDataFile(dir + "/char.brk", true)},
        {prefix + "brkitr/word.brk", SwapDataFile(dir + "/word.brk", true)},
        {prefix + "brkitr/line.brk", SwapDataFile(dir + "/line.brk", true)},
        {prefix + "brkitr/sent.brk", SwapDataFile(dir + "/sent.brk", true)},
        {prefix + "brkitr/title.brk", SwapDataFile(dir + "/title.brk", true)},
    });

    std::int32_t status = 0;
    udata_setCommonData_nid_postfix(commonData.data(), &status);
    Require(status == 0, "udata_setCommonData succeeded");

    const char16_t wordText[] = u"Hello, world!";
    status = 0;
    UBreakIterator* wordBi = ubrk_open(1, "en", wordText, -1, &status);
    Require(status <= 0 && wordBi != nullptr, "ubrk_open word succeeded");
    const std::vector<std::int32_t> expectedWord{0, 5, 6, 7, 12, 13};
    Require(CollectBreaks(wordBi) == expectedWord, "word breaks match");

    status = 0;
    const char* validLocale = ubrk_getLocaleByType_nid_postfix(wordBi, 1, &status);
    Require(status <= 0 && validLocale != nullptr, "getLocaleByType valid");
    ubrk_close(wordBi);

    const char16_t charText[] = u"e\u0301x";
    status = 0;
    UBreakIterator* charBi = ubrk_open(0, nullptr, charText, -1, &status);
    Require(status <= 0 && charBi != nullptr, "ubrk_open char with null locale succeeded");
    const std::vector<std::int32_t> expectedChar{0, 2, 3};
    Require(CollectBreaks(charBi) == expectedChar, "combining mark grapheme cluster");
    ubrk_close(charBi);

    const char16_t sentText[] = u"Hi. Bye!";
    status = 0;
    UBreakIterator* sentBi = ubrk_open(3, "en", sentText, -1, &status);
    Require(status <= 0 && sentBi != nullptr, "ubrk_open sentence succeeded");
    const std::vector<std::int32_t> expectedSent{0, 4, 8};
    Require(CollectBreaks(sentBi) == expectedSent, "sentence breaks match");
    ubrk_close(sentBi);

    const std::int32_t availCount = ubrk_countAvailable();
    Require(availCount >= 0, "ubrk_countAvailable non-negative");
    if (availCount > 0) {
        RequireFault([] { ubrk_getAvailable(-1); }, "ubrk_getAvailable(-1) faults with locale data");
        RequireFault([availCount] { ubrk_getAvailable(availCount); }, "ubrk_getAvailable(count) faults with locale data");
    } else {
        Require(ubrk_getAvailable(-1) == nullptr, "ubrk_getAvailable(-1) is null");
        Require(ubrk_getAvailable(availCount) == nullptr, "ubrk_getAvailable(count) is null");
    }

    status = 0;
    Require(ubrk_open(1, "en", wordText, -2, &status) == nullptr && status == IllegalArgument,
            "ubrk_open textLength=-2 closes iterator and returns null");
}

int g_clonedUTextLiveCount = 0;
int g_clonedUTextHeapAllocCount = 0;
int g_clonedUTextHeapFreeCount = 0;
void* g_unrelatedAllocation = nullptr;
bool g_unrelatedAllocationFreed = false;
GuestUTextLayout* g_lastAdoptedClone = nullptr;
void* g_readOnlyCloneTarget = nullptr;

void* APS5_VABI TestIcuAllocate(const void*, std::size_t size) {
    ++g_clonedUTextHeapAllocCount;
    return std::malloc(size);
}

void* APS5_VABI TestIcuReallocate(const void*, void* ptr, std::size_t size) {
    return std::realloc(ptr, size);
}

std::atomic<bool> g_freeHookActive{false};
std::atomic<bool> g_freeHookFaulted{false};
UBreakIterator* g_freeHookTargetBi = nullptr;

void APS5_VABI TestIcuFree(const void*, void* ptr) {
    if (ptr && ptr == g_unrelatedAllocation) {
        g_unrelatedAllocationFreed = true;
    }
    if (ptr && g_freeHookActive.load(std::memory_order_acquire) && g_freeHookTargetBi) {
        try {
            (void)ubrk_last(g_freeHookTargetBi);
        } catch (const std::runtime_error& e) {
            if (std::string_view(e.what()).find("called with an input the console module faults on")
                != std::string_view::npos) {
                g_freeHookFaulted.store(true, std::memory_order_release);
            }
        }
    }
    if (ptr) ++g_clonedUTextHeapFreeCount;
    std::free(ptr);
}

void* APS5_VABI GuestCloneableClone(void* dest, const void* srcPtr, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    const auto* src = static_cast<const GuestUTextLayout*>(srcPtr);
    auto* copy = dest ? static_cast<GuestUTextLayout*>(dest)
                      : static_cast<GuestUTextLayout*>(uprv_malloc_nid_postfix(sizeof(GuestUTextLayout)));
    if (!copy) return nullptr;
    *copy = *src;
    if (!dest) {
        copy->flags = 1 | 4;
        g_lastAdoptedClone = copy;
        ++g_clonedUTextLiveCount;
    }
    return copy;
}

void* APS5_VABI GuestReadOnlyClone(void* dest, const void*, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    return g_readOnlyCloneTarget;
}

void* APS5_VABI GuestForgedExtraClone(void* dest, const void* srcPtr, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    const auto* src = static_cast<const GuestUTextLayout*>(srcPtr);
    auto* copy = dest ? static_cast<GuestUTextLayout*>(dest)
                      : static_cast<GuestUTextLayout*>(uprv_malloc_nid_postfix(sizeof(GuestUTextLayout)));
    if (!copy) return nullptr;
    *copy = *src;
    if (!dest) {
        copy->flags = 1 | 2 | 4;
        copy->pExtra = g_unrelatedAllocation;
        copy->extraSize = 64;
        ++g_clonedUTextLiveCount;
    }
    return copy;
}

void APS5_VABI GuestCloneableClose(void*) {
    --g_clonedUTextLiveCount;
}

const GuestUTextFuncs g_cloneableUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestCloneableClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestCloneableClose,
    nullptr,
    nullptr,
    nullptr,
};

const GuestUTextFuncs g_readOnlyCloneUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestReadOnlyClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestCloneableClose,
    nullptr,
    nullptr,
    nullptr,
};

const GuestUTextFuncs g_forgedExtraCloneUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestForgedExtraClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestCloneableClose,
    nullptr,
    nullptr,
    nullptr,
};

std::int8_t APS5_VABI GuestFailingAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    if (index > 0) {
        ut->chunkContents = reinterpret_cast<const char16_t*>(0x10);
        ut->chunkLength = 64;
        ut->chunkOffset = 0;
        ut->nativeIndexingLimit = 64;
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = 64;
        return 1;
    }
    return GuestAccess(utPtr, index, forward);
}

const GuestUTextFuncs g_failingChunkUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestFailingAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

std::int8_t APS5_VABI GuestEmptySuccessAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    if (index > 0) {
        ut->chunkContents = nullptr;
        ut->chunkLength = 0;
        ut->chunkOffset = 0;
        ut->nativeIndexingLimit = 0;
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = 0;
        return 1;
    }
    return GuestAccess(utPtr, index, forward);
}

const GuestUTextFuncs g_emptySuccessUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestEmptySuccessAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

std::int8_t APS5_VABI GuestBadForwardOffsetAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    const std::int8_t ok = GuestAccess(utPtr, index, forward);
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    if (forward && index > 0 && ok) {
        ut->chunkOffset = ut->chunkLength;
        return 1;
    }
    return ok;
}

const GuestUTextFuncs g_badForwardOffsetUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestBadForwardOffsetAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

std::int8_t APS5_VABI GuestBadBackwardOffsetAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    const std::int64_t length = ut->a;
    if (forward) {
        if (index < 0) index = 0;
        if (index >= length) {
            ut->chunkContents = static_cast<const char16_t*>(ut->context) + length;
            ut->chunkNativeStart = length;
            ut->chunkNativeLimit = length;
            ut->chunkLength = 0;
            ut->nativeIndexingLimit = 0;
            ut->chunkOffset = 0;
            return 0;
        }
        ut->chunkContents = static_cast<const char16_t*>(ut->context) + index;
        ut->chunkNativeStart = index;
        ut->chunkNativeLimit = index + 1;
        ut->chunkLength = 1;
        ut->nativeIndexingLimit = 1;
        ut->chunkOffset = 0;
        return 1;
    }
    const std::int8_t ok = GuestAccess(utPtr, index, forward);
    if (ok) {
        ut->chunkOffset = 0;
        return 1;
    }
    return ok;
}

const GuestUTextFuncs g_badBackwardOffsetUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestBadBackwardOffsetAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

void TestCodeRabbitRegressions();

void TestAuditRegressions() {
    const char16_t rules[] = u"[A-Za-z]+ {200};\n[0-9]+ {100};\n";
    const char16_t text[] = u"abc 123";
    std::int32_t status = 0;

    Require(ubrk_openRules_nid_postfix(rules, -1, text, -2, nullptr, &status) == nullptr && status == IllegalArgument,
            "openRules textLength=-2 closes iterator and returns null");

    status = 0;
    UBreakIterator* validBi = ubrk_openRules_nid_postfix(rules, -1, text, -1, nullptr, &status);
    Require(status == 0 && validBi != nullptr, "openRules valid for binary rules tests");

    status = 0;
    const std::int32_t binLen = ubrk_getBinaryRules_nid_postfix(validBi, nullptr, 0, &status);
    Require(status == 0 && binLen >= 80, "getBinaryRules length for regression tests");
    std::vector<std::uint8_t> validBin(static_cast<std::size_t>(binLen));
    status = 0;
    Require(ubrk_getBinaryRules_nid_postfix(validBi, validBin.data(), binLen, &status) == binLen && status == 0,
            "getBinaryRules copy for regression tests");

    status = 0;
    Require(ubrk_openBinaryRules_nid_postfix(validBin.data(), binLen, text, -2, &status) == nullptr
                && status == IllegalArgument,
            "openBinaryRules textLength=-2 closes iterator and returns null");

    {
        std::vector<std::uint8_t> truncated(validBin.begin(), validBin.begin() + 40);
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(truncated.data(), 40, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "truncated binary rules rejected with InvalidFormat");
    }
    {
        auto badLength = validBin;
        const std::uint32_t oversized = static_cast<std::uint32_t>(binLen) + 64u;
        std::memcpy(badLength.data() + 8, &oversized, sizeof(oversized));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badLength.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "oversized fLength rejected with InvalidFormat");
    }
    {
        auto badFTable = validBin;
        const std::uint32_t oobOffset = static_cast<std::uint32_t>(binLen) + 16u;
        std::memcpy(badFTable.data() + 16, &oobOffset, sizeof(oobOffset));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badFTable.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB fFTable rejected with InvalidFormat");
    }
    {
        auto badTrieOverflow = validBin;
        const std::uint32_t wrapOffset = 0xfffffff0u;
        const std::uint32_t wrapLen = 0x40u;
        std::memcpy(badTrieOverflow.data() + 32, &wrapOffset, sizeof(wrapOffset));
        std::memcpy(badTrieOverflow.data() + 36, &wrapLen, sizeof(wrapLen));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badTrieOverflow.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "overflowing fTrie rejected with InvalidFormat");
    }
    {
        auto badStatusTable = validBin;
        const std::uint32_t oobLen = static_cast<std::uint32_t>(binLen) + 100u;
        std::memcpy(badStatusTable.data() + 52, &oobLen, sizeof(oobLen));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badStatusTable.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB fStatusTable rejected with InvalidFormat");
    }
    {
        auto emptyRTable = validBin;
        const std::uint32_t zero = 0u;
        std::memcpy(emptyRTable.data() + 28, &zero, sizeof(zero));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(emptyRTable.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "empty fRTable rejected with InvalidFormat");
    }
    {
        auto emptyStatusTable = validBin;
        const std::uint32_t zero = 0u;
        std::memcpy(emptyStatusTable.data() + 52, &zero, sizeof(zero));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(emptyStatusTable.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "empty fStatusTable rejected with InvalidFormat");
    }
    {
        auto tinyStatusTable = validBin;
        const std::uint32_t four = 4u;
        std::memcpy(tinyStatusTable.data() + 52, &four, sizeof(four));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(tinyStatusTable.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "1-entry fStatusTable rejected with InvalidFormat");
    }
    {
        std::uint32_t fTableOff = 0;
        std::memcpy(&fTableOff, validBin.data() + 16, sizeof(fTableOff));
        std::uint32_t rowLen = 0;
        std::uint32_t lookAheadSize = 0;
        std::uint32_t flags = 0;
        std::memcpy(&rowLen, validBin.data() + fTableOff + 4, sizeof(rowLen));
        std::memcpy(&lookAheadSize, validBin.data() + fTableOff + 12, sizeof(lookAheadSize));
        std::memcpy(&flags, validBin.data() + fTableOff + 16, sizeof(flags));
        const bool use8Bits = (flags & 4u) != 0u;
        const std::size_t row1Off = static_cast<std::size_t>(fTableOff) + 20u + rowLen;
        const std::size_t elemSize = use8Bits ? 1u : 2u;

        auto badLookAhead = validBin;
        const std::uint16_t oobSlot = static_cast<std::uint16_t>(lookAheadSize < 2u ? 2u : lookAheadSize);
        if (use8Bits) {
            badLookAhead[row1Off + elemSize] = static_cast<std::uint8_t>(oobSlot);
        } else {
            std::memcpy(badLookAhead.data() + row1Off + elemSize, &oobSlot, sizeof(oobSlot));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badLookAhead.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB row fLookAhead slot rejected with InvalidFormat");

        auto lookAheadOne = validBin;
        const std::uint16_t one = 1u;
        if (use8Bits) {
            lookAheadOne[row1Off + elemSize] = 1u;
        } else {
            std::memcpy(lookAheadOne.data() + row1Off + elemSize, &one, sizeof(one));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(lookAheadOne.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "row fLookAhead==1 rejected with InvalidFormat");

        auto badAccepting = validBin;
        if (use8Bits) {
            badAccepting[row1Off] = static_cast<std::uint8_t>(oobSlot);
        } else {
            std::memcpy(badAccepting.data() + row1Off, &oobSlot, sizeof(oobSlot));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badAccepting.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB row fAccepting lookahead slot rejected with InvalidFormat");

        auto badTagsIdx = validBin;
        const std::uint16_t oobTag = use8Bits ? 250u : 60000u;
        if (use8Bits) {
            badTagsIdx[row1Off + 2u * elemSize] = static_cast<std::uint8_t>(oobTag);
        } else {
            std::memcpy(badTagsIdx.data() + row1Off + 2u * elemSize, &oobTag, sizeof(oobTag));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badTagsIdx.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB row fTagsIdx rejected with InvalidFormat");

        auto badNextState = validBin;
        const std::uint16_t oobState = use8Bits ? 250u : 60000u;
        if (use8Bits) {
            badNextState[row1Off + 3u * elemSize] = static_cast<std::uint8_t>(oobState);
        } else {
            std::memcpy(badNextState.data() + row1Off + 3u * elemSize, &oobState, sizeof(oobState));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badNextState.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB row fNextState rejected with InvalidFormat");

        std::uint32_t statusOff = 0;
        std::memcpy(&statusOff, validBin.data() + 48, sizeof(statusOff));
        auto badStatusCount = validBin;
        const std::int32_t hugeCount = 100000;
        std::memcpy(badStatusCount.data() + statusOff, &hugeCount, sizeof(hugeCount));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badStatusCount.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "overflowing statusTable record count rejected with InvalidFormat");

        std::uint32_t trieOff = 0;
        std::uint32_t trieLen = 0;
        std::uint32_t catCount = 0;
        std::memcpy(&catCount, validBin.data() + 12, sizeof(catCount));
        std::memcpy(&trieOff, validBin.data() + 32, sizeof(trieOff));
        std::memcpy(&trieLen, validBin.data() + 36, sizeof(trieLen));
        Require(trieOff > 0 && trieLen >= 16u + 2048u, "valid binary rules contain UCPTrie section");

        auto badTrieFastIdx = validBin;
        const std::uint16_t oobFastDataBlock = 0xffffu;
        std::memcpy(badTrieFastIdx.data() + trieOff + 16u, &oobFastDataBlock, sizeof(oobFastDataBlock));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badTrieFastIdx.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB UCPTrie fast index entry rejected with InvalidFormat");

        auto badTrieHighStart = validBin;
        const std::uint16_t highShifted = 0x800u;
        std::memcpy(badTrieHighStart.data() + trieOff + 14u, &highShifted, sizeof(highShifted));
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badTrieHighStart.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB UCPTrie supplementary index rejected with InvalidFormat");

        std::uint16_t trieOptions = 0;
        std::uint16_t trieIndexLen = 0;
        std::memcpy(&trieOptions, validBin.data() + trieOff + 4u, sizeof(trieOptions));
        std::memcpy(&trieIndexLen, validBin.data() + trieOff + 6u, sizeof(trieIndexLen));
        const std::uint32_t trieValueWidth = trieOptions & 7u;
        const std::size_t trieDataOff = trieOff + 16u + static_cast<std::size_t>(trieIndexLen) * 2u;
        auto badTrieCat = validBin;
        if (trieValueWidth == 2u) {
            badTrieCat[trieDataOff] = static_cast<std::uint8_t>(catCount);
        } else {
            const auto oobCat = static_cast<std::uint16_t>(catCount);
            std::memcpy(badTrieCat.data() + trieDataOff, &oobCat, sizeof(oobCat));
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(badTrieCat.data(), binLen, text, -1, &status) == nullptr
                    && status == InvalidFormat,
                "OOB UCPTrie category value rejected with InvalidFormat");

        std::uint16_t trieDataLenLow = 0;
        std::memcpy(&trieDataLenLow, validBin.data() + trieOff + 8u, sizeof(trieDataLenLow));
        const std::uint32_t trieDataLen = ((static_cast<std::uint32_t>(trieOptions) & 0xf000u) << 4u) | trieDataLenLow;
        const std::size_t trieDataBytes = static_cast<std::size_t>(trieDataLen) * (trieValueWidth == 2u ? 1u : 2u);
        for (const std::uint32_t lowCatCount : {1u, 2u}) {
            auto badCatCount = validBin;
            std::memcpy(badCatCount.data() + 12u, &lowCatCount, sizeof(lowCatCount));
            std::memset(badCatCount.data() + trieDataOff, 0, trieDataBytes);
            status = 0;
            Require(ubrk_openBinaryRules_nid_postfix(badCatCount.data(), binLen, text, -1, &status) == nullptr
                        && status == InvalidFormat,
                    "fCatCount < 3 rejected with InvalidFormat");
        }
    }

    {
        ReadOnlyPage page;
        auto* roStatus = page.Set<std::int32_t>(0);
        page.Protect();
        std::int32_t bufSize = 1;
        RequireFault([&] { ubrk_safeClone_nid_postfix(validBi, nullptr, &bufSize, roStatus); },
                     "ubrk_safeClone read-only status faults cleanly without leaking");
    }

    {
        GuestUTextFuncs badFuncs = g_guestUTextFuncs;
        int notCode = 0;
        badFuncs.nativeLength = reinterpret_cast<decltype(badFuncs.nativeLength)>(&notCode);
        const std::u16string sample = u"abc";
        GuestUTextLayout ut = MakeGuestUText(sample);
        ut.pFuncs = &badFuncs;
        status = 0;
        RequireFault([&] { ubrk_setUText(validBi, reinterpret_cast<UText*>(&ut), &status); },
                     "non-executable UTextFuncs callback faults");
    }

    {
        status = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TestIcuAllocate, TestIcuReallocate, TestIcuFree, &status);
        Require(status == 0, "u_setMemoryFunctions succeeds for cloneable UText test");
        g_clonedUTextLiveCount = 0;
        g_clonedUTextHeapAllocCount = 0;
        g_clonedUTextHeapFreeCount = 0;
        const std::u16string origText = u"hello world";
        const std::u16string reusedText = u"xy";
        GuestUTextLayout ut = MakeGuestUText(origText);
        ut.pFuncs = &g_cloneableUTextFuncs;

        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&ut), &status);
        Require(status == 0 && g_clonedUTextLiveCount == 1, "ubrk_setUText cloned guest UText");

        ut.context = reusedText.data();
        ut.a = static_cast<std::int64_t>(reusedText.size());
        ut.chunkContents = reusedText.data();
        ut.chunkNativeLimit = static_cast<std::int64_t>(reusedText.size());
        ut.chunkLength = static_cast<std::int32_t>(reusedText.size());
        ut.nativeIndexingLimit = static_cast<std::int32_t>(reusedText.size());

        Require(ubrk_last(validBi) == 11, "reusing source UText does not alter installed length");

        status = 0;
        UBreakIterator* cloned = ubrk_safeClone_nid_postfix(validBi, nullptr, nullptr, &status);
        Require(status == 0 && cloned != nullptr && g_clonedUTextLiveCount == 2,
                "ubrk_safeClone creates independent guest UText clone");

        Require(ubrk_first(validBi) == 0 && ubrk_next(validBi) == 5, "original advances to 5");
        Require(ubrk_last(cloned) == 11, "clone navigates independently to 11");
        Require(ubrk_current(validBi) == 5, "original cursor unaffected by clone");

        ubrk_close(cloned);
        Require(g_clonedUTextLiveCount == 1, "closing clone releases its guest UText clone");
    }

    {
        const std::u16string roText = u"readonly clone";
        ReadOnlyPage roClonePage;
        GuestUTextLayout roClone = MakeGuestUText(roText);
        roClone.flags = 1 | 4;
        roClone.pFuncs = &g_readOnlyCloneUTextFuncs;
        g_readOnlyCloneTarget = roClonePage.Set(roClone);
        roClonePage.Protect();

        GuestUTextLayout srcUt = MakeGuestUText(roText);
        srcUt.pFuncs = &g_readOnlyCloneUTextFuncs;
        status = 0;
        RequireFault([&] { ubrk_setUText(validBi, reinterpret_cast<UText*>(&srcUt), &status); },
                     "read-only guest UText clone rejected safely without crashing");
        g_readOnlyCloneTarget = nullptr;
    }

    {
        g_unrelatedAllocation = uprv_malloc_nid_postfix(64);
        Require(g_unrelatedAllocation != nullptr, "allocate unrelated live guest buffer");
        g_unrelatedAllocationFreed = false;
        g_lastAdoptedClone = nullptr;

        const std::u16string sample = u"tamper test";
        GuestUTextLayout ut = MakeGuestUText(sample);
        ut.pFuncs = &g_cloneableUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&ut), &status);
        Require(status == 0 && g_lastAdoptedClone != nullptr, "adopted clone ready for tamper test");

        g_lastAdoptedClone->pExtra = g_unrelatedAllocation;
        g_lastAdoptedClone->extraSize = 64;
        g_lastAdoptedClone->flags |= 2;

        status = 0;
        ubrk_setText(validBi, u"reset", 5, &status);
        Require(status == 0, "setText triggers teardown of tampered clone");
        Require(!g_unrelatedAllocationFreed, "post-adoption tampered pExtra did not free unrelated allocation");

        GuestUTextLayout forgedUt = MakeGuestUText(sample);
        forgedUt.pFuncs = &g_forgedExtraCloneUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&forgedUt), &status);
        Require(status == 0, "forged-extra clone accepted without adopting untrusted pExtra");

        status = 0;
        ubrk_setText(validBi, u"reset2", 6, &status);
        Require(status == 0, "setText triggers teardown of forged-extra clone");
        Require(!g_unrelatedAllocationFreed, "clone-time forged pExtra did not free unrelated allocation");

        void* toFree = g_unrelatedAllocation;
        g_unrelatedAllocation = nullptr;
        uprv_free_nid_postfix(toFree);
    }

    {
        const std::u16string smallText = u"ab cd";
        GuestUTextLayout badChunkUt = MakeGuestUText(smallText);
        badChunkUt.chunkNativeLimit = 2;
        badChunkUt.chunkLength = 2;
        badChunkUt.nativeIndexingLimit = 2;
        badChunkUt.pFuncs = &g_failingChunkUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&badChunkUt), &status);
        Require(status == 0, "setUText with initial valid chunk succeeds");
        RequireFault([&] { ubrk_last(validBi); }, "unreadable chunk during access faults cleanly");
    }

    {
        const std::u16string smallText = u"ab cd";
        GuestUTextLayout emptyAccessUt = MakeGuestUText(smallText);
        emptyAccessUt.chunkNativeLimit = 2;
        emptyAccessUt.chunkLength = 2;
        emptyAccessUt.nativeIndexingLimit = 2;
        emptyAccessUt.pFuncs = &g_emptySuccessUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&emptyAccessUt), &status);
        Require(status == 0, "setUText with empty-access provider succeeds initially");
        RequireFault([&] { ubrk_last(validBi); }, "access returning true with empty chunk faults");
    }

    {
        const std::u16string smallText = u"ab cd";
        GuestUTextLayout badForwardUt = MakeGuestUText(smallText);
        badForwardUt.chunkNativeLimit = 2;
        badForwardUt.chunkLength = 2;
        badForwardUt.nativeIndexingLimit = 2;
        badForwardUt.pFuncs = &g_badForwardOffsetUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&badForwardUt), &status);
        Require(status == 0, "setUText with bad-forward provider succeeds initially");
        RequireFault([&] { ubrk_next(validBi); }, "forward access with chunkOffset==chunkLength faults");
    }

    {
        const std::u16string longText = u"ab cd ef gh ij kl mn op qr st uv";
        GuestUTextLayout badBackwardUt = MakeGuestUText(longText);
        badBackwardUt.chunkContents = longText.data();
        badBackwardUt.chunkNativeStart = 0;
        badBackwardUt.chunkNativeLimit = 1;
        badBackwardUt.chunkLength = 1;
        badBackwardUt.nativeIndexingLimit = 1;
        badBackwardUt.chunkOffset = 0;
        badBackwardUt.pFuncs = &g_badBackwardOffsetUTextFuncs;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&badBackwardUt), &status);
        Require(status == 0, "setUText with bad-backward provider succeeds initially");
        RequireFault([&] { ubrk_preceding(validBi, 25); }, "backward access with chunkOffset==0 faults");
    }

    {
        const std::u16string smallText = u"ab cd";
        GuestUTextLayout extraUt = MakeGuestUText(smallText);
        extraUt.extraSize = 32;
        status = 0;
        ubrk_setUText(validBi, reinterpret_cast<UText*>(&extraUt), &status);
        Require(status == UnsupportedError, "non-cloneable UText with extraSize!=0 rejected");
    }

    ubrk_close(validBi);
    Require(g_clonedUTextLiveCount == 0 && g_clonedUTextHeapAllocCount > 0
                && g_clonedUTextHeapFreeCount == g_clonedUTextHeapAllocCount,
            "all cloned guest UText instances closed and freed via utext_close");
    TestCodeRabbitRegressions();
    u_cleanup_nid_postfix();
}

UBreakIterator* g_reentrantBi = nullptr;
UText* g_reentrantTargetUText = nullptr;
int g_reentrantCloneCalls = 0;
int g_reentrantCloneMode = 0;
int g_reentrantPrepareCloneCalls = 0;
int g_reentrantAccessMode = 0;

void* APS5_VABI GuestReentrantClone(void* dest, const void* srcPtr, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    if (g_reentrantBi) {
        ++g_reentrantCloneCalls;
        if (g_reentrantCloneMode == 0) {
            (void)ubrk_current(g_reentrantBi);
        } else if (g_reentrantCloneMode == 1 && g_reentrantTargetUText) {
            std::int32_t nestedStatus = 0;
            ubrk_setUText(g_reentrantBi, g_reentrantTargetUText, &nestedStatus);
        } else if (g_reentrantCloneMode == 2 && g_reentrantTargetUText) {
            std::int32_t nestedStatus = 0;
            ubrk_refreshUText_nid_postfix(g_reentrantBi, g_reentrantTargetUText, &nestedStatus);
        } else if (g_reentrantCloneMode == 3) {
            std::int32_t nestedStatus = 0;
            ubrk_setText(g_reentrantBi, u"nested", 6, &nestedStatus);
        } else if (g_reentrantCloneMode == 4) {
            ubrk_close(g_reentrantBi);
        }
    }
    const auto* src = static_cast<const GuestUTextLayout*>(srcPtr);
    auto* copy = dest ? static_cast<GuestUTextLayout*>(dest)
                      : static_cast<GuestUTextLayout*>(uprv_malloc_nid_postfix(sizeof(GuestUTextLayout)));
    if (!copy) return nullptr;
    *copy = *src;
    if (!dest) copy->flags = 1 | 4;
    return copy;
}

std::atomic<bool> g_crossBiActive{false};
std::atomic<int> g_crossBiCallbackCalls{0};
UBreakIterator* g_crossBiA = nullptr;
UBreakIterator* g_crossBiB = nullptr;

std::int64_t APS5_VABI GuestCrossBiNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (g_crossBiActive.load(std::memory_order_acquire)) {
        g_crossBiCallbackCalls.fetch_add(1, std::memory_order_relaxed);
        UBreakIterator* other = ut->b == 1 ? g_crossBiB : g_crossBiA;
        if (other) {
            (void)ubrk_last(other);
        }
    }
    return ut->a;
}

const GuestUTextFuncs g_crossBiUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestCrossBiNativeLength,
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

void* APS5_VABI GuestCountingFailClone(void* dest, const void*, std::int8_t, std::int32_t* status) {
    ++g_reentrantPrepareCloneCalls;
    if (status) *status = UnsupportedError;
    return dest;
}

void APS5_VABI GuestReentrantClose(void*) {}

const GuestUTextFuncs g_reentrantCloneUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestReentrantClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

std::atomic<bool> g_holdBiEntered{false};
std::atomic<bool> g_holdBiRelease{false};

std::int64_t APS5_VABI GuestHoldNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    g_holdBiEntered.store(true, std::memory_order_release);
    while (!g_holdBiRelease.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    return ut->a;
}

const GuestUTextFuncs g_holdUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestHoldNativeLength,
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

UBreakIterator* g_contendedSetterTargetBi = nullptr;
UText* g_contendedSetterProbeUText = nullptr;
int g_contendedSetterMode = 0;

std::int64_t APS5_VABI GuestContendedSetterNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (g_contendedSetterTargetBi && g_contendedSetterProbeUText) {
        std::int32_t nestedStatus = 0;
        if (g_contendedSetterMode == 1) {
            ubrk_setUText(g_contendedSetterTargetBi, g_contendedSetterProbeUText, &nestedStatus);
        } else if (g_contendedSetterMode == 2) {
            ubrk_refreshUText_nid_postfix(g_contendedSetterTargetBi, g_contendedSetterProbeUText, &nestedStatus);
        }
    }
    return ut->a;
}

const GuestUTextFuncs g_contendedSetterUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestContendedSetterNativeLength,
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

UBreakIterator* g_sharedReentryCloneBi = nullptr;
bool g_sharedReentryArmed = false;

std::int64_t APS5_VABI GuestSharedReentryNativeLength(void* utPtr) {
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (g_sharedReentryArmed && g_sharedReentryCloneBi) {
        g_sharedReentryArmed = false;
        (void)ubrk_last(g_sharedReentryCloneBi);
    }
    return ut->a;
}

const GuestUTextFuncs g_sharedNoCloneChildFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestSharedReentryNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

void* APS5_VABI GuestSharedParentClone(void* dest, const void* srcPtr, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    const auto* src = static_cast<const GuestUTextLayout*>(srcPtr);
    auto* copy = dest ? static_cast<GuestUTextLayout*>(dest)
                      : static_cast<GuestUTextLayout*>(uprv_malloc_nid_postfix(sizeof(GuestUTextLayout)));
    if (!copy) return nullptr;
    *copy = *src;
    copy->pFuncs = &g_sharedNoCloneChildFuncs;
    if (!dest) copy->flags = 1 | 4;
    return copy;
}

const GuestUTextFuncs g_sharedParentCloneFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestSharedParentClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

constexpr char16_t g_sharedChunk0[] = u"abc ";
constexpr char16_t g_sharedChunk1[] = u"def ";
constexpr char16_t g_sharedChunkCombined[] = u"abc def ";
constexpr char16_t g_sharedChunkTampered[] = u"xyz def ";
constexpr char16_t g_sharedChunkShort[] = u"ab";
constexpr char16_t g_sharedChunkMidOverlap[] = u"bc ";
constexpr char16_t g_sharedChunkTailShort[] = u"de";
int g_sharedMapOffsetCalls = 0;
int g_sharedMapNativeCalls = 0;
int g_sharedUnexpectedMapperCalls = 0;
int g_sharedEarlierInitialReturns = 0;
int g_sharedChunkMode = 0;

std::int64_t APS5_VABI GuestSharedChunkNativeLength(void*) {
    return g_sharedChunkMode == 8 || g_sharedChunkMode == 9 ? 12 : 20;
}

std::int8_t APS5_VABI GuestSharedChunkAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    auto* ut = static_cast<GuestUTextLayout*>(utPtr);
    auto loadChunk0 = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunk0;
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = 8;
        ut->chunkLength = 4;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    auto loadChunk1 = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunk1;
        ut->chunkNativeStart = 8;
        ut->chunkNativeLimit = 20;
        ut->chunkLength = 4;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    auto loadChunk1Direct = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunk1;
        ut->chunkNativeStart = 8;
        ut->chunkNativeLimit = 12;
        ut->chunkLength = 4;
        ut->nativeIndexingLimit = 4;
        ut->chunkOffset = offset;
    };
    auto loadCombined = [&](const char16_t* chars, std::int32_t offset, std::int64_t limit = 20) {
        ut->chunkContents = chars;
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = limit;
        ut->chunkLength = 8;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    auto loadShort = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunkShort;
        ut->chunkNativeStart = 0;
        ut->chunkNativeLimit = 4;
        ut->chunkLength = 2;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    auto loadMidOverlap = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunkMidOverlap;
        ut->chunkNativeStart = 2;
        ut->chunkNativeLimit = 8;
        ut->chunkLength = 3;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    auto loadTailShort = [&](std::int32_t offset) {
        ut->chunkContents = g_sharedChunkTailShort;
        ut->chunkNativeStart = 8;
        ut->chunkNativeLimit = 14;
        ut->chunkLength = 2;
        ut->nativeIndexingLimit = 0;
        ut->chunkOffset = offset;
    };
    if (g_sharedChunkMode == 1) {
        loadChunk1(0);
        return 1;
    }
    if (g_sharedChunkMode == 8 || g_sharedChunkMode == 9) {
        if (forward) {
            if (index < 0) index = 0;
            if (index >= 12) {
                loadChunk1Direct(4);
                return 0;
            }
            if (g_sharedChunkMode == 8) {
                const std::int32_t off = index < 8 ? static_cast<std::int32_t>(index / 2)
                                                   : 4 + static_cast<std::int32_t>(index - 8);
                loadCombined(g_sharedChunkCombined, off, 12);
                return 1;
            }
            if (index < 8) {
                loadChunk0(static_cast<std::int32_t>(index / 2));
                return 1;
            }
            loadChunk1Direct(static_cast<std::int32_t>(index - 8));
            return 1;
        }
        if (index <= 0) {
            loadChunk0(0);
            return 0;
        }
        if (index > 12) index = 12;
        if (g_sharedChunkMode == 8) {
            const std::int32_t off = index <= 8 ? static_cast<std::int32_t>(index / 2)
                                                : 4 + static_cast<std::int32_t>(index - 8);
            loadCombined(g_sharedChunkCombined, off, 12);
            return 1;
        }
        if (index <= 8) {
            loadChunk0(static_cast<std::int32_t>(index / 2));
            return 1;
        }
        loadChunk1Direct(static_cast<std::int32_t>(index - 8));
        return 1;
    }
    if (forward) {
        if (index < 0) index = 0;
        if (index >= 20) {
            loadChunk1(4);
            return 0;
        }
        if (index < 8) {
            if (g_sharedChunkMode == 2) {
                loadCombined(g_sharedChunkCombined, static_cast<std::int32_t>(index / 2));
                return 1;
            }
            if (g_sharedChunkMode == 3) {
                loadCombined(g_sharedChunkTampered, static_cast<std::int32_t>(index / 2));
                return 1;
            }
            if ((g_sharedChunkMode == 4 || g_sharedChunkMode == 5 || g_sharedChunkMode == 7) && index < 4) {
                loadShort(static_cast<std::int32_t>(index / 2));
                return 1;
            }
            if (g_sharedChunkMode == 5) {
                loadMidOverlap(static_cast<std::int32_t>((index - 2) / 2));
                return 1;
            }
            if (g_sharedChunkMode == 7) {
                loadMidOverlap(0);
                return 1;
            }
            loadChunk0(static_cast<std::int32_t>(index / 2));
            return 1;
        }
        if (g_sharedChunkMode == 6) {
            if (index < 14) {
                loadTailShort(static_cast<std::int32_t>((index - 8) / 3));
                return 1;
            }
            loadCombined(g_sharedChunkCombined, 4 + static_cast<std::int32_t>((index - 8) / 3));
            return 1;
        }
        if (g_sharedChunkMode == 10) {
            ++g_sharedEarlierInitialReturns;
            loadCombined(g_sharedChunkCombined, 4 + static_cast<std::int32_t>((index - 8) / 3));
            return 1;
        }
        if (g_sharedChunkMode == 11) {
            ++g_sharedEarlierInitialReturns;
            loadCombined(g_sharedChunkCombined, 0);
            return 1;
        }
        loadChunk1(static_cast<std::int32_t>((index - 8) / 3));
        return 1;
    }
    if (index <= 0) {
        loadChunk0(0);
        return 0;
    }
    if (index > 20) index = 20;
    if (index <= 8) {
        if (g_sharedChunkMode == 2) {
            loadCombined(g_sharedChunkCombined, static_cast<std::int32_t>(index / 2));
            return 1;
        }
        if (g_sharedChunkMode == 3) {
            loadCombined(g_sharedChunkTampered, static_cast<std::int32_t>(index / 2));
            return 1;
        }
        loadChunk0(static_cast<std::int32_t>(index / 2));
        return 1;
    }
    if (g_sharedChunkMode == 10) {
        ++g_sharedEarlierInitialReturns;
        loadCombined(g_sharedChunkCombined, 4 + static_cast<std::int32_t>((index - 8) / 3));
        return 1;
    }
    if (g_sharedChunkMode == 11) {
        ++g_sharedEarlierInitialReturns;
        loadCombined(g_sharedChunkCombined, 1);
        return 1;
    }
    loadChunk1(static_cast<std::int32_t>((index - 8) / 3));
    return 1;
}

std::int64_t APS5_VABI GuestSharedChunkMapOffsetToNative(const void* utPtr) {
    ++g_sharedMapOffsetCalls;
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (ut->chunkOffset <= ut->nativeIndexingLimit) {
        ++g_sharedUnexpectedMapperCalls;
    }
    if (ut->chunkNativeStart == 0) {
        if (ut->chunkOffset <= 4) {
            return static_cast<std::int64_t>(ut->chunkOffset) * 2;
        }
        if (ut->chunkNativeLimit == 12) {
            return 8 + static_cast<std::int64_t>(ut->chunkOffset - 4);
        }
        return 8 + static_cast<std::int64_t>(ut->chunkOffset - 4) * 3;
    }
    if (ut->chunkNativeStart == 2) {
        return 2 + static_cast<std::int64_t>(ut->chunkOffset) * 2;
    }
    return ut->chunkNativeStart + static_cast<std::int64_t>(ut->chunkOffset) * 3;
}

std::int32_t APS5_VABI GuestSharedChunkMapNativeIndexToUTF16(const void* utPtr, std::int64_t nativeIndex) {
    ++g_sharedMapNativeCalls;
    const auto* ut = static_cast<const GuestUTextLayout*>(utPtr);
    if (nativeIndex - ut->chunkNativeStart <= static_cast<std::int64_t>(ut->nativeIndexingLimit)) {
        ++g_sharedUnexpectedMapperCalls;
    }
    if (ut->chunkNativeStart == 0) {
        if (nativeIndex <= 8) {
            return static_cast<std::int32_t>(nativeIndex / 2);
        }
        if (ut->chunkNativeLimit == 12) {
            return 4 + static_cast<std::int32_t>(nativeIndex - 8);
        }
        return 4 + static_cast<std::int32_t>((nativeIndex - 8) / 3);
    }
    if (ut->chunkNativeStart == 2) {
        return static_cast<std::int32_t>((nativeIndex - 2) / 2);
    }
    return static_cast<std::int32_t>((nativeIndex - ut->chunkNativeStart) / 3);
}

const GuestUTextFuncs g_sharedChunkChildFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestSharedChunkNativeLength,
    GuestSharedChunkAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestSharedChunkMapOffsetToNative,
    GuestSharedChunkMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

void* APS5_VABI GuestSharedChunkParentClone(void* dest, const void* srcPtr, std::int8_t, std::int32_t* status) {
    if (*status > 0) return dest;
    const auto* src = static_cast<const GuestUTextLayout*>(srcPtr);
    auto* copy = dest ? static_cast<GuestUTextLayout*>(dest)
                      : static_cast<GuestUTextLayout*>(uprv_malloc_nid_postfix(sizeof(GuestUTextLayout)));
    if (!copy) return nullptr;
    *copy = *src;
    copy->pFuncs = &g_sharedChunkChildFuncs;
    if (!dest) copy->flags = 1 | 4;
    return copy;
}

const GuestUTextFuncs g_sharedChunkParentFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestSharedChunkParentClone,
    GuestSharedChunkNativeLength,
    GuestSharedChunkAccess,
    nullptr,
    nullptr,
    nullptr,
    GuestSharedChunkMapOffsetToNative,
    GuestSharedChunkMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

const GuestUTextFuncs g_countingFailCloneUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    GuestCountingFailClone,
    GuestNativeLength,
    GuestAccess,
    GuestExtract,
    nullptr,
    nullptr,
    GuestMapOffsetToNative,
    GuestMapNativeIndexToUTF16,
    GuestReentrantClose,
    nullptr,
    nullptr,
    nullptr,
};

std::int8_t APS5_VABI GuestReentrantAccess(void* utPtr, std::int64_t index, std::int8_t forward) {
    if (index > 0 && g_reentrantBi) {
        if (g_reentrantAccessMode == 0) {
            (void)ubrk_current(g_reentrantBi);
        } else if (g_reentrantAccessMode == 1 && g_reentrantTargetUText) {
            std::int32_t nestedStatus = 0;
            ubrk_setUText(g_reentrantBi, g_reentrantTargetUText, &nestedStatus);
        } else if (g_reentrantAccessMode == 2 && g_reentrantTargetUText) {
            std::int32_t nestedStatus = 0;
            ubrk_refreshUText_nid_postfix(g_reentrantBi, g_reentrantTargetUText, &nestedStatus);
        }
    }
    return GuestAccess(utPtr, index, forward);
}

const GuestUTextFuncs g_reentrantAccessUTextFuncs = {
    static_cast<std::int32_t>(sizeof(GuestUTextFuncs)),
    0,
    0,
    0,
    nullptr,
    GuestNativeLength,
    GuestReentrantAccess,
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
    const char16_t rules[] = u"[A-Za-z]+ {200};\n[0-9]+ {100};\n";
    const char16_t text[] = u"abc 123";
    std::int32_t status = 0;

    RequireFault([&] { ubrk_open(1, "en", reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, &status); },
                 "ubrk_open huge bad text faults without upfront allocation");
    RequireFault([&] { ubrk_openRules_nid_postfix(reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, text, 7, nullptr, &status); },
                 "ubrk_openRules huge bad rules faults without upfront allocation");
    RequireFault([&] { ubrk_openRules_nid_postfix(rules, -1, reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, nullptr, &status); },
                 "ubrk_openRules huge bad text faults without upfront allocation");
    RequireFault([&] { ubrk_openBinaryRules_nid_postfix(reinterpret_cast<const std::uint8_t*>(0x10), 0x7fffffff, text, 7, &status); },
                 "ubrk_openBinaryRules huge bad rules faults without upfront allocation");

    std::array<std::uint8_t, 80> badMagic{};
    status = 0;
    Require(ubrk_openBinaryRules_nid_postfix(badMagic.data(), 0x7fffffff, text, 7, &status) == nullptr
                && status == InvalidFormat,
            "ubrk_openBinaryRules invalid magic with huge rulesLength rejected before copy");

    status = 0;
    UBreakIterator* bi = ubrk_openRules_nid_postfix(rules, -1, text, -1, nullptr, &status);
    Require(status == 0 && bi != nullptr, "openRules for CodeRabbit regressions");

    RequireFault([&] { ubrk_setText(bi, reinterpret_cast<const char16_t*>(0x10), 0x7fffffff, &status); },
                 "ubrk_setText huge bad text faults without upfront allocation");

    status = 0;
    const std::int32_t binLen = ubrk_getBinaryRules_nid_postfix(bi, nullptr, 0, &status);
    Require(status == 0 && binLen >= 80, "getBinaryRules preflight returns size");
    std::vector<std::uint8_t> validBin(static_cast<std::size_t>(binLen));
    status = 0;
    Require(ubrk_getBinaryRules_nid_postfix(bi, validBin.data(), 0x7fffffff, &status) == binLen && status == 0,
            "getBinaryRules huge capacity succeeds without allocating capacity bytes");

    std::uint8_t dummyByte = 0x5au;
    status = 0;
    Require(ubrk_getBinaryRules_nid_postfix(bi, &dummyByte, 0, &status) == binLen
                && status == BufferOverflow && dummyByte == 0x5au,
            "getBinaryRules non-null buffer with zero capacity sets BufferOverflow");

    status = 0;
    UBreakIterator* fromOversizedLen = ubrk_openBinaryRules_nid_postfix(validBin.data(), 0x7fffffff, text, -1, &status);
    Require(status == 0 && fromOversizedLen != nullptr,
            "openBinaryRules reads only header.length when rulesLength is huge");
    ubrk_close(fromOversizedLen);

    Require(ubrk_first(bi) == 0 && ubrk_next(bi) == 3, "advance bi to first word break");
    std::array<std::int32_t, 4> smallStatusVec{};
    status = 0;
    const std::int32_t vecCount = ubrk_getRuleStatusVec_nid_postfix(bi, smallStatusVec.data(), 0x7fffffff, &status);
    Require(status == 0 && vecCount == 1 && smallStatusVec[0] == 200,
            "getRuleStatusVec huge capacity succeeds without allocating capacity entries");

    {
        GuestUTextLayout hugeChunkUt = MakeGuestUText(u"ab");
        hugeChunkUt.chunkContents = reinterpret_cast<const char16_t*>(0x10);
        hugeChunkUt.chunkLength = 0x7fffffff;
        hugeChunkUt.chunkNativeLimit = 0x7fffffff;
        hugeChunkUt.nativeIndexingLimit = 0x7fffffff;
        status = 0;
        RequireFault([&] { ubrk_setUText(bi, reinterpret_cast<UText*>(&hugeChunkUt), &status); },
                     "setUText huge bad chunkContents faults without upfront allocation");
    }

    {
        const std::u16string reText = u"hello world";
        GuestUTextLayout reCloneUt = MakeGuestUText(reText);
        reCloneUt.pFuncs = &g_reentrantCloneUTextFuncs;
        const std::u16string probeText = u"probe";
        GuestUTextLayout probeUt = MakeGuestUText(probeText);
        probeUt.pFuncs = &g_countingFailCloneUTextFuncs;
        g_reentrantTargetUText = reinterpret_cast<UText*>(&probeUt);
        g_reentrantBi = bi;

        for (int mode = 0; mode <= 4; ++mode) {
            g_reentrantCloneMode = mode;
            g_reentrantCloneCalls = 0;
            g_reentrantPrepareCloneCalls = 0;
            status = 0;
            RequireFault([&] { ubrk_setUText(bi, reinterpret_cast<UText*>(&reCloneUt), &status); },
                         "same-iterator reentry during setUText PrepareUText faults");
            Require(g_reentrantCloneCalls == 1 && g_reentrantPrepareCloneCalls == 0,
                    "nested reentry during setUText PrepareUText rejected before inner PrepareUText");

            g_reentrantCloneCalls = 0;
            g_reentrantPrepareCloneCalls = 0;
            status = 0;
            RequireFault([&] { ubrk_refreshUText_nid_postfix(bi, reinterpret_cast<UText*>(&reCloneUt), &status); },
                         "same-iterator reentry during refreshUText PrepareUText faults");
            Require(g_reentrantCloneCalls == 1 && g_reentrantPrepareCloneCalls == 0,
                    "nested reentry during refreshUText PrepareUText rejected before inner PrepareUText");
        }
        g_reentrantCloneMode = 0;
        g_reentrantTargetUText = nullptr;
        g_reentrantBi = nullptr;
        status = 0;
        ubrk_setText(bi, u"still ok", 8, &status);
        Require(status == 0 && ubrk_last(bi) == 8,
                "iterator remains registered and usable after PrepareUText reentry faults");
    }

    {
        const std::u16string reText = u"ab cd";
        GuestUTextLayout reAccessUt = MakeGuestUText(reText);
        reAccessUt.chunkNativeLimit = 2;
        reAccessUt.chunkLength = 2;
        reAccessUt.nativeIndexingLimit = 2;
        reAccessUt.pFuncs = &g_reentrantAccessUTextFuncs;
        status = 0;
        ubrk_setUText(bi, reinterpret_cast<UText*>(&reAccessUt), &status);
        Require(status == 0, "setUText with reentrant access provider");
        g_reentrantBi = bi;
        g_reentrantAccessMode = 0;
        RequireFault([&] { ubrk_last(bi); },
                     "reentrant ubrk call from guest UText access callback faults without deadlocking");
        g_reentrantBi = nullptr;

        const std::u16string probeText = u"probe";
        GuestUTextLayout probeUt = MakeGuestUText(probeText);
        probeUt.pFuncs = &g_countingFailCloneUTextFuncs;
        g_reentrantTargetUText = reinterpret_cast<UText*>(&probeUt);

        status = 0;
        ubrk_setUText(bi, reinterpret_cast<UText*>(&reAccessUt), &status);
        Require(status == 0, "re-attach reentrant access provider for setUText reentry test");
        g_reentrantPrepareCloneCalls = 0;
        g_reentrantAccessMode = 1;
        g_reentrantBi = bi;
        RequireFault([&] { ubrk_last(bi); },
                     "reentrant ubrk_setUText from access callback faults before PrepareUText");
        Require(g_reentrantPrepareCloneCalls == 0,
                "reentrant ubrk_setUText rejected before calling guest UText clone");
        g_reentrantBi = nullptr;

        status = 0;
        ubrk_setUText(bi, reinterpret_cast<UText*>(&reAccessUt), &status);
        Require(status == 0, "re-attach reentrant access provider for refreshUText reentry test");
        g_reentrantPrepareCloneCalls = 0;
        g_reentrantAccessMode = 2;
        g_reentrantBi = bi;
        RequireFault([&] { ubrk_last(bi); },
                     "reentrant ubrk_refreshUText from access callback faults before PrepareUText");
        Require(g_reentrantPrepareCloneCalls == 0,
                "reentrant ubrk_refreshUText rejected before calling guest UText clone");
        g_reentrantAccessMode = 0;
        g_reentrantTargetUText = nullptr;
        g_reentrantBi = nullptr;

        status = 0;
        ubrk_setText(bi, u"ok", 2, &status);
        Require(status == 0 && ubrk_last(bi) == 2,
                "iterator remains usable after reentrant callback fault");
    }

    {
        status = 0;
        UBreakIterator* biA = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biA != nullptr, "open biA for cross-iterator deadlock test");
        status = 0;
        UBreakIterator* biB = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biB != nullptr, "open biB for cross-iterator deadlock test");
        const std::u16string crossText = u"ab cd ef";
        GuestUTextLayout utA = MakeGuestUText(crossText);
        utA.b = 1;
        utA.pFuncs = &g_crossBiUTextFuncs;
        GuestUTextLayout utB = MakeGuestUText(crossText);
        utB.b = 2;
        utB.pFuncs = &g_crossBiUTextFuncs;
        status = 0;
        ubrk_setUText(biA, reinterpret_cast<UText*>(&utA), &status);
        Require(status == 0, "setUText biA");
        status = 0;
        ubrk_setUText(biB, reinterpret_cast<UText*>(&utB), &status);
        Require(status == 0, "setUText biB");

        g_crossBiA = biA;
        g_crossBiB = biB;
        g_crossBiCallbackCalls.store(0, std::memory_order_relaxed);
        std::atomic<bool> startFlag{false};
        std::atomic<bool> unexpectedError{false};
        g_crossBiActive.store(true, std::memory_order_release);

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
        g_crossBiActive.store(false, std::memory_order_release);
        g_crossBiA = nullptr;
        g_crossBiB = nullptr;

        Require(!unexpectedError.load(std::memory_order_acquire),
                "cross-iterator nested callbacks complete or fault cleanly without deadlock");
        Require(g_crossBiCallbackCalls.load(std::memory_order_relaxed) > 0,
                "cross-iterator callbacks executed");
        Require(ubrk_last(biA) == 8 && ubrk_last(biB) == 8,
                "both iterators remain usable after cross-iterator contention test");
        ubrk_close(biA);
        ubrk_close(biB);
    }

    {
        status = 0;
        u_setMemoryFunctions_nid_postfix(nullptr, TestIcuAllocate, TestIcuReallocate, TestIcuFree, &status);
        Require(status == 0, "register memory functions for release callback guard test");

        status = 0;
        UBreakIterator* biFree = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biFree != nullptr, "open biFree");
        status = 0;
        UBreakIterator* biHeld = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biHeld != nullptr, "open biHeld");

        const std::u16string freeText = u"abc def";
        GuestUTextLayout cloneUt = MakeGuestUText(freeText);
        cloneUt.pFuncs = &g_cloneableUTextFuncs;
        status = 0;
        ubrk_setUText(biFree, reinterpret_cast<UText*>(&cloneUt), &status);
        Require(status == 0, "attach cloneable UText to biFree");

        GuestUTextLayout holdUt = MakeGuestUText(freeText);
        holdUt.pFuncs = &g_holdUTextFuncs;
        status = 0;
        ubrk_setUText(biHeld, reinterpret_cast<UText*>(&holdUt), &status);
        Require(status == 0, "attach hold UText to biHeld");

        g_holdBiEntered.store(false, std::memory_order_release);
        g_holdBiRelease.store(false, std::memory_order_release);
        std::thread holder([&] { (void)ubrk_last(biHeld); });
        while (!g_holdBiEntered.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }

        g_freeHookTargetBi = biHeld;
        g_freeHookFaulted.store(false, std::memory_order_release);
        g_freeHookActive.store(true, std::memory_order_release);
        status = 0;
        ubrk_setText(biFree, u"xy", 2, &status);
        g_freeHookActive.store(false, std::memory_order_release);
        g_freeHookTargetBi = nullptr;
        Require(status == 0, "setText replacing adopted UText succeeds");
        Require(g_freeHookFaulted.load(std::memory_order_acquire),
                "contended cross-iterator call inside guest memory release callback faults instead of blocking");

        GuestUTextLayout probeUt = MakeGuestUText(freeText);
        probeUt.pFuncs = &g_countingFailCloneUTextFuncs;
        GuestUTextLayout callerUt = MakeGuestUText(freeText);
        callerUt.pFuncs = &g_contendedSetterUTextFuncs;
        status = 0;
        ubrk_setUText(biFree, reinterpret_cast<UText*>(&callerUt), &status);
        Require(status == 0, "attach contended-setter UText to biFree");

        g_contendedSetterTargetBi = biHeld;
        g_contendedSetterProbeUText = reinterpret_cast<UText*>(&probeUt);
        g_contendedSetterMode = 1;
        g_reentrantPrepareCloneCalls = 0;
        RequireFault([&] { ubrk_last(biFree); },
                     "contended cross-iterator ubrk_setUText from callback faults");
        Require(g_reentrantPrepareCloneCalls == 0,
                "contended cross-iterator ubrk_setUText rejected before PrepareUText");

        g_contendedSetterMode = 2;
        g_reentrantPrepareCloneCalls = 0;
        RequireFault([&] { ubrk_last(biFree); },
                     "contended cross-iterator ubrk_refreshUText from callback faults");
        Require(g_reentrantPrepareCloneCalls == 0,
                "contended cross-iterator ubrk_refreshUText rejected before PrepareUText");

        g_contendedSetterMode = 0;
        g_contendedSetterTargetBi = nullptr;
        g_contendedSetterProbeUText = nullptr;

        g_holdBiRelease.store(true, std::memory_order_release);
        holder.join();

        ubrk_close(biFree);
        ubrk_close(biHeld);
    }

    {
        status = 0;
        UBreakIterator* biParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biParent != nullptr, "open biParent for shared UText reentry test");
        const std::u16string sharedText = u"abc def";
        GuestUTextLayout parentUt = MakeGuestUText(sharedText);
        parentUt.pFuncs = &g_sharedParentCloneFuncs;
        status = 0;
        ubrk_setUText(biParent, reinterpret_cast<UText*>(&parentUt), &status);
        Require(status == 0, "setUText biParent with shared child provider");
        status = 0;
        UBreakIterator* biClone = ubrk_safeClone_nid_postfix(biParent, nullptr, nullptr, &status);
        Require(status == 0 && biClone != nullptr, "safeClone sharing SharedGuestUText");

        g_sharedReentryCloneBi = biClone;
        g_sharedReentryArmed = true;
        RequireFault([&] { ubrk_last(biParent); },
                     "reentry on same SharedGuestUText across cloned iterators faults cleanly");
        g_sharedReentryArmed = false;
        g_sharedReentryCloneBi = nullptr;

        ubrk_close(biClone);
        ubrk_close(biParent);
    }

    {
        status = 0;
        UBreakIterator* biParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biParent != nullptr, "open biParent for shared chunk mapping test");
        GuestUTextLayout parentUt{};
        parentUt.magic = GuestUTextMagic;
        parentUt.flags = 4;
        parentUt.sizeOfStruct = static_cast<std::int32_t>(sizeof(GuestUTextLayout));
        parentUt.chunkContents = g_sharedChunk0;
        parentUt.chunkNativeStart = 0;
        parentUt.chunkNativeLimit = 8;
        parentUt.chunkLength = 4;
        parentUt.nativeIndexingLimit = 0;
        parentUt.chunkOffset = 0;
        parentUt.pFuncs = &g_sharedChunkParentFuncs;

        g_sharedMapOffsetCalls = 0;
        g_sharedMapNativeCalls = 0;
        g_sharedChunkMode = 0;

        status = 0;
        ubrk_setUText(biParent, reinterpret_cast<UText*>(&parentUt), &status);
        Require(status == 0, "setUText biParent with shared multi-chunk provider");
        status = 0;
        UBreakIterator* biClone = ubrk_safeClone_nid_postfix(biParent, nullptr, nullptr, &status);
        Require(status == 0 && biClone != nullptr, "safeClone sharing multi-chunk SharedGuestUText");

        Require(ubrk_first(biParent) == 0, "shared chunk biParent first == 0");
        Require(ubrk_last(biClone) == 20, "shared chunk biClone last == 20");
        Require(ubrk_next(biParent) == 6, "shared chunk biParent next maps against chunk 0 after biClone moved to chunk 1");
        Require(ubrk_previous(biClone) == 17, "shared chunk biClone previous maps against chunk 1 after biParent restored chunk 0");
        Require(ubrk_following(biParent, 2) == 6, "shared chunk biParent following maps native index against chunk 0");
        Require(ubrk_preceding(biClone, 14) == 8, "shared chunk biClone preceding maps native index against chunk 1");
        Require(g_sharedMapOffsetCalls > 0 && g_sharedMapNativeCalls > 0,
                "shared chunk mapping exercised both mapOffsetToNative and mapNativeIndexToUTF16");

        ubrk_close(biClone);
        ubrk_close(biParent);

        {
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biVarParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biVarParent != nullptr, "open biVarParent for expanded-bounds replay test");
            status = 0;
            ubrk_setUText(biVarParent, reinterpret_cast<UText*>(&parentUt), &status);
            Require(status == 0, "setUText biVarParent");
            status = 0;
            UBreakIterator* biVarClone = ubrk_safeClone_nid_postfix(biVarParent, nullptr, nullptr, &status);
            Require(status == 0 && biVarClone != nullptr, "safeClone biVarClone");
            Require(ubrk_first(biVarParent) == 0, "biVarParent caches chunk 0 [0, 8]");
            Require(ubrk_last(biVarClone) == 20, "biVarClone moves shared guest UText to chunk 1 [8, 20]");
            g_sharedChunkMode = 2;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_next(biVarParent) == 6,
                    "expanded replayed chunk with same native start and matching prefix maps offset cleanly");
            Require(g_sharedMapOffsetCalls > offsetCallsBefore,
                    "expanded-bounds offset mapping exercised guest mapOffsetToNative");
            Require(ubrk_previous(biVarClone) == 17, "biVarClone still maps chunk 1 after expanded replay");
            g_sharedChunkMode = 0;
            ubrk_close(biVarClone);
            ubrk_close(biVarParent);
        }

        {
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biVarNativeParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biVarNativeParent != nullptr,
                    "open biVarNativeParent for expanded-bounds native-index replay test");
            status = 0;
            ubrk_setUText(biVarNativeParent, reinterpret_cast<UText*>(&parentUt), &status);
            Require(status == 0, "setUText biVarNativeParent");
            status = 0;
            UBreakIterator* biVarNativeClone = ubrk_safeClone_nid_postfix(biVarNativeParent, nullptr, nullptr, &status);
            Require(status == 0 && biVarNativeClone != nullptr, "safeClone biVarNativeClone");
            Require(ubrk_first(biVarNativeParent) == 0, "biVarNativeParent caches chunk 0 [0, 8]");
            Require(ubrk_last(biVarNativeClone) == 20, "biVarNativeClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 2;
            const int nativeCallsBefore = g_sharedMapNativeCalls;
            Require(ubrk_following(biVarNativeParent, 2) == 6,
                    "expanded replayed chunk maps native index cleanly");
            Require(g_sharedMapNativeCalls > nativeCallsBefore,
                    "expanded-bounds native-index mapping exercised guest mapNativeIndexToUTF16");
            Require(ubrk_preceding(biVarNativeClone, 14) == 8, "biVarNativeClone preceding after expanded replay");
            g_sharedChunkMode = 0;
            ubrk_close(biVarNativeClone);
            ubrk_close(biVarNativeParent);
        }

        {
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biTamperParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biTamperParent != nullptr, "open biTamperParent for tampered-chunk replay test");
            status = 0;
            ubrk_setUText(biTamperParent, reinterpret_cast<UText*>(&parentUt), &status);
            Require(status == 0, "setUText biTamperParent");
            status = 0;
            UBreakIterator* biTamperClone = ubrk_safeClone_nid_postfix(biTamperParent, nullptr, nullptr, &status);
            Require(status == 0 && biTamperClone != nullptr, "safeClone biTamperClone");
            Require(ubrk_first(biTamperParent) == 0, "biTamperParent caches chunk 0");
            Require(ubrk_last(biTamperClone) == 20, "biTamperClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 3;
            RequireFault([&] { (void)ubrk_next(biTamperParent); },
                         "replayed chunk with mismatched characters faults cleanly");
            g_sharedChunkMode = 0;
            ubrk_close(biTamperClone);
            ubrk_close(biTamperParent);
        }

        GuestUTextLayout combinedParentUt = parentUt;
        combinedParentUt.chunkContents = g_sharedChunkCombined;
        combinedParentUt.chunkNativeLimit = 20;
        combinedParentUt.chunkLength = 8;

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biShrinkParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biShrinkParent != nullptr, "open biShrinkParent for contracted-bounds replay test");
            status = 0;
            ubrk_setUText(biShrinkParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biShrinkParent with combined chunk");
            status = 0;
            UBreakIterator* biShrinkClone = ubrk_safeClone_nid_postfix(biShrinkParent, nullptr, nullptr, &status);
            Require(status == 0 && biShrinkClone != nullptr, "safeClone biShrinkClone");
            Require(ubrk_first(biShrinkParent) == 0, "biShrinkParent caches combined chunk [0, 20]");
            Require(ubrk_last(biShrinkClone) == 20, "biShrinkClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 0;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_next(biShrinkParent) == 6,
                    "contracted replayed chunk [0, 8] covering requested offset 3 maps cleanly");
            Require(g_sharedMapOffsetCalls > offsetCallsBefore,
                    "contracted-bounds offset mapping exercised guest mapOffsetToNative");
            g_sharedChunkMode = 0;
            ubrk_close(biShrinkClone);
            ubrk_close(biShrinkParent);
        }

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biShrinkNativeParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biShrinkNativeParent != nullptr,
                    "open biShrinkNativeParent for contracted-bounds native-index replay test");
            status = 0;
            ubrk_setUText(biShrinkNativeParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biShrinkNativeParent");
            status = 0;
            UBreakIterator* biShrinkNativeClone = ubrk_safeClone_nid_postfix(biShrinkNativeParent, nullptr, nullptr, &status);
            Require(status == 0 && biShrinkNativeClone != nullptr, "safeClone biShrinkNativeClone");
            Require(ubrk_first(biShrinkNativeParent) == 0, "biShrinkNativeParent caches combined chunk [0, 20]");
            Require(ubrk_last(biShrinkNativeClone) == 20, "biShrinkNativeClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 0;
            const int nativeCallsBefore = g_sharedMapNativeCalls;
            Require(ubrk_following(biShrinkNativeParent, 2) == 6,
                    "contracted replayed chunk [0, 8] covering requested native index 2 maps cleanly");
            Require(g_sharedMapNativeCalls > nativeCallsBefore,
                    "contracted-bounds native-index mapping exercised guest mapNativeIndexToUTF16");
            ubrk_close(biShrinkNativeClone);
            ubrk_close(biShrinkNativeParent);
        }

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biOverlapOriginParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biOverlapOriginParent != nullptr,
                    "open biOverlapOriginParent for origin-overlapping step replay test");
            status = 0;
            ubrk_setUText(biOverlapOriginParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biOverlapOriginParent");
            status = 0;
            UBreakIterator* biOverlapOriginClone =
                ubrk_safeClone_nid_postfix(biOverlapOriginParent, nullptr, nullptr, &status);
            Require(status == 0 && biOverlapOriginClone != nullptr, "safeClone biOverlapOriginClone");
            Require(ubrk_first(biOverlapOriginParent) == 0, "biOverlapOriginParent caches combined chunk [0, 20]");
            Require(ubrk_last(biOverlapOriginClone) == 20, "biOverlapOriginClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 4;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_next(biOverlapOriginParent) == 6,
                    "step returning overlapping earlier-starting chunk [0, 8] from origin maps offset cleanly");
            Require(g_sharedMapOffsetCalls > offsetCallsBefore,
                    "origin-overlapping step exercised guest mapOffsetToNative");
            g_sharedChunkMode = 0;
            ubrk_close(biOverlapOriginClone);
            ubrk_close(biOverlapOriginParent);
        }

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biMidOverlapParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biMidOverlapParent != nullptr,
                    "open biMidOverlapParent for mid-overlapping step replay test");
            status = 0;
            ubrk_setUText(biMidOverlapParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biMidOverlapParent");
            status = 0;
            UBreakIterator* biMidOverlapClone =
                ubrk_safeClone_nid_postfix(biMidOverlapParent, nullptr, nullptr, &status);
            Require(status == 0 && biMidOverlapClone != nullptr, "safeClone biMidOverlapClone");
            Require(ubrk_first(biMidOverlapParent) == 0, "biMidOverlapParent caches combined chunk [0, 20]");
            Require(ubrk_last(biMidOverlapClone) == 20, "biMidOverlapClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 5;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_next(biMidOverlapParent) == 6,
                    "step returning overlapping chunk [2, 8] starting between origin and nextNative maps offset cleanly");
            Require(g_sharedMapOffsetCalls > offsetCallsBefore,
                    "mid-overlapping step exercised guest mapOffsetToNative");
            g_sharedChunkMode = 0;
            ubrk_close(biMidOverlapClone);
            ubrk_close(biMidOverlapParent);
        }

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biMidOverlapNativeParent =
                ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biMidOverlapNativeParent != nullptr,
                    "open biMidOverlapNativeParent for mid-overlapping native-index replay test");
            status = 0;
            ubrk_setUText(biMidOverlapNativeParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biMidOverlapNativeParent");
            status = 0;
            UBreakIterator* biMidOverlapNativeClone =
                ubrk_safeClone_nid_postfix(biMidOverlapNativeParent, nullptr, nullptr, &status);
            Require(status == 0 && biMidOverlapNativeClone != nullptr, "safeClone biMidOverlapNativeClone");
            Require(ubrk_first(biMidOverlapNativeParent) == 0, "biMidOverlapNativeParent caches combined chunk [0, 20]");
            Require(ubrk_last(biMidOverlapNativeClone) == 20, "biMidOverlapNativeClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 5;
            const int nativeCallsBefore = g_sharedMapNativeCalls;
            Require(ubrk_following(biMidOverlapNativeParent, 6) == 8,
                    "step returning overlapping chunk [2, 8] maps native index cleanly");
            Require(g_sharedMapNativeCalls > nativeCallsBefore,
                    "mid-overlapping step exercised guest mapNativeIndexToUTF16");
            g_sharedChunkMode = 0;
            ubrk_close(biMidOverlapNativeClone);
            ubrk_close(biMidOverlapNativeParent);
        }

        {
            GuestUTextLayout chunk1ParentUt = parentUt;
            chunk1ParentUt.chunkContents = g_sharedChunk1;
            chunk1ParentUt.chunkNativeStart = 8;
            chunk1ParentUt.chunkNativeLimit = 20;
            chunk1ParentUt.chunkLength = 4;
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biBeforeOriginParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biBeforeOriginParent != nullptr,
                    "open biBeforeOriginParent for before-origin overlapping step replay test");
            status = 0;
            ubrk_setUText(biBeforeOriginParent, reinterpret_cast<UText*>(&chunk1ParentUt), &status);
            Require(status == 0, "setUText biBeforeOriginParent");
            status = 0;
            UBreakIterator* biBeforeOriginClone =
                ubrk_safeClone_nid_postfix(biBeforeOriginParent, nullptr, nullptr, &status);
            Require(status == 0 && biBeforeOriginClone != nullptr, "safeClone biBeforeOriginClone");
            Require(ubrk_next(biBeforeOriginClone) == 6,
                    "biBeforeOriginClone moves shared guest UText back to chunk 0");
            g_sharedChunkMode = 6;
            const int nativeCallsBefore = g_sharedMapNativeCalls;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_preceding(biBeforeOriginParent, 17) == 8,
                    "step returning overlapping chunk [0, 20] starting before cached origin maps cleanly");
            Require(g_sharedMapNativeCalls > nativeCallsBefore && g_sharedMapOffsetCalls > offsetCallsBefore,
                    "before-origin overlapping step exercised both guest mapping callbacks");
            g_sharedChunkMode = 0;
            ubrk_close(biBeforeOriginClone);
            ubrk_close(biBeforeOriginParent);
        }

        {
            GuestUTextLayout chunk1ParentUt = parentUt;
            chunk1ParentUt.chunkContents = g_sharedChunk1;
            chunk1ParentUt.chunkNativeStart = 8;
            chunk1ParentUt.chunkNativeLimit = 20;
            chunk1ParentUt.chunkLength = 4;
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biInitialEarlierParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biInitialEarlierParent != nullptr,
                    "open biInitialEarlierParent for initial earlier-starting replay test");
            status = 0;
            ubrk_setUText(biInitialEarlierParent, reinterpret_cast<UText*>(&chunk1ParentUt), &status);
            Require(status == 0, "setUText biInitialEarlierParent");
            status = 0;
            UBreakIterator* biInitialEarlierClone =
                ubrk_safeClone_nid_postfix(biInitialEarlierParent, nullptr, nullptr, &status);
            Require(status == 0 && biInitialEarlierClone != nullptr, "safeClone biInitialEarlierClone");
            Require(ubrk_next(biInitialEarlierClone) == 6,
                    "biInitialEarlierClone moves shared guest UText back to chunk 0");
            g_sharedChunkMode = 10;
            g_sharedEarlierInitialReturns = 0;
            const int nativeCallsBefore = g_sharedMapNativeCalls;
            const int offsetCallsBefore = g_sharedMapOffsetCalls;
            Require(ubrk_preceding(biInitialEarlierParent, 17) == 8,
                    "initial replay returning earlier-starting chunk [0, 20] maps native index and offset cleanly");
            Require(g_sharedEarlierInitialReturns > 0,
                    "initial earlier-starting replay actually returned earlier-starting chunk [0, 20]");
            Require(g_sharedMapNativeCalls > nativeCallsBefore && g_sharedMapOffsetCalls > offsetCallsBefore,
                    "initial earlier-starting replay exercised both guest mapping callbacks");
            g_sharedChunkMode = 0;
            ubrk_close(biInitialEarlierClone);
            ubrk_close(biInitialEarlierParent);
        }

        {
            GuestUTextLayout chunk1ParentUt = parentUt;
            chunk1ParentUt.chunkContents = g_sharedChunk1;
            chunk1ParentUt.chunkNativeStart = 8;
            chunk1ParentUt.chunkNativeLimit = 20;
            chunk1ParentUt.chunkLength = 4;
            g_sharedChunkMode = 0;
            status = 0;
            UBreakIterator* biBadInitialOffsetParent =
                ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biBadInitialOffsetParent != nullptr,
                    "open biBadInitialOffsetParent for bad initial earlier-starting offset test");
            status = 0;
            ubrk_setUText(biBadInitialOffsetParent, reinterpret_cast<UText*>(&chunk1ParentUt), &status);
            Require(status == 0, "setUText biBadInitialOffsetParent");
            status = 0;
            UBreakIterator* biBadInitialOffsetClone =
                ubrk_safeClone_nid_postfix(biBadInitialOffsetParent, nullptr, nullptr, &status);
            Require(status == 0 && biBadInitialOffsetClone != nullptr, "safeClone biBadInitialOffsetClone");
            Require(ubrk_next(biBadInitialOffsetClone) == 6,
                    "biBadInitialOffsetClone moves shared guest UText back to chunk 0");
            g_sharedChunkMode = 11;
            g_sharedEarlierInitialReturns = 0;
            RequireFault([&] { (void)ubrk_preceding(biBadInitialOffsetParent, 17); },
                         "initial earlier-starting replay with inconsistent chunkOffset faults cleanly");
            Require(g_sharedEarlierInitialReturns > 0,
                    "bad initial earlier-starting replay exercised mode 11 before faulting");
            g_sharedChunkMode = 0;
            ubrk_close(biBadInitialOffsetClone);
            ubrk_close(biBadInitialOffsetParent);
        }

        {
            g_sharedChunkMode = 2;
            status = 0;
            UBreakIterator* biBadStepParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biBadStepParent != nullptr, "open biBadStepParent for bad step offset test");
            status = 0;
            ubrk_setUText(biBadStepParent, reinterpret_cast<UText*>(&combinedParentUt), &status);
            Require(status == 0, "setUText biBadStepParent");
            status = 0;
            UBreakIterator* biBadStepClone = ubrk_safeClone_nid_postfix(biBadStepParent, nullptr, nullptr, &status);
            Require(status == 0 && biBadStepClone != nullptr, "safeClone biBadStepClone");
            Require(ubrk_first(biBadStepParent) == 0, "biBadStepParent caches combined chunk [0, 20]");
            Require(ubrk_last(biBadStepClone) == 20, "biBadStepClone moves shared guest UText to chunk 1");
            g_sharedChunkMode = 7;
            RequireFault([&] { (void)ubrk_next(biBadStepParent); },
                         "overlapping step chunk with inconsistent chunkOffset faults cleanly");
            g_sharedChunkMode = 0;
            ubrk_close(biBadStepClone);
            ubrk_close(biBadStepParent);
        }

        {
            GuestUTextLayout directSuffixParentUt = combinedParentUt;
            directSuffixParentUt.chunkNativeLimit = 12;
            g_sharedChunkMode = 8;
            g_sharedUnexpectedMapperCalls = 0;
            status = 0;
            UBreakIterator* biDirectParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
            Require(status == 0 && biDirectParent != nullptr, "open biDirectParent for direct-indexing replay test");
            status = 0;
            ubrk_setUText(biDirectParent, reinterpret_cast<UText*>(&directSuffixParentUt), &status);
            Require(status == 0, "setUText biDirectParent");
            status = 0;
            UBreakIterator* biDirectClone = ubrk_safeClone_nid_postfix(biDirectParent, nullptr, nullptr, &status);
            Require(status == 0 && biDirectClone != nullptr, "safeClone biDirectClone");
            Require(ubrk_first(biDirectParent) == 0, "biDirectParent caches combined [0, 12] with nativeIndexingLimit 0");
            Require(ubrk_last(biDirectClone) == 12, "biDirectClone moves shared guest UText to end");
            g_sharedChunkMode = 9;
            Require(ubrk_following(biDirectParent, 9) == 11,
                    "restored 1:1 direct-indexing subdivision maps native index and offset cleanly");
            Require(g_sharedUnexpectedMapperCalls == 0,
                    "guest mappers were not called for positions within restored nativeIndexingLimit");
            Require(ubrk_first(biDirectClone) == 0, "biDirectClone moves shared guest UText back to chunk 0");
            const int offsetCallsBeforeNext = g_sharedMapOffsetCalls;
            Require(ubrk_next(biDirectParent) == 12,
                    "subsequent ubrk_next in restored 1:1 direct-indexing subdivision advances to 12");
            Require(g_sharedMapOffsetCalls == offsetCallsBeforeNext && g_sharedUnexpectedMapperCalls == 0,
                    "restored 1:1 direct-indexing subdivision bypassed guest mapOffsetToNative");
            g_sharedChunkMode = 0;
            ubrk_close(biDirectClone);
            ubrk_close(biDirectParent);
        }

        status = 0;
        UBreakIterator* biFailParent = ubrk_openRules_nid_postfix(rules, -1, nullptr, 0, nullptr, &status);
        Require(status == 0 && biFailParent != nullptr, "open biFailParent for mismatched restore test");
        status = 0;
        ubrk_setUText(biFailParent, reinterpret_cast<UText*>(&parentUt), &status);
        Require(status == 0, "setUText biFailParent");
        status = 0;
        UBreakIterator* biFailClone = ubrk_safeClone_nid_postfix(biFailParent, nullptr, nullptr, &status);
        Require(status == 0 && biFailClone != nullptr, "safeClone biFailClone");
        Require(ubrk_first(biFailParent) == 0, "position biFailParent on chunk 0");
        Require(ubrk_last(biFailClone) == 20, "position biFailClone on chunk 1");
        g_sharedChunkMode = 1;
        RequireFault([&] { (void)ubrk_next(biFailParent); },
                     "mismatched chunk restoration on shared guest UText faults cleanly");
        g_sharedChunkMode = 0;
        ubrk_close(biFailClone);
        ubrk_close(biFailParent);
        u_cleanup_nid_postfix();
    }

    {
        const char16_t lookAheadRules[] = u"[A-Za-z]+ / [0-9]+;\n";
        status = 0;
        UBreakIterator* laBi = ubrk_openRules_nid_postfix(lookAheadRules, -1, u"abc123", -1, nullptr, &status);
        Require(status == 0 && laBi != nullptr, "openRules with lookahead rule succeeds");
        status = 0;
        const std::int32_t laBinLen = ubrk_getBinaryRules_nid_postfix(laBi, nullptr, 0, &status);
        Require(status == 0 && laBinLen >= 80, "getBinaryRules for lookahead rule");
        std::vector<std::uint8_t> laBin(static_cast<std::size_t>(laBinLen));
        status = 0;
        Require(ubrk_getBinaryRules_nid_postfix(laBi, laBin.data(), laBinLen, &status) == laBinLen && status == 0,
                "copy lookahead binary rules");
        ubrk_close(laBi);

        status = 0;
        UBreakIterator* laRoundTrip = ubrk_openBinaryRules_nid_postfix(laBin.data(), laBinLen, u"abc123", -1, &status);
        Require(status == 0 && laRoundTrip != nullptr, "valid lookahead binary rules accepted");
        Require(ubrk_first(laRoundTrip) == 0 && ubrk_next(laRoundTrip) == 3,
                "valid lookahead binary rules find break before digits");
        ubrk_close(laRoundTrip);

        std::uint32_t fTableOff = 0;
        std::memcpy(&fTableOff, laBin.data() + 16, sizeof(fTableOff));
        std::uint32_t numStates = 0;
        std::uint32_t rowLen = 0;
        std::uint32_t lookAheadResultsSize = 0;
        std::uint32_t flags = 0;
        std::memcpy(&numStates, laBin.data() + fTableOff + 0, sizeof(numStates));
        std::memcpy(&rowLen, laBin.data() + fTableOff + 4, sizeof(rowLen));
        std::memcpy(&lookAheadResultsSize, laBin.data() + fTableOff + 12, sizeof(lookAheadResultsSize));
        std::memcpy(&flags, laBin.data() + fTableOff + 16, sizeof(flags));
        Require(lookAheadResultsSize > 2u, "lookahead binary rules have lookAheadResultsSize > 2");
        const bool use8Bits = (flags & 4u) != 0u;

        std::vector<std::uint8_t> uninitLa = laBin;
        std::uint8_t* tableBase = uninitLa.data() + fTableOff + 20u;
        bool clearedAny = false;
        for (std::uint32_t s = 0; s < numStates; ++s) {
            std::uint8_t* row = tableBase + static_cast<std::size_t>(s) * rowLen;
            if (use8Bits) {
                if (row[1] > 1u) {
                    row[1] = 0u;
                    clearedAny = true;
                }
            } else {
                std::uint16_t la = 0;
                std::memcpy(&la, row + 2u, sizeof(la));
                if (la > 1u) {
                    const std::uint16_t zero = 0u;
                    std::memcpy(row + 2u, &zero, sizeof(zero));
                    clearedAny = true;
                }
            }
        }
        Require(clearedAny, "cleared lookahead writer slots in fTable");
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(uninitLa.data(), laBinLen, u"abc123", -1, &status) == nullptr
                    && status == InvalidFormat,
                "binary rules reaching accepting lookahead state without prior lookAhead write rejected");

        std::vector<std::uint8_t> sameStateLa = uninitLa;
        std::uint8_t* sameBase = sameStateLa.data() + fTableOff + 20u;
        for (std::uint32_t s = 0; s < numStates; ++s) {
            std::uint8_t* row = sameBase + static_cast<std::size_t>(s) * rowLen;
            if (use8Bits) {
                if (row[0] > 1u) row[1] = row[0];
            } else {
                std::uint16_t acc = 0;
                std::memcpy(&acc, row, sizeof(acc));
                if (acc > 1u) std::memcpy(row + 2u, &acc, sizeof(acc));
            }
        }
        status = 0;
        Require(ubrk_openBinaryRules_nid_postfix(sameStateLa.data(), laBinLen, u"abc123", -1, &status) == nullptr
                    && status == InvalidFormat,
                "binary rules with fLookAhead only on the accepting state itself rejected");
    }

    ubrk_close(bi);
}

}

int main() {
    TestRulesAndIteration();
    TestUTextBridge();
    TestErrorsAndGuestPointers();
    TestLocaleOpenWithData();
    TestAuditRegressions();
    std::puts("ICU BreakIterator tests passed");
    return 0;
}
