#include "prx/libSceIcu/libSceIcu.hpp"
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t BufferOverflowError = 15;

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

struct ScopedVector {
    Icu::UVector32 raw{};

    explicit ScopedVector(std::int32_t* status) {
        _ZN6icu_689UVector32C1ER10UErrorCode_nid_postfix(&raw, status);
    }

    ScopedVector(std::int32_t initialCapacity, std::int32_t* status) {
        _ZN6icu_689UVector32C2EiR10UErrorCode_nid_postfix(&raw, initialCapacity, status);
    }

    ~ScopedVector() {
        _ZN6icu_689UVector32D1Ev_nid_postfix(&raw);
    }

    ScopedVector(const ScopedVector&) = delete;
    ScopedVector& operator=(const ScopedVector&) = delete;
};

void TestUMemoryAndUObject() {
    void* p = _ZN6icu_687UMemorynwEm_nid_postfix(sizeof(Icu::UObject));
    Expect(p != nullptr && gLiveAllocations == 1, "UMemorynw allocates");
    _ZN6icu_687UMemorydlEPv_nid_postfix(p);
    _ZN6icu_687UMemorydlEPv_nid_postfix(nullptr);
    Expect(gLiveAllocations == 0, "UMemorydl frees and ignores null");

    void* arr = _ZN6icu_687UMemorynaEm_nid_postfix(64);
    Expect(arr != nullptr && gLiveAllocations == 1, "UMemoryna allocates");
    _ZN6icu_687UMemorydaEPv_nid_postfix(arr);
    _ZN6icu_687UMemorydaEPv_nid_postfix(nullptr);
    Expect(gLiveAllocations == 0, "UMemoryda frees and ignores null");

    void* zero = _ZN6icu_687UMemorynwEm_nid_postfix(0);
    Expect(zero != nullptr && gLiveAllocations == 0, "zero size allocation uses sentinel");
    _ZN6icu_687UMemorydlEPv_nid_postfix(zero);

    auto* obj = static_cast<Icu::UObject*>(_ZN6icu_687UMemorynwEm_nid_postfix(sizeof(Icu::UObject)));
    obj->vtable = nullptr;
    _ZN6icu_687UObjectD2Ev_nid_postfix(obj);
    Expect(obj->vtable != nullptr, "UObjectD2 sets vtable");
    Expect(_ZNK6icu_687UObject17getDynamicClassIDEv_nid_postfix(obj) == nullptr, "UObject getDynamicClassID null");
    _ZN6icu_687UObjectD0Ev_nid_postfix(obj);
    Expect(gLiveAllocations == 0, "UObjectD0 frees object");

    Icu::UObject stackObj{};
    _ZN6icu_687UObjectD1Ev_nid_postfix(&stackObj);
    uprv_deleteUObject_nid_postfix(nullptr);
}

void TestConstructorsAndRtti() {
    std::int32_t err = Success;
    ScopedVector def(&err);
    Expect(err == Success && def.raw.capacity == 8 && def.raw.count == 0 && def.raw.elements != nullptr, "default ctor");

    void* staticId = _ZN6icu_689UVector3216getStaticClassIDEv_nid_postfix();
    Expect(staticId != nullptr, "getStaticClassID non-null");
    Expect(_ZNK6icu_689UVector3217getDynamicClassIDEv_nid_postfix(&def.raw) == staticId, "dynamic matches static class id");

    const auto* vt = static_cast<void* const*>(def.raw.vtable);
    auto vGetDynamic = reinterpret_cast<void* (APS5_VABI*)(const Icu::UVector32*)>(vt[2]);
    Expect(vGetDynamic(&def.raw) == staticId, "vtable dynamic class id matches");

    auto* heapVec = static_cast<Icu::UVector32*>(_ZN6icu_687UMemorynwEm_nid_postfix(sizeof(Icu::UVector32)));
    _ZN6icu_689UVector32C2ER10UErrorCode_nid_postfix(heapVec, &err);
    Expect(err == Success && heapVec->capacity == 8, "C2 default ctor");
    uprv_deleteUObject_nid_postfix(heapVec);

    auto* heapVecSized = static_cast<Icu::UVector32*>(_ZN6icu_687UMemorynwEm_nid_postfix(sizeof(Icu::UVector32)));
    _ZN6icu_689UVector32C1EiR10UErrorCode_nid_postfix(heapVecSized, 20, &err);
    Expect(err == Success && heapVecSized->capacity == 20, "C1 sized ctor");
    _ZN6icu_689UVector32D0Ev_nid_postfix(heapVecSized);

    ScopedVector nonPos(0, &err);
    Expect(err == Success && nonPos.raw.capacity == 8, "non-positive capacity falls back to 8");

    ScopedVector huge(INT32_MAX, &err);
    Expect(err == Success && huge.raw.capacity == 0, "huge capacity clamps via maxCapacity");
    Expect(huge.raw.maxCapacity == 0, "maxCapacity starts 0");

    Icu::UVector32 manual{};
    _ZN6icu_689UVector325_initEiR10UErrorCode_nid_postfix(&manual, 4, &err);
    Expect(err == Success && manual.capacity == 4, "direct _init");
    _ZN6icu_689UVector32D2Ev_nid_postfix(&manual);

    Expect(MemoryAllocationError == 7, "status constant defined");
}

void TestMutationAndSetOperations() {
    std::int32_t err = Success;
    ScopedVector a(2, &err);
    for (int i = 0; i < 10; ++i) {
        _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(&a.raw, i * 10, a.raw.count, &err);
    }
    Expect(err == Success && a.raw.count == 10 && a.raw.capacity >= 10, "insertElementAt grew vector");

    _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(&a.raw, 999, -1, &err);
    _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(&a.raw, 999, 99, &err);
    Expect(a.raw.count == 10, "out of range insert is ignored");

    _ZN6icu_689UVector3212setElementAtEii_nid_postfix(&a.raw, 777, 1);
    _ZN6icu_689UVector3212setElementAtEii_nid_postfix(&a.raw, 777, -1);
    _ZN6icu_689UVector3212setElementAtEii_nid_postfix(&a.raw, 777, 100);
    Expect(a.raw.elements[1] == 777, "setElementAt updates valid index only");

    Expect(_ZNK6icu_689UVector327indexOfEii_nid_postfix(&a.raw, 777, 0) == 1, "indexOf finds 777");
    Expect(_ZNK6icu_689UVector327indexOfEii_nid_postfix(&a.raw, 777, -5) == 1, "indexOf handles negative startIndex");
    Expect(_ZNK6icu_689UVector327indexOfEii_nid_postfix(&a.raw, 777, 2) == -1, "indexOf respects startIndex");

    _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(&a.raw, 1);
    _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(&a.raw, -1);
    _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(&a.raw, 99);
    Expect(a.raw.count == 9 && a.raw.elements[1] == 20, "removeElementAt shifts and guards OOB");

    ScopedVector b(&err);
    _ZN6icu_689UVector326assignERKS0_R10UErrorCode_nid_postfix(&b.raw, &a.raw, &err);
    Expect(err == Success && _ZNK6icu_689UVector326equalsERKS0__nid_postfix(&a.raw, &b.raw) == 1, "assign and equals");
    Expect(_ZN6icu_689UVector32eqERKS0__nid_postfix(&a.raw, &b.raw), "eq operator matches");
    _ZN6icu_689UVector326assignERKS0_R10UErrorCode_nid_postfix(&b.raw, &b.raw, &err);
    Expect(_ZNK6icu_689UVector326equalsERKS0__nid_postfix(&a.raw, &b.raw) == 1, "self assign is no-op");

    ScopedVector sub(&err);
    _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(&sub.raw, 40, &err);
    _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(&sub.raw, 20, &err);
    _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(&sub.raw, 40, &err);
    _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(&sub.raw, 0, &err);
    Expect(sub.raw.count == 4 && sub.raw.elements[0] == 0 && sub.raw.elements[1] == 20 && sub.raw.elements[2] == 40 && sub.raw.elements[3] == 40, "sortedInsert order");
    Expect(_ZNK6icu_689UVector3211containsAllERKS0__nid_postfix(&a.raw, &sub.raw) == 1, "containsAll true");
    Expect(_ZNK6icu_689UVector3212containsNoneERKS0__nid_postfix(&a.raw, &sub.raw) == 0, "containsNone false");

    ScopedVector disjoint(&err);
    _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(&disjoint.raw, 1234, 0, &err);
    Expect(_ZNK6icu_689UVector3211containsAllERKS0__nid_postfix(&a.raw, &disjoint.raw) == 0, "containsAll false");
    Expect(_ZNK6icu_689UVector3212containsNoneERKS0__nid_postfix(&a.raw, &disjoint.raw) == 1, "containsNone true");

    Expect(_ZN6icu_689UVector329retainAllERKS0__nid_postfix(&b.raw, &sub.raw) == 1, "retainAll modified b");
    Expect(b.raw.count == 3 && b.raw.elements[0] == 0 && b.raw.elements[1] == 20 && b.raw.elements[2] == 40, "retainAll kept {0, 20, 40}");
    Expect(_ZN6icu_689UVector329removeAllERKS0__nid_postfix(&a.raw, &sub.raw) == 1, "removeAll modified a");
    Expect(a.raw.count == 6 && _ZNK6icu_689UVector3212containsNoneERKS0__nid_postfix(&a.raw, &sub.raw) == 1, "removeAll removed elements");

    _ZN6icu_689UVector327setSizeEi_nid_postfix(&a.raw, 12);
    Expect(a.raw.count == 12 && a.raw.elements[11] == 0, "setSize zero-extends");
    _ZN6icu_689UVector327setSizeEi_nid_postfix(&a.raw, -3);
    Expect(a.raw.count == 12, "negative setSize ignored");
    _ZN6icu_689UVector3217removeAllElementsEv_nid_postfix(&a.raw);
    Expect(a.raw.count == 0 && !_ZN6icu_689UVector32eqERKS0__nid_postfix(&a.raw, &b.raw), "removeAllElements");
}

void TestCapacityLimitsAndErrors() {
    std::int32_t err = Success;
    ScopedVector v(10, &err);
    for (int i = 0; i < 6; ++i) {
        _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(&v.raw, i + 1, v.raw.count, &err);
    }
    _ZN6icu_689UVector3214setMaxCapacityEi_nid_postfix(&v.raw, 4);
    Expect(v.raw.maxCapacity == 4 && v.raw.capacity == 4 && v.raw.count == 4, "setMaxCapacity shrinks and clamps count");

    std::int32_t ovf = Success;
    Expect(_ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(&v.raw, 5, &ovf) == 0 && ovf == BufferOverflowError, "expand past maxCapacity fails");

    std::int32_t neg = Success;
    Expect(_ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(&v.raw, -1, &neg) == 0 && neg == IllegalArgument, "negative expand fails");

    std::int32_t pre = IllegalArgument;
    Expect(_ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(&v.raw, 1, &pre) == 0 && pre == IllegalArgument, "pre-failed status short-circuits");

    _ZN6icu_689UVector3214setMaxCapacityEi_nid_postfix(&v.raw, -5);
    Expect(v.raw.maxCapacity == 0, "negative maxCapacity clears limit");
    Expect(_ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(&v.raw, 12, &err) == 1 && v.raw.capacity >= 12, "expand works after clearing limit");

    Expect(Throws([] { _ZN6icu_689UVector3217removeAllElementsEv_nid_postfix(nullptr); }), "null self throws");
}

} // namespace

int main() {
    std::int32_t err = Success;
    u_setMemoryFunctions_nid_postfix(nullptr, &HostAlloc, &HostRealloc, &HostFree, &err);
    Expect(err == Success, "setMemoryFunctions");

    TestUMemoryAndUObject();
    TestConstructorsAndRtti();
    TestMutationAndSetOperations();
    TestCapacityLimitsAndErrors();

    Expect(gLiveAllocations == 0, "no leaked allocations");
    return 0;
}
