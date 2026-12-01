#include "prx/libSceIcu/libSceIcu.hpp"
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t TrieNoMatch = 0;
constexpr std::int32_t TrieNoValue = 1;
constexpr std::int32_t TrieFinalValue = 2;
constexpr std::int32_t TrieIntermediateValue = 3;

std::int32_t gLiveAllocations = 0;

void* APS5_VABI HostAlloc(const void*, std::size_t size) {
    void* ptr = std::malloc(size == 0 ? 1 : size);
    if (ptr) {
        ++gLiveAllocations;
    }
    return ptr;
}

void* APS5_VABI HostRealloc(const void*, void* mem, std::size_t size) {
    if (mem == nullptr) {
        return HostAlloc(nullptr, size);
    }
    if (size == 0) {
        --gLiveAllocations;
        std::free(mem);
        return nullptr;
    }
    return std::realloc(mem, size);
}

void APS5_VABI HostFree(const void*, void* mem) {
    if (mem != nullptr) {
        --gLiveAllocations;
        std::free(mem);
    }
}

void Expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "failed: %s\n", what);
    std::abort();
}

template <typename F>
bool Throws(F call) {
    try {
        call();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

struct TestAppendable {
    const void* vtable;
    std::u16string data;
    std::int32_t reserved = 0;
    std::int32_t failAfter = INT32_MAX;
};

void APS5_VABI TestAppendableD1(Icu::Appendable* base) {
    _ZN6icu_6810AppendableD2Ev_nid_postfix(base);
}

void APS5_VABI TestAppendableD0(Icu::Appendable* base) {
    TestAppendableD1(base);
    IcuReleaseMemory_nid_no_patch(base);
}

void* APS5_VABI TestAppendableDynamicClassId(const Icu::Appendable*) {
    return nullptr;
}

std::int8_t APS5_VABI TestAppendCodeUnit(Icu::Appendable* base, char16_t c) {
    auto* self = reinterpret_cast<TestAppendable*>(base);
    if (static_cast<std::int32_t>(self->data.size()) >= self->failAfter) {
        return 0;
    }
    self->data.push_back(c);
    return 1;
}

std::int8_t APS5_VABI TestReserveCapacity(Icu::Appendable* base, std::int32_t cap) {
    auto* self = reinterpret_cast<TestAppendable*>(base);
    self->reserved = cap;
    return 1;
}

struct TestAppendableVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* d1)(Icu::Appendable*);
    void (APS5_VABI* d0)(Icu::Appendable*);
    void* (APS5_VABI* dynId)(const Icu::Appendable*);
    std::int8_t (APS5_VABI* appendCodeUnit)(Icu::Appendable*, char16_t);
    std::int8_t (APS5_VABI* appendCodePoint)(Icu::Appendable*, std::int32_t);
    std::int8_t (APS5_VABI* appendString)(Icu::Appendable*, const char16_t*, std::int32_t);
    std::int8_t (APS5_VABI* reserveCapacity)(Icu::Appendable*, std::int32_t);
    char16_t* (APS5_VABI* getAppendBuffer)(Icu::Appendable*, std::int32_t, std::int32_t, char16_t*, std::int32_t, std::int32_t*);
};

const TestAppendableVtable TestAppendableVtableInstance{
    0,
    nullptr,
    &TestAppendableD1,
    &TestAppendableD0,
    &TestAppendableDynamicClassId,
    &TestAppendCodeUnit,
    &_ZN6icu_6810Appendable15appendCodePointEi_nid_postfix,
    &_ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix,
    &TestReserveCapacity,
    &_ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix,
};

constexpr std::uint8_t kBytesTrieData[28] = {
    0x05, 'd', 8,
    'd', 0x29,
    'e', 0x2b,
    0xC3, 0x10, 0xA9, 0x2f,
    'a', 0x2e,
    'b', 0x25,
    'c', 0x11, 'a', 't', 0x27,
    0x22,
    0x01,
    'b', 0xa3, 0xc8,
    'c', 0xa3, 0xc8,
};

constexpr char16_t kUCharsTrieData[26] = {
    0x0005, u'd', 9,
    u'd', 0x8004,
    u'e', 0x8005,
    0xD83D, 0x0031, 0xDE00, u'!', 0x8309,
    u'a', 7,
    u'b', 0x8002,
    u'c', 0x0031, u'a', u't', 0x8003,
    0x0081,
    u'b', 0x812c,
    u'c', 0x812c,
};

constexpr char16_t kUniqueUChars[5] = {
    0x0001,
    u'x', 0x822b,
    u'y', 0x822b,
};

void TestByteSinkAndAppendable() {
    Icu::ByteSink baseSink{};
    _ZN6icu_688ByteSinkD1Ev_nid_postfix(&baseSink);
    _ZN6icu_688ByteSink5FlushEv_nid_postfix(&baseSink);
    char scratch[16]{};
    std::int32_t outCap = -1;
    Expect(_ZN6icu_688ByteSink15GetAppendBufferEiiPciPi_nid_postfix(&baseSink, 4, 8, scratch, 16, &outCap) == scratch && outCap == 16,
        "ByteSink GetAppendBuffer returns scratch");
    Expect(_ZN6icu_688ByteSink15GetAppendBufferEiiPciPi_nid_postfix(&baseSink, 20, 8, scratch, 16, &outCap) == nullptr && outCap == 0,
        "ByteSink GetAppendBuffer rejects too-small scratch");

    auto* heapBase = static_cast<Icu::ByteSink*>(uprv_malloc_nid_postfix(sizeof(Icu::ByteSink)));
    _ZN6icu_688ByteSinkD0Ev_nid_postfix(heapBase);

    char buf[8]{};
    Icu::CheckedArrayByteSink cab{};
    _ZN6icu_6820CheckedArrayByteSinkC1EPci_nid_postfix(&cab, buf, 5);
    Expect(cab.capacity == 5 && cab.size == 0 && cab.appended == 0 && cab.overflowed == 0, "CheckedArrayByteSink C1");

    _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(&cab, "abc", 3);
    Expect(cab.size == 3 && cab.appended == 3 && cab.overflowed == 0 && std::memcmp(buf, "abc", 3) == 0, "Append within capacity");

    std::int32_t directCap = 0;
    char* direct = _ZN6icu_6820CheckedArrayByteSink15GetAppendBufferEiiPciPi_nid_postfix(&cab, 2, 2, scratch, 16, &directCap);
    Expect(direct == buf + 3 && directCap == 2, "GetAppendBuffer returns remaining internal buffer");
    direct[0] = 'd';
    direct[1] = 'e';
    _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(&cab, direct, 2);
    Expect(cab.size == 5 && cab.appended == 5 && cab.overflowed == 0 && std::memcmp(buf, "abcde", 5) == 0, "Append from direct buffer");

    char* fallback = _ZN6icu_6820CheckedArrayByteSink15GetAppendBufferEiiPciPi_nid_postfix(&cab, 2, 2, scratch, 16, &directCap);
    Expect(fallback == scratch && directCap == 16, "GetAppendBuffer falls back to scratch when full");

    _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(&cab, "xyz", 3);
    Expect(cab.size == 5 && cab.appended == 8 && cab.overflowed == 1, "Append records overflow");

    _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(&cab, "q", INT32_MAX);
    Expect(cab.appended == INT32_MAX && cab.overflowed == 1, "Append saturates appended at INT32_MAX");

    Expect(_ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(&cab) == &cab && cab.size == 0 && cab.appended == 0 && cab.overflowed == 0,
        "Reset clears state");
    _ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix(&cab);

    auto* heapCab = static_cast<Icu::CheckedArrayByteSink*>(uprv_malloc_nid_postfix(sizeof(Icu::CheckedArrayByteSink)));
    _ZN6icu_6820CheckedArrayByteSinkC2EPci_nid_postfix(heapCab, buf, -3);
    Expect(heapCab->capacity == 0, "negative capacity clamps to 0");
    _ZN6icu_6820CheckedArrayByteSinkD0Ev_nid_postfix(heapCab);

    TestAppendable app{};
    app.vtable = &TestAppendableVtableInstance.d1;
    auto* appBase = reinterpret_cast<Icu::Appendable*>(&app);
    Expect(_ZN6icu_6810Appendable15appendCodePointEi_nid_postfix(appBase, 'A') == 1, "appendCodePoint BMP");
    Expect(_ZN6icu_6810Appendable15appendCodePointEi_nid_postfix(appBase, 0x1F600) == 1, "appendCodePoint surrogate pair");
    Expect(_ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix(appBase, u"!", -1) == 1, "appendString NUL-terminated");
    Expect(_ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix(appBase, u"xy", 2) == 1, "appendString counted");
    Expect(app.data == std::u16string(u"A\U0001F600!xy"), "Appendable built expected UTF-16");

    app.failAfter = static_cast<std::int32_t>(app.data.size() + 1);
    Expect(_ZN6icu_6810Appendable15appendCodePointEi_nid_postfix(appBase, 0x1F600) == 0, "appendCodePoint propagates failure on trail");
    Expect(_ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix(appBase, u"ab", 2) == 0, "appendString propagates failure");

    Icu::Appendable baseApp{};
    _ZN6icu_6810AppendableD2Ev_nid_postfix(&baseApp);
    Expect(_ZN6icu_6810Appendable21reserveAppendCapacityEi_nid_postfix(&baseApp, 4) == 1, "base reserveAppendCapacity");
    char16_t u16Scratch[8]{};
    Expect(_ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix(&baseApp, 4, 8, u16Scratch, 8, &outCap) == u16Scratch && outCap == 8,
        "Appendable getAppendBuffer");
    Expect(_ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix(&baseApp, 10, 8, u16Scratch, 8, &outCap) == nullptr && outCap == 0,
        "Appendable getAppendBuffer rejects undersized");

    auto* heapApp = static_cast<Icu::Appendable*>(uprv_malloc_nid_postfix(sizeof(Icu::Appendable)));
    _ZN6icu_6810AppendableD1Ev_nid_postfix(heapApp);
    _ZN6icu_6810AppendableD0Ev_nid_postfix(heapApp);
}

void TestBytesTrie() {
    Icu::BytesTrie trie{nullptr, kBytesTrieData, kBytesTrieData, -1};

    Expect(_ZNK6icu_689BytesTrie7currentEv_nid_postfix(&trie) == TrieNoValue, "initial current == NoValue");
    Expect(_ZN6icu_689BytesTrie4nextEi_nid_postfix(&trie, 'a') == TrieIntermediateValue, "next('a') intermediate");

    char nextOut[32]{};
    Icu::CheckedArrayByteSink cab{};
    _ZN6icu_6820CheckedArrayByteSinkC1EPci_nid_postfix(&cab, nextOut, 32);
    std::int32_t nextCount = _ZNK6icu_689BytesTrie12getNextBytesERNS_8ByteSinkE_nid_postfix(
        &trie, reinterpret_cast<Icu::ByteSink*>(&cab));
    Expect(nextCount == 2 && cab.size == 2 && std::memcmp(nextOut, "bc", 2) == 0, "getNextBytes after 'a'");

    std::int32_t uniqueVal = -1;
    Expect(_ZN6icu_689BytesTrie15findUniqueValueEPKhaRi_nid_postfix(&kBytesTrieData[21], 0, &uniqueVal) == 1 && uniqueVal == 200,
        "findUniqueValue finds 200 under 'a'");

    Expect(_ZN6icu_689BytesTrie4nextEi_nid_postfix(&trie, 'b') == TrieFinalValue, "next('b') final");
    Expect(_ZNK6icu_689BytesTrie7currentEv_nid_postfix(&trie) == TrieFinalValue, "current at final");
    _ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(&cab);
    Expect(_ZNK6icu_689BytesTrie12getNextBytesERNS_8ByteSinkE_nid_postfix(
               &trie, reinterpret_cast<Icu::ByteSink*>(&cab)) == 0,
        "getNextBytes at final returns 0");

    trie.pos = kBytesTrieData;
    trie.remainingMatchLength = -1;
    uniqueVal = -1;
    Expect(_ZN6icu_689BytesTrie15findUniqueValueEPKhaRi_nid_postfix(trie.pos, 0, &uniqueVal) == 0,
        "root findUniqueValue is false");

    _ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(&cab);
    std::int32_t rootBranches = _ZNK6icu_689BytesTrie12getNextBytesERNS_8ByteSinkE_nid_postfix(
        &trie, reinterpret_cast<Icu::ByteSink*>(&cab));
    Expect(rootBranches == 6 && cab.size == 6 && std::memcmp(nextOut, "abcde\xC3", 6) == 0,
        "root binary branch getNextBytes");

    Expect(_ZN6icu_689BytesTrie4nextEPKci_nid_postfix(&trie, "cat", 3) == TrieFinalValue, "next(\"cat\")");
    trie.pos = kBytesTrieData;
    trie.remainingMatchLength = -1;
    Expect(_ZN6icu_689BytesTrie4nextEPKci_nid_postfix(&trie, "ca", -1) == TrieNoValue && trie.remainingMatchLength == 0,
        "prefix \"ca\" stops mid-linear");
    Expect(_ZN6icu_689BytesTrie4nextEi_nid_postfix(&trie, 't') == TrieFinalValue, "complete linear 't'");

    trie.pos = kBytesTrieData;
    trie.remainingMatchLength = -1;
    Expect(_ZN6icu_689BytesTrie4nextEPKci_nid_postfix(&trie, "\xC3\xA9", -1) == TrieFinalValue, "non-ASCII UTF-8 bytes match");
    Expect(_ZN6icu_689BytesTrie4nextEPKci_nid_postfix(&trie, "extra", -1) == TrieNoMatch, "after final fails");
    Expect(_ZNK6icu_689BytesTrie7currentEv_nid_postfix(&trie) == TrieNoMatch, "current after fail is NoMatch");
    Expect(_ZN6icu_689BytesTrie4nextEi_nid_postfix(&trie, -1) == TrieNoMatch, "next when stopped is NoMatch");

    std::uint8_t valBuf[4] = {0x12, 0x34, 0x56, 0x78};
    Expect(_ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(valBuf, 0x10) == 0, "readValue 1-byte");
    Expect(_ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(valBuf, 0x51) == 0x12, "readValue 2-byte");
    Expect(_ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(valBuf, 0x6c) == 0x1234, "readValue 3-byte");
    Expect(_ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(valBuf, 0x7e) == 0x123456, "readValue 4-byte");
    Expect(_ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(valBuf, 0x7f) == 0x12345678, "readValue 5-byte");

    std::uint8_t delta1[2] = {5, 0};
    std::uint8_t delta2[3] = {0xc1, 0x02, 0};
    std::uint8_t delta3[4] = {0xf1, 0x00, 0x02, 0};
    std::uint8_t delta4[5] = {0xfe, 0x00, 0x00, 0x02, 0};
    std::uint8_t delta5[6] = {0xff, 0x00, 0x00, 0x00, 0x02, 0};
    Expect(_ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(delta1) == delta1 + 1 + 5, "jumpByDelta 1-byte");
    Expect(_ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(delta2) == delta2 + 2 + 0x102, "jumpByDelta 2-byte");
    Expect(_ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(delta3) == delta3 + 3 + 0x10002, "jumpByDelta 3-byte");
    Expect(_ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(delta4) == delta4 + 4 + 2, "jumpByDelta 4-byte");
    Expect(_ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(delta5) == delta5 + 5 + 2, "jumpByDelta 5-byte");

    _ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(&cab);
    _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(reinterpret_cast<Icu::ByteSink*>(&cab), 'Z');
    Expect(cab.size == 1 && nextOut[0] == 'Z', "BytesTrie::append writes 1 byte");

    Icu::BytesTrie heapOwned{};
    heapOwned.ownedArray = static_cast<std::uint8_t*>(uprv_malloc_nid_postfix(16));
    _ZN6icu_689BytesTrieD1Ev_nid_postfix(&heapOwned);
    Expect(heapOwned.ownedArray == nullptr, "BytesTrie D1 releases ownedArray");
    heapOwned.ownedArray = static_cast<std::uint8_t*>(uprv_malloc_nid_postfix(16));
    _ZN6icu_689BytesTrieD2Ev_nid_postfix(&heapOwned);
    _ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix(&cab);
}

void TestUCharsTrie() {
    Icu::UCharsTrie trie{nullptr, kUCharsTrieData, kUCharsTrieData, -1};

    Expect(_ZNK6icu_6810UCharsTrie7currentEv_nid_postfix(&trie) == TrieNoValue, "UCharsTrie initial NoValue");
    Expect(_ZN6icu_6810UCharsTrie17firstForCodePointEi_nid_postfix(&trie, 0x1F600) == TrieNoValue,
        "firstForCodePoint supplementary");
    Expect(_ZN6icu_6810UCharsTrie16nextForCodePointEi_nid_postfix(&trie, '!') == TrieFinalValue,
        "nextForCodePoint '!' final");

    Expect(_ZN6icu_6810UCharsTrie17firstForCodePointEi_nid_postfix(&trie, 'a') == TrieIntermediateValue,
        "firstForCodePoint('a') intermediate");

    TestAppendable app{};
    app.vtable = &TestAppendableVtableInstance.d1;
    std::int32_t nextCount = _ZNK6icu_6810UCharsTrie13getNextUCharsERNS_10AppendableE_nid_postfix(
        &trie, reinterpret_cast<Icu::Appendable*>(&app));
    Expect(nextCount == 2 && app.reserved == 2 && app.data == std::u16string(u"bc"), "getNextUChars after 'a'");

    Expect(_ZN6icu_6810UCharsTrie4nextEi_nid_postfix(&trie, 'b') == TrieFinalValue, "UCharsTrie next('b')");

    trie.pos = kUCharsTrieData;
    trie.remainingMatchLength = -1;
    Icu::ConstChar16Ptr cptr{u"cat"};
    Expect(_ZN6icu_6810UCharsTrie4nextENS_14ConstChar16PtrEi_nid_postfix(&trie, &cptr, -1) == TrieFinalValue,
        "next(ConstChar16Ptr, -1)");

    app.data.clear();
    trie.pos = kUCharsTrieData;
    trie.remainingMatchLength = -1;
    std::int32_t rootCount = _ZNK6icu_6810UCharsTrie13getNextUCharsERNS_10AppendableE_nid_postfix(
        &trie, reinterpret_cast<Icu::Appendable*>(&app));
    Expect(rootCount == 6 && app.data == std::u16string({u'a', u'b', u'c', u'd', u'e', 0xD83D}),
        "UCharsTrie root binary branch getNextUChars");

    std::int32_t uniqueVal = -1;
    Expect(_ZN6icu_6810UCharsTrie15findUniqueValueEPKDsaRi_nid_postfix(kUCharsTrieData, 0, &uniqueVal) == 0,
        "root has no unique value");

    Icu::ConstChar16Ptr subPtr{u"a"};
    trie.pos = kUCharsTrieData;
    trie.remainingMatchLength = -1;
    _ZN6icu_6810UCharsTrie4nextENS_14ConstChar16PtrEi_nid_postfix(&trie, &subPtr, 1);
    Expect(_ZN6icu_6810UCharsTrie16nextForCodePointEi_nid_postfix(&trie, 0x10000) == TrieNoMatch,
        "nextForCodePoint mismatch");
    Expect(_ZNK6icu_6810UCharsTrie7currentEv_nid_postfix(&trie) == TrieNoMatch, "current mismatch");

    uniqueVal = -1;
    Expect(_ZN6icu_6810UCharsTrie15findUniqueValueEPKDsaRi_nid_postfix(kUniqueUChars, 0, &uniqueVal) == 1 && uniqueVal == 555,
        "UCharsTrie findUniqueValue finds 555");

    Icu::UCharsTrie heapOwned{};
    heapOwned.ownedArray = static_cast<char16_t*>(uprv_malloc_nid_postfix(32));
    _ZN6icu_6810UCharsTrieD1Ev_nid_postfix(&heapOwned);
    Expect(heapOwned.ownedArray == nullptr, "UCharsTrie D1 releases ownedArray");
    heapOwned.ownedArray = static_cast<char16_t*>(uprv_malloc_nid_postfix(32));
    _ZN6icu_6810UCharsTrieD2Ev_nid_postfix(&heapOwned);

    Expect(Throws([] { _ZNK6icu_689BytesTrie7currentEv_nid_postfix(nullptr); }), "null self throws");
}

} // namespace

int main() {
    std::int32_t err = Success;
    u_setMemoryFunctions_nid_postfix(nullptr, &HostAlloc, &HostRealloc, &HostFree, &err);
    Expect(err == Success, "setMemoryFunctions");

    TestByteSinkAndAppendable();
    TestBytesTrie();
    TestUCharsTrie();

    Expect(gLiveAllocations == 0, "no leaked allocations");
    return 0;
}
