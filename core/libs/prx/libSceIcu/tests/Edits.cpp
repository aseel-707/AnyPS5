#include "prx/libSceIcu/libSceIcu.hpp"
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t IndexOutOfBounds = 8;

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

struct ScopedEdits {
    Icu::Edits raw{};

    ScopedEdits() {
        raw.array = raw.stackArray;
        raw.capacity = Icu::EditsStackCapacity;
        raw.length = 0;
        raw.delta = 0;
        raw.numChanges = 0;
        raw.errorCode = Success;
    }

    ~ScopedEdits() {
        _ZN6icu_685EditsD1Ev_nid_postfix(&raw);
    }

    ScopedEdits(const ScopedEdits&) = delete;
    ScopedEdits& operator=(const ScopedEdits&) = delete;
};

void TestEditsBasicsAndGrowth() {
    ScopedEdits edits;
    Expect(edits.raw.capacity == 100 && edits.raw.array == edits.raw.stackArray, "initial capacity");

    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 0);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 0, 0);
    Expect(edits.raw.length == 0 && edits.raw.numChanges == 0 && edits.raw.delta == 0, "zero edits are no-op");

    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 10);
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 4090);
    Expect(edits.raw.length == 2 && edits.raw.numChanges == 0 && edits.raw.delta == 0, "unchanged split");

    _ZN6icu_685Edits5resetEv_nid_postfix(&edits.raw);
    Expect(edits.raw.length == 0 && edits.raw.errorCode == Success, "reset clears state");

    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, -1);
    std::int32_t err = Success;
    Expect(_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(&edits.raw, &err) == 1, "copyErrorTo copies error");
    Expect(err == IllegalArgument, "negative unchanged sets IllegalArgument");

    err = IndexOutOfBounds;
    Expect(_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(&edits.raw, &err) == 1, "copyErrorTo keeps existing failure");
    Expect(err == IndexOutOfBounds, "existing error preserved");

    _ZN6icu_685Edits5resetEv_nid_postfix(&edits.raw);
    err = Success;
    Expect(_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(&edits.raw, &err) == 0 && err == Success, "copyErrorTo returns 0 on success");

    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, -1, 1);
    Expect(edits.raw.errorCode == IllegalArgument, "negative oldLength sets error");

    _ZN6icu_685Edits5resetEv_nid_postfix(&edits.raw);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 0, INT32_MAX);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 0, 1);
    Expect(edits.raw.errorCode == IndexOutOfBounds, "delta overflow sets IndexOutOfBounds");

    _ZN6icu_685Edits5resetEv_nid_postfix(&edits.raw);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, INT32_MAX, 0);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 2, 0);
    Expect(edits.raw.errorCode == IndexOutOfBounds, "delta underflow sets IndexOutOfBounds");

    _ZN6icu_685Edits5resetEv_nid_postfix(&edits.raw);
    for (int i = 0; i < 250; ++i) {
        _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 1, 2);
        _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 1);
    }
    Expect(edits.raw.array != edits.raw.stackArray && edits.raw.capacity >= 500, "grew to heap");
    Expect(edits.raw.numChanges == 250 && edits.raw.delta == 250, "counts match after growth");

    ScopedEdits direct;
    _ZN6icu_685Edits6appendEi_nid_postfix(&direct.raw, 0);
    Expect(direct.raw.length == 1, "direct append");
    Expect(_ZN6icu_685Edits9growArrayEv_nid_postfix(&direct.raw) == 1 && direct.raw.capacity == 2000, "direct growArray");
    _ZN6icu_685EditsD2Ev_nid_postfix(&direct.raw);
    direct.raw.array = direct.raw.stackArray;
    direct.raw.capacity = Icu::EditsStackCapacity;
    direct.raw.length = 0;
}

void TestCopyAndMove() {
    ScopedEdits stackSrc;
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&stackSrc.raw, 3);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&stackSrc.raw, 2, 5);

    ScopedEdits copyDst;
    Expect(_ZN6icu_685EditsaSERKS0__nid_postfix(&copyDst.raw, &stackSrc.raw) == &copyDst.raw, "copy assign returns self");
    Expect(_ZN6icu_685EditsaSERKS0__nid_postfix(&copyDst.raw, &copyDst.raw) == &copyDst.raw, "self copy assign returns self");
    Expect(copyDst.raw.length == stackSrc.raw.length && copyDst.raw.delta == 3, "stack copy contents match");

    ScopedEdits heapSrc;
    for (int i = 0; i < 120; ++i) {
        _ZN6icu_685Edits10addReplaceEii_nid_postfix(&heapSrc.raw, 2, 3);
        _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&heapSrc.raw, 1);
    }
    std::int32_t expectedLen = heapSrc.raw.length;
    Expect(_ZN6icu_685EditsaSERKS0__nid_postfix(&copyDst.raw, &heapSrc.raw) == &copyDst.raw, "heap copy assign");
    Expect(copyDst.raw.length == expectedLen && copyDst.raw.array != heapSrc.raw.array, "deep copy owns buffer");

    ScopedEdits moveDst;
    Expect(_ZN6icu_685EditsaSEOS0__nid_postfix(&moveDst.raw, &heapSrc.raw) == &moveDst.raw, "heap move assign returns self");
    Expect(moveDst.raw.length == expectedLen && moveDst.raw.array != moveDst.raw.stackArray, "move stole heap buffer");
    Expect(heapSrc.raw.length == 0 && heapSrc.raw.array == heapSrc.raw.stackArray, "moved-from reset to stack");
    Expect(_ZN6icu_685EditsaSEOS0__nid_postfix(&moveDst.raw, &moveDst.raw) == &moveDst.raw, "self move assign is safe");

    ScopedEdits stackMoveDst;
    Expect(_ZN6icu_685EditsaSEOS0__nid_postfix(&stackMoveDst.raw, &stackSrc.raw) == &stackMoveDst.raw, "stack move assign");
    Expect(stackMoveDst.raw.length == stackSrc.raw.length && stackMoveDst.raw.array == stackMoveDst.raw.stackArray, "stack move copies inline");
}

void TestIteratorAndIndexMapping() {
    ScopedEdits edits;
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 4);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 1, 2);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 1, 2);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 1, 2);
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 3);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&edits.raw, 70, 50000);
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&edits.raw, 2);

    Icu::EditsIterator fine{};
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(&fine, edits.raw.array, edits.raw.length, 0, 0);
    std::int32_t err = Success;

    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && !fine.changed && fine.oldLength == 4 && fine.srcIndex == 0 && fine.destIndex == 0, "span 0 unchanged");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && fine.changed && fine.oldLength == 1 && fine.newLength == 2 && fine.srcIndex == 4 && fine.destIndex == 4 && fine.replIndex == 0, "span 1 compressed change #1");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && fine.srcIndex == 5 && fine.destIndex == 6 && fine.replIndex == 2, "span 2 compressed change #2");
    Expect(_ZN6icu_685Edits8Iterator8previousER10UErrorCode_nid_postfix(&fine, &err) == 1 && fine.srcIndex == 5 && fine.destIndex == 6, "turn around previous");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && fine.srcIndex == 5 && fine.destIndex == 6, "turn around back to next");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && fine.srcIndex == 6 && fine.destIndex == 8, "span 3 compressed change #3");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && !fine.changed && fine.oldLength == 3 && fine.srcIndex == 7 && fine.destIndex == 10 && fine.replIndex == 6, "span 4 unchanged");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && fine.changed && fine.oldLength == 70 && fine.newLength == 50000 && fine.srcIndex == 10 && fine.destIndex == 13, "span 5 large change");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 1 && !fine.changed && fine.oldLength == 2 && fine.srcIndex == 80 && fine.destIndex == 50013, "span 6 trailing unchanged");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&fine, 0, &err) == 0, "end returns 0");

    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, -1, &err) == 0, "dest from negative src");
    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, 2, &err) == 2, "dest inside first unchanged");
    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, 5, &err) == 6, "dest at second change start");
    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, 40, &err) == 50013, "dest inside large replacement maps to end");
    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, 81, &err) == 50014, "dest inside final unchanged");
    Expect(_ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(&fine, 82, &err) == 50015, "dest at end");
    Expect(_ZN6icu_685Edits8Iterator31sourceIndexFromDestinationIndexEiR10UErrorCode_nid_postfix(&fine, 20000, &err) == 80, "src inside large replacement maps to end");
    Expect(_ZN6icu_685Edits8Iterator31sourceIndexFromDestinationIndexEiR10UErrorCode_nid_postfix(&fine, 5, &err) == 5, "src in middle of 1:2 change maps to end");
    Expect(_ZN6icu_685Edits8Iterator31sourceIndexFromDestinationIndexEiR10UErrorCode_nid_postfix(&fine, 8, &err) == 6, "src after 2 changes");
    Expect(_ZN6icu_685Edits8Iterator9findIndexEiaR10UErrorCode_nid_postfix(&fine, 999999, 1, &err) == 1, "findIndex past end returns 1");
    Expect(err == Success, "no iterator error");

    Icu::EditsIterator coarse{};
    _ZN6icu_685Edits8IteratorC2EPKtiaa_nid_postfix(&coarse, edits.raw.array, edits.raw.length, 1, 1);
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&coarse, 1, &err) == 1 && coarse.changed && coarse.oldLength == 3 && coarse.newLength == 6 && coarse.srcIndex == 4, "coarse onlyChanges first");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&coarse, 1, &err) == 1 && coarse.changed && coarse.oldLength == 70 && coarse.newLength == 50000 && coarse.srcIndex == 10, "coarse onlyChanges second");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&coarse, 1, &err) == 0, "coarse end");

    std::uint16_t headBuf[2] = {0x7000, 0x8123};
    Icu::EditsIterator helper{};
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(&helper, headBuf, 2, 0, 0);
    helper.index = 1;
    Expect(_ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(&helper, 61) == 0x123 && helper.index == 2, "readLength 1-trail");
    helper.oldLength = 3;
    helper.newLength = 5;
    helper.changed = 1;
    _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(&helper);
    Expect(helper.srcIndex == 3 && helper.replIndex == 5 && helper.destIndex == 5, "updateNextIndexes");
    _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(&helper);
    Expect(helper.srcIndex == 0 && helper.replIndex == 0 && helper.destIndex == 0, "updatePreviousIndexes");
    Expect(_ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(&helper) == 0 && helper.oldLength == 0 && helper.newLength == 0, "noNext");
}

void TestMergeAndAppend() {
    ScopedEdits ab;
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&ab.raw, 2);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&ab.raw, 3, 1);
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&ab.raw, 4);

    ScopedEdits bc;
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&bc.raw, 1);
    _ZN6icu_685Edits10addReplaceEii_nid_postfix(&bc.raw, 2, 5);
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&bc.raw, 4);

    ScopedEdits ac;
    std::int32_t err = Success;
    _ZN6icu_685Edits14mergeAndAppendERKS0_S2_R10UErrorCode_nid_postfix(&ac.raw, &ab.raw, &bc.raw, &err);
    Expect(err == Success && ac.raw.delta == 1, "merge delta (9 -> 10)");

    Icu::EditsIterator it{};
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(&it, ac.raw.array, ac.raw.length, 0, 0);
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&it, 0, &err) == 1 && !it.changed && it.oldLength == 1, "merged unchanged[0]");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&it, 0, &err) == 1 && it.changed && it.oldLength == 4 && it.newLength == 5, "merged change");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&it, 0, &err) == 1 && !it.changed && it.oldLength == 4, "merged unchanged[1]");
    Expect(_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&it, 0, &err) == 0, "merged end");

    ScopedEdits aliasTest;
    for (int i = 0; i < 120; ++i) {
        _ZN6icu_685Edits10addReplaceEii_nid_postfix(&aliasTest.raw, 1, 2);
    }
    ScopedEdits step;
    for (int i = 0; i < 120; ++i) {
        _ZN6icu_685Edits10addReplaceEii_nid_postfix(&step.raw, 2, 3);
    }
    _ZN6icu_685Edits14mergeAndAppendERKS0_S2_R10UErrorCode_nid_postfix(&aliasTest.raw, &aliasTest.raw, &step.raw, &err);
    Expect(err == Success && aliasTest.raw.delta == 360, "self-aliasing mergeAndAppend with heap growth");

    ScopedEdits mismatch;
    _ZN6icu_685Edits12addUnchangedEi_nid_postfix(&mismatch.raw, 1);
    std::int32_t badErr = Success;
    _ZN6icu_685Edits14mergeAndAppendERKS0_S2_R10UErrorCode_nid_postfix(&ac.raw, &ab.raw, &mismatch.raw, &badErr);
    Expect(badErr == IllegalArgument, "mismatched lengths fail with IllegalArgument");

    Expect(Throws([] { _ZN6icu_685Edits5resetEv_nid_postfix(nullptr); }), "null self throws");
}

} // namespace

int main() {
    std::int32_t err = Success;
    u_setMemoryFunctions_nid_postfix(nullptr, &HostAlloc, &HostRealloc, &HostFree, &err);
    Expect(err == Success, "setMemoryFunctions");

    TestEditsBasicsAndGrowth();
    TestCopyAndMove();
    TestIteratorAndIndexMapping();
    TestMergeAndAppend();

    Expect(gLiveAllocations == 0, "no leaked allocations");
    return 0;
}
