#include "prx/libSceIcu/libSceIcu.hpp"
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t IllegalArgument = 1;

std::int32_t gLiveAllocations = 0;
std::int32_t gDeletedValues = 0;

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

struct BoxedInt {
    std::int32_t key;
    std::int32_t order;
};

BoxedInt* MakeBox(std::int32_t key, std::int32_t order = 0) {
    auto* box = static_cast<BoxedInt*>(uprv_malloc_nid_postfix(sizeof(BoxedInt)));
    box->key = key;
    box->order = order;
    return box;
}

void APS5_VABI DeleteBox(void* p) {
    if (p != nullptr) {
        ++gDeletedValues;
        IcuReleaseMemory_nid_no_patch(p);
    }
}

std::int8_t APS5_VABI EqualBox(UHashTok a, UHashTok b) {
    const auto* pa = static_cast<const BoxedInt*>(a.pointer);
    const auto* pb = static_cast<const BoxedInt*>(b.pointer);
    if (!pa || !pb) return pa == pb ? 1 : 0;
    return pa->key == pb->key ? 1 : 0;
}

std::int8_t APS5_VABI CompareBoxInt8(UHashTok a, UHashTok b) {
    const auto* pa = static_cast<const BoxedInt*>(a.pointer);
    const auto* pb = static_cast<const BoxedInt*>(b.pointer);
    if (pa->key < pb->key) return -1;
    if (pa->key > pb->key) return 1;
    return 0;
}

std::int8_t APS5_VABI CompareInt8(UHashTok a, UHashTok b) {
    if (a.integer < b.integer) return -1;
    if (a.integer > b.integer) return 1;
    return 0;
}

std::int32_t APS5_VABI ContextBoxCompare(const void* ctx, const void* left, const void* right) {
    const auto sign = *static_cast<const std::int32_t*>(ctx);
    const auto* ea = static_cast<const UHashTok*>(left);
    const auto* eb = static_cast<const UHashTok*>(right);
    const auto* pa = static_cast<const BoxedInt*>(ea->pointer);
    const auto* pb = static_cast<const BoxedInt*>(eb->pointer);
    if (pa->key < pb->key) return -1 * sign;
    if (pa->key > pb->key) return 1 * sign;
    return 0;
}

void APS5_VABI AssignBox(UHashTok* dst, UHashTok* src) {
    const auto* s = static_cast<const BoxedInt*>(src->pointer);
    dst->pointer = MakeBox(s->key, s->order);
}

struct ScopedVector {
    Icu::UVector raw{};

    explicit ScopedVector(std::int32_t* status) {
        _ZN6icu_687UVectorC1ER10UErrorCode_nid_postfix(&raw, status);
    }

    ScopedVector(std::int32_t cap, std::int32_t* status) {
        _ZN6icu_687UVectorC2EiR10UErrorCode_nid_postfix(&raw, cap, status);
    }

    ScopedVector(GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status) {
        _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(&raw, d, c, status);
    }

    ~ScopedVector() {
        _ZN6icu_687UVectorD1Ev_nid_postfix(&raw);
    }

    ScopedVector(const ScopedVector&) = delete;
    ScopedVector& operator=(const ScopedVector&) = delete;
};

void TestConstructorsAndRtti() {
    std::int32_t err = Success;
    ScopedVector v1(&err);
    Expect(err == Success && v1.raw.capacity == 8 && v1.raw.count == 0, "default C1");

    ScopedVector v2(0, &err);
    Expect(err == Success && v2.raw.capacity == 8, "sized C2 clamps 0 -> 8");

    ScopedVector v3(INT32_MAX, &err);
    Expect(err == Success && v3.raw.capacity == 8, "huge C2 clamps to 8");

    ScopedVector v4(&DeleteBox, &EqualBox, &err);
    Expect(err == Success && v4.raw.deleter == &DeleteBox && v4.raw.comparer == &EqualBox, "deleter/comparer C1");

    void* vecId = _ZN6icu_687UVector16getStaticClassIDEv_nid_postfix();
    Expect(vecId != nullptr && _ZNK6icu_687UVector17getDynamicClassIDEv_nid_postfix(&v1.raw) == vecId, "UVector RTTI");

    const auto* vt = static_cast<void* const*>(v1.raw.vtable);
    auto vDynamic = reinterpret_cast<void* (APS5_VABI*)(const Icu::UVector*)>(vt[2]);
    Expect(vDynamic(&v1.raw) == vecId, "UVector vtable getDynamicClassID");

    auto* h1 = static_cast<Icu::UVector*>(uprv_malloc_nid_postfix(sizeof(Icu::UVector)));
    _ZN6icu_687UVectorC2ER10UErrorCode_nid_postfix(h1, &err);
    Expect(err == Success && h1->capacity == 8, "heap C2 default");
    uprv_deleteUObject_nid_postfix(h1);

    auto* h2 = static_cast<Icu::UVector*>(uprv_malloc_nid_postfix(sizeof(Icu::UVector)));
    _ZN6icu_687UVectorC1EiR10UErrorCode_nid_postfix(h2, 16, &err);
    Expect(err == Success && h2->capacity == 16, "heap C1 sized");
    _ZN6icu_687UVectorD0Ev_nid_postfix(h2);

    auto* h3 = static_cast<Icu::UVector*>(uprv_malloc_nid_postfix(sizeof(Icu::UVector)));
    _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(h3, &DeleteBox, &EqualBox, &err);
    Expect(err == Success && h3->capacity == 8, "heap C2 d/c");
    _ZN6icu_687UVectorD2Ev_nid_postfix(h3);
    IcuReleaseMemory_nid_no_patch(h3);

    auto* h4 = static_cast<Icu::UVector*>(uprv_malloc_nid_postfix(sizeof(Icu::UVector)));
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(h4, &DeleteBox, &EqualBox, 12, &err);
    Expect(err == Success && h4->capacity == 12, "heap C1 d/c/cap");
    _ZN6icu_687UVectorD0Ev_nid_postfix(h4);

    auto* h5 = static_cast<Icu::UVector*>(uprv_malloc_nid_postfix(sizeof(Icu::UVector)));
    _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(h5, nullptr, nullptr, 5, &err);
    Expect(err == Success && h5->capacity == 5, "heap C2 d/c/cap");
    _ZN6icu_687UVectorD0Ev_nid_postfix(h5);

    Icu::UVector manual{};
    _ZN6icu_687UVector5_initEiR10UErrorCode_nid_postfix(&manual, 6, &err);
    Expect(err == Success && manual.capacity == 6, "direct _init");
    _ZN6icu_687UVectorD2Ev_nid_postfix(&manual);
}

void TestMutationOwnershipAndSetOps() {
    std::int32_t err = Success;
    gDeletedValues = 0;

    ScopedVector owned(&DeleteBox, &EqualBox, &err);
    for (int i = 0; i < 10; ++i) {
        _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(&owned.raw, MakeBox(i), &err);
    }
    Expect(err == Success && owned.raw.count == 10 && owned.raw.capacity >= 10, "pointer addElement grew");

    _ZN6icu_687UVector12setElementAtEPvi_nid_postfix(&owned.raw, MakeBox(99), 2);
    Expect(gDeletedValues == 1 && static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&owned.raw, 2))->key == 99, "setElementAt replaces and deletes old");
    _ZN6icu_687UVector12setElementAtEPvi_nid_postfix(&owned.raw, MakeBox(555), 99);
    Expect(gDeletedValues == 2, "setElementAt OOB deletes incoming when deleter set");

    _ZN6icu_687UVector15insertElementAtEPviR10UErrorCode_nid_postfix(&owned.raw, MakeBox(42), 1, &err);
    Expect(err == Success && owned.raw.count == 11, "insertElementAt pointer");
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&owned.raw, 1))->key == 42, "elementAt inserted");

    std::int32_t badErr = IllegalArgument;
    _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(&owned.raw, MakeBox(111), &badErr);
    Expect(gDeletedValues == 3, "addElement deletes on failure");

    badErr = Success;
    _ZN6icu_687UVector15insertElementAtEPviR10UErrorCode_nid_postfix(&owned.raw, MakeBox(222), 999, &badErr);
    Expect(badErr == IllegalArgument && gDeletedValues == 4, "insertElementAt deletes on OOB failure");

    auto* orphan = static_cast<BoxedInt*>(_ZN6icu_687UVector15orphanElementAtEi_nid_postfix(&owned.raw, 1));
    Expect(orphan != nullptr && orphan->key == 42 && gDeletedValues == 4, "orphan transfers ownership");
    DeleteBox(orphan);

    BoxedInt key4{4, 0};
    Expect(_ZN6icu_687UVector13removeElementEPv_nid_postfix(&owned.raw, &key4) == 1 && gDeletedValues == 6, "removeElement uses comparer and deleter");
    Expect(_ZN6icu_687UVector13removeElementEPv_nid_postfix(&owned.raw, &key4) == 0, "removeElement missing returns 0");

    void* arrayBuf[16]{};
    Expect(_ZNK6icu_687UVector7toArrayEPPv_nid_postfix(&owned.raw, arrayBuf) == arrayBuf, "toArray returns buffer");
    Expect(static_cast<BoxedInt*>(arrayBuf[0])->key == 0, "toArray element 0 matches");

    ScopedVector copyTarget(&DeleteBox, &EqualBox, &err);
    _ZN6icu_687UVector6assignERKS0_PFvP8UElementS4_ER10UErrorCode_nid_postfix(&copyTarget.raw, &owned.raw, &AssignBox, &err);
    Expect(err == Success && copyTarget.raw.count == owned.raw.count, "assign copies elements");
    Expect(_ZNK6icu_687UVector6equalsERKS0__nid_postfix(&copyTarget.raw, &owned.raw) == 0, "equals with UKeyComparator expecting ptr compares");
    Expect(_ZN6icu_687UVectoreqERKS0__nid_postfix(&copyTarget.raw, &owned.raw), "operator== eq matches via comparer");

    _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(&copyTarget.raw, MakeBox(888), &err);
    Expect(!_ZN6icu_687UVectoreqERKS0__nid_postfix(&copyTarget.raw, &owned.raw), "eq false when counts differ");

    _ZN6icu_687UVector7setSizeEiR10UErrorCode_nid_postfix(&copyTarget.raw, 4, &err);
    Expect(err == Success && copyTarget.raw.count == 4, "setSize shrinks with deleter");

    _ZN6icu_687UVector17removeAllElementsEv_nid_postfix(&copyTarget.raw);
    Expect(copyTarget.raw.count == 0, "removeAllElements clears owned");

    Expect(_ZN6icu_687UVector10setDeleterEPFvPvE_nid_postfix(&copyTarget.raw, nullptr) == &DeleteBox, "setDeleter returns old");
    Expect(_ZN6icu_687UVector11setComparerEPFa8UElementS1_E_nid_postfix(&copyTarget.raw, nullptr) == &EqualBox, "setComparer returns old");

    ScopedVector iv1(&err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&iv1.raw, 10, &err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&iv1.raw, 20, &err);
    _ZN6icu_687UVector15insertElementAtEiiR10UErrorCode_nid_postfix(&iv1.raw, 15, 1, &err);
    _ZN6icu_687UVector12setElementAtEii_nid_postfix(&iv1.raw, 99, 2);
    Expect(_ZNK6icu_687UVector10elementAtiEi_nid_postfix(&iv1.raw, 0) == 10 && _ZNK6icu_687UVector10elementAtiEi_nid_postfix(&iv1.raw, 2) == 99, "int element ops");
    Expect(_ZNK6icu_687UVector7indexOfEii_nid_postfix(&iv1.raw, 15, 0) == 1, "indexOf int");
    UHashTok tok{};
    tok.integer = 99;
    Expect(_ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(&iv1.raw, tok, 0, 0) == 2, "indexOf UElement");

    ScopedVector iv2(&err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&iv2.raw, 10, &err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&iv2.raw, 99, &err);
    Expect(_ZNK6icu_687UVector11containsAllERKS0__nid_postfix(&iv1.raw, &iv2.raw) == 1, "containsAll true");
    Expect(_ZNK6icu_687UVector12containsNoneERKS0__nid_postfix(&iv1.raw, &iv2.raw) == 0, "containsNone false");
    Expect(_ZN6icu_687UVector9retainAllERKS0__nid_postfix(&iv1.raw, &iv2.raw) == 1 && iv1.raw.count == 2, "retainAll removes 15");
    Expect(_ZN6icu_687UVector9removeAllERKS0__nid_postfix(&iv1.raw, &iv2.raw) == 1 && iv1.raw.count == 0, "removeAll empties iv1");
    Expect(_ZNK6icu_687UVector12containsNoneERKS0__nid_postfix(&iv1.raw, &iv2.raw) == 1, "containsNone true");

    ScopedVector eqNoCmp1(&err);
    ScopedVector eqNoCmp2(&err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&eqNoCmp1.raw, 5, &err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&eqNoCmp2.raw, 5, &err);
    Expect(_ZNK6icu_687UVector6equalsERKS0__nid_postfix(&eqNoCmp1.raw, &eqNoCmp2.raw) == 1, "equals without comparer");
}

void TestSortingAndSortedInsert() {
    std::int32_t err = Success;
    ScopedVector boxes(&DeleteBox, nullptr, &err);
    _ZN6icu_687UVector12sortedInsertEPvPFa8UElementS2_ER10UErrorCode_nid_postfix(&boxes.raw, MakeBox(30, 1), &CompareBoxInt8, &err);
    _ZN6icu_687UVector12sortedInsertEPvPFa8UElementS2_ER10UErrorCode_nid_postfix(&boxes.raw, MakeBox(10, 2), &CompareBoxInt8, &err);
    UHashTok tok{};
    tok.pointer = MakeBox(20, 3);
    _ZN6icu_687UVector12sortedInsertE8UElementPFaS1_S1_ER10UErrorCode_nid_postfix(&boxes.raw, tok, &CompareBoxInt8, &err);
    _ZN6icu_687UVector12sortedInsertEPvPFa8UElementS2_ER10UErrorCode_nid_postfix(&boxes.raw, MakeBox(20, 4), &CompareBoxInt8, &err);
    Expect(err == Success && boxes.raw.count == 4, "sortedInsert pointer + UElement");
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 0))->key == 10, "sorted[0] == 10");
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 3))->key == 30, "sorted[3] == 30");

    std::int32_t descSign = -1;
    _ZN6icu_687UVector19sortWithUComparatorEPFiPKvS2_S2_ES2_R10UErrorCode_nid_postfix(&boxes.raw, &ContextBoxCompare, &descSign, &err);
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 0))->key == 30, "descending UComparator[0]");
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 1))->order == 3, "stable sort preserves order");
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 2))->order == 4, "stable sort preserves order 2");

    _ZN6icu_687UVector4sortEPFa8UElementS1_ER10UErrorCode_nid_postfix(&boxes.raw, &CompareBoxInt8, &err);
    Expect(static_cast<BoxedInt*>(_ZNK6icu_687UVector9elementAtEi_nid_postfix(&boxes.raw, 0))->key == 10, "sort restores ascending");

    ScopedVector ints(&err);
    _ZN6icu_687UVector12sortedInsertEiPFa8UElementS1_ER10UErrorCode_nid_postfix(&ints.raw, 50, &CompareInt8, &err);
    _ZN6icu_687UVector12sortedInsertEiPFa8UElementS1_ER10UErrorCode_nid_postfix(&ints.raw, 10, &CompareInt8, &err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(&ints.raw, 25, &err);
    _ZN6icu_687UVector5sortiER10UErrorCode_nid_postfix(&ints.raw, &err);
    Expect(_ZNK6icu_687UVector10elementAtiEi_nid_postfix(&ints.raw, 0) == 10 &&
           _ZNK6icu_687UVector10elementAtiEi_nid_postfix(&ints.raw, 1) == 25 &&
           _ZNK6icu_687UVector10elementAtiEi_nid_postfix(&ints.raw, 2) == 50, "sorti orders integers");
}

void TestUStack() {
    std::int32_t err = Success;
    auto* s1 = static_cast<Icu::UStack*>(uprv_malloc_nid_postfix(sizeof(Icu::UStack)));
    _ZN6icu_686UStackC1ER10UErrorCode_nid_postfix(s1, &err);
    Expect(err == Success && s1->capacity == 8, "UStack default C1");

    void* stackId = _ZN6icu_686UStack16getStaticClassIDEv_nid_postfix();
    Expect(stackId != nullptr && stackId != _ZN6icu_687UVector16getStaticClassIDEv_nid_postfix(), "UStack distinct RTTI");
    Expect(_ZNK6icu_686UStack17getDynamicClassIDEv_nid_postfix(s1) == stackId, "UStack dynamic class ID");

    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(s1, 100, &err);
    _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(s1, 200, &err);
    Expect(_ZN6icu_686UStack4popiEv_nid_postfix(s1) == 200, "popi pops top");
    Expect(_ZN6icu_686UStack4popiEv_nid_postfix(s1) == 100, "popi pops bottom");
    Expect(_ZN6icu_686UStack4popiEv_nid_postfix(s1) == 0, "popi empty returns 0");
    uprv_deleteUObject_nid_postfix(s1);

    auto* s2 = static_cast<Icu::UStack*>(uprv_malloc_nid_postfix(sizeof(Icu::UStack)));
    _ZN6icu_686UStackC2EiR10UErrorCode_nid_postfix(s2, 4, &err);
    int a = 1, b = 2, c = 3;
    _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(s2, &a, &err);
    _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(s2, &b, &err);
    Expect(_ZNK6icu_686UStack6searchEPv_nid_postfix(s2, &b) == 1, "search top is 1");
    Expect(_ZNK6icu_686UStack6searchEPv_nid_postfix(s2, &a) == 2, "search below top is 2");
    Expect(_ZNK6icu_686UStack6searchEPv_nid_postfix(s2, &c) == -1, "search missing is -1");
    Expect(_ZN6icu_686UStack3popEv_nid_postfix(s2) == &b, "pop returns top");
    _ZN6icu_686UStackD0Ev_nid_postfix(s2);

    Icu::UStack s3{}, s4{}, s5{}, s6{}, s7{}, s8{};
    _ZN6icu_686UStackC2ER10UErrorCode_nid_postfix(&s3, &err);
    _ZN6icu_686UStackC1EiR10UErrorCode_nid_postfix(&s4, 5, &err);
    _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(&s5, &DeleteBox, &EqualBox, &err);
    _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(&s6, nullptr, nullptr, &err);
    _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(&s7, &DeleteBox, nullptr, 3, &err);
    _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(&s8, nullptr, nullptr, 3, &err);
    _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(&s5, MakeBox(7), &err);
    auto* popped = static_cast<BoxedInt*>(_ZN6icu_686UStack3popEv_nid_postfix(&s5));
    Expect(popped != nullptr && popped->key == 7, "pop orphans from owned UStack");
    DeleteBox(popped);
    _ZN6icu_686UStackD1Ev_nid_postfix(&s3);
    _ZN6icu_686UStackD2Ev_nid_postfix(&s4);
    _ZN6icu_686UStackD1Ev_nid_postfix(&s5);
    _ZN6icu_686UStackD1Ev_nid_postfix(&s6);
    _ZN6icu_686UStackD1Ev_nid_postfix(&s7);
    _ZN6icu_686UStackD1Ev_nid_postfix(&s8);

    Expect(Throws([] { _ZN6icu_687UVector17removeAllElementsEv_nid_postfix(nullptr); }), "null self throws");
}

} // namespace

int main() {
    std::int32_t err = Success;
    u_setMemoryFunctions_nid_postfix(nullptr, &HostAlloc, &HostRealloc, &HostFree, &err);
    Expect(err == Success, "setMemoryFunctions");

    TestConstructorsAndRtti();
    TestMutationOwnershipAndSetOps();
    TestSortingAndSortedInsert();
    TestUStack();

    Expect(gLiveAllocations == 0, "no leaked allocations");
    return 0;
}
