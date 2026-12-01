#include "prx/libSceIcu/libSceIcu.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;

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

void TestForwardAndBaseCharacterIterator() {
    auto* fci = static_cast<Icu::ForwardCharacterIterator*>(uprv_malloc_nid_postfix(sizeof(Icu::ForwardCharacterIterator)));
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(fci);
    Icu::ForwardCharacterIterator fciCopy{};
    _ZN6icu_6824ForwardCharacterIteratorC2ERKS0__nid_postfix(&fciCopy, fci);
    _ZN6icu_6824ForwardCharacterIteratorD1Ev_nid_postfix(&fciCopy);
    _ZN6icu_6824ForwardCharacterIteratorD2Ev_nid_postfix(&fciCopy);
    _ZN6icu_6824ForwardCharacterIteratorD0Ev_nid_postfix(fci);

    Icu::CharacterIterator c0{};
    _ZN6icu_6817CharacterIteratorC2Ev_nid_postfix(&c0);
    Expect(c0.textLength == 0 && c0.pos == 0 && c0.begin == 0 && c0.end == 0, "CharacterIterator C2Ev");

    Icu::CharacterIterator c1{};
    _ZN6icu_6817CharacterIteratorC2Ei_nid_postfix(&c1, -5);
    Expect(c1.textLength == 0 && c1.end == 0, "CharacterIterator C2Ei negative clamps");

    Icu::CharacterIterator c2{};
    _ZN6icu_6817CharacterIteratorC2Eii_nid_postfix(&c2, 10, 99);
    Expect(c2.textLength == 10 && c2.pos == 10 && c2.end == 10, "CharacterIterator C2Eii clamps pos");

    Icu::CharacterIterator c3{};
    _ZN6icu_6817CharacterIteratorC2Eiiii_nid_postfix(&c3, 10, 2, 8, 5);
    Expect(c3.textLength == 10 && c3.begin == 2 && c3.end == 8 && c3.pos == 5, "CharacterIterator C2Eiiii");

    Icu::CharacterIterator cCopy{};
    _ZN6icu_6817CharacterIteratorC2ERKS0__nid_postfix(&cCopy, &c3);
    Expect(_ZN6icu_6817CharacterIteratoraSERKS0__nid_postfix(&c0, &cCopy) == &c0 && c0.begin == 2 && c0.end == 8, "CharacterIterator assign");

    _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(&c0);
    _ZN6icu_6817CharacterIteratorD2Ev_nid_postfix(&c1);
    _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(&c2);
    _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(&c3);
    _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(&cCopy);

    auto* heapBase = static_cast<Icu::CharacterIterator*>(uprv_malloc_nid_postfix(sizeof(Icu::CharacterIterator)));
    _ZN6icu_6817CharacterIteratorC2Ei_nid_postfix(heapBase, 4);
    _ZN6icu_6817CharacterIteratorD0Ev_nid_postfix(heapBase);
}

void TestUCharCharacterIteratorLifecycleAndIdentity() {
    Icu::UCharCharacterIterator def1{}, def2{};
    _ZN6icu_6822UCharCharacterIteratorC1Ev_nid_postfix(&def1);
    _ZN6icu_6822UCharCharacterIteratorC2Ev_nid_postfix(&def2);
    Expect(def1.text == nullptr && def2.text == nullptr && def1.textLength == 0, "default C1/C2");

    const char16_t* text = u"A\U0001F600B";
    Icu::UCharPointer ptr{text};

    Icu::UCharCharacterIterator itNul{};
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEi_nid_postfix(&itNul, &ptr, -1);
    Expect(itNul.textLength == 4 && itNul.begin == 0 && itNul.end == 4 && itNul.pos == 0, "C1 NUL-terminated");

    Icu::UCharCharacterIterator itLen2{};
    _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEi_nid_postfix(&itLen2, &ptr, 4);

    Icu::UCharCharacterIterator itPos1{}, itPos2{};
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEii_nid_postfix(&itPos1, &ptr, 4, 2);
    _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEii_nid_postfix(&itPos2, &ptr, 4, 2);
    Expect(itPos1.pos == 2 && itPos2.pos == 2, "C1/C2 with position");

    Icu::UCharCharacterIterator itRange1{}, itRange2{};
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEiiii_nid_postfix(&itRange1, &ptr, 4, 1, 3, 2);
    _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEiiii_nid_postfix(&itRange2, &ptr, 4, 1, 3, 2);
    Expect(itRange1.begin == 1 && itRange1.end == 3 && itRange1.pos == 2, "C1/C2 with range");

    Icu::UCharCharacterIterator copy1{}, copy2{};
    _ZN6icu_6822UCharCharacterIteratorC1ERKS0__nid_postfix(&copy1, &itNul);
    _ZN6icu_6822UCharCharacterIteratorC2ERKS0__nid_postfix(&copy2, &itNul);
    Expect(_ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
               &itNul, reinterpret_cast<const Icu::ForwardCharacterIterator*>(&copy1)),
        "eq equal copies");
    Expect(_ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
               &itNul, reinterpret_cast<const Icu::ForwardCharacterIterator*>(&itNul)),
        "eq self");
    Expect(!_ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
               &itNul, reinterpret_cast<const Icu::ForwardCharacterIterator*>(&itPos1)),
        "eq different pos");

    Icu::ForwardCharacterIterator otherType{};
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(&otherType);
    Expect(!_ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(&itNul, &otherType),
        "eq different dynamic class returns false");

    Expect(_ZNK6icu_6822UCharCharacterIterator8hashCodeEv_nid_postfix(&itNul) ==
           _ZNK6icu_6822UCharCharacterIterator8hashCodeEv_nid_postfix(&copy1),
        "hashCode matches for equal iterators");

    Expect(_ZN6icu_6822UCharCharacterIteratoraSERKS0__nid_postfix(&def1, &itRange1) == &def1 &&
           def1.begin == 1 && def1.end == 3,
        "UCharCharacterIterator assign");

    void* staticId = _ZN6icu_6822UCharCharacterIterator16getStaticClassIDEv_nid_postfix();
    Expect(staticId != nullptr && _ZNK6icu_6822UCharCharacterIterator17getDynamicClassIDEv_nid_postfix(&itNul) == staticId,
        "UCharCharacterIterator RTTI");

    Icu::UCharCharacterIterator* cloned = _ZNK6icu_6822UCharCharacterIterator5cloneEv_nid_postfix(&itNul);
    Expect(cloned != nullptr && _ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
                                    cloned, reinterpret_cast<const Icu::ForwardCharacterIterator*>(&itNul)),
        "clone equals source");
    uprv_deleteUObject_nid_postfix(cloned);

    auto* heapIt = static_cast<Icu::UCharCharacterIterator*>(uprv_malloc_nid_postfix(sizeof(Icu::UCharCharacterIterator)));
    _ZN6icu_6822UCharCharacterIteratorC1Ev_nid_postfix(heapIt);
    _ZN6icu_6822UCharCharacterIteratorD0Ev_nid_postfix(heapIt);

    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&def1);
    _ZN6icu_6822UCharCharacterIteratorD2Ev_nid_postfix(&def2);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itNul);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itLen2);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itPos1);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itPos2);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itRange1);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&itRange2);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&copy1);
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&copy2);
}

void TestCodeUnitAndCodePointIteration() {
    const char16_t* text = u"A\U0001F600B";
    Icu::UCharPointer ptr{text};
    Icu::UCharCharacterIterator it{};
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEi_nid_postfix(&it, &ptr, 4);

    Expect(_ZN6icu_6822UCharCharacterIterator5firstEv_nid_postfix(&it) == u'A' && it.pos == 0, "first");
    Expect(_ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix(&it) == u'A', "current");
    Expect(_ZN6icu_6822UCharCharacterIterator4nextEv_nid_postfix(&it) == 0xD83D && it.pos == 1, "next");
    Expect(_ZN6icu_6822UCharCharacterIterator11nextPostIncEv_nid_postfix(&it) == 0xD83D && it.pos == 2, "nextPostInc");
    Expect(_ZN6icu_6822UCharCharacterIterator7hasNextEv_nid_postfix(&it) == 1, "hasNext");
    Expect(_ZN6icu_6822UCharCharacterIterator4lastEv_nid_postfix(&it) == u'B' && it.pos == 3, "last");
    Expect(_ZN6icu_6822UCharCharacterIterator8previousEv_nid_postfix(&it) == 0xDE00 && it.pos == 2, "previous");
    Expect(_ZN6icu_6822UCharCharacterIterator11hasPreviousEv_nid_postfix(&it) == 1, "hasPrevious");
    Expect(_ZN6icu_6822UCharCharacterIterator8setIndexEi_nid_postfix(&it, 0) == u'A', "setIndex(0)");
    Expect(_ZN6icu_6822UCharCharacterIterator8setIndexEi_nid_postfix(&it, 99) == Icu::CharacterIteratorDone && it.pos == 4, "setIndex(OOB)");

    Expect(_ZN6icu_6822UCharCharacterIterator12firstPostIncEv_nid_postfix(&it) == u'A' && it.pos == 1, "UChar firstPostInc");
    Expect(_ZN6icu_6817CharacterIterator12firstPostIncEv_nid_postfix(reinterpret_cast<Icu::CharacterIterator*>(&it)) == u'A' && it.pos == 1,
        "CharacterIterator firstPostInc");

    Expect(_ZN6icu_6822UCharCharacterIterator7first32Ev_nid_postfix(&it) == 'A' && it.pos == 0, "first32");
    Expect(_ZN6icu_6822UCharCharacterIterator6next32Ev_nid_postfix(&it) == 0x1F600 && it.pos == 1, "next32 to surrogate");
    Expect(_ZNK6icu_6822UCharCharacterIterator9current32Ev_nid_postfix(&it) == 0x1F600, "current32 surrogate");
    Expect(_ZN6icu_6822UCharCharacterIterator13next32PostIncEv_nid_postfix(&it) == 0x1F600 && it.pos == 3, "next32PostInc skips pair");
    Expect(_ZN6icu_6822UCharCharacterIterator6last32Ev_nid_postfix(&it) == 'B' && it.pos == 3, "last32");
    Expect(_ZN6icu_6822UCharCharacterIterator10previous32Ev_nid_postfix(&it) == 0x1F600 && it.pos == 1, "previous32 reads pair");
    Expect(_ZN6icu_6822UCharCharacterIterator10setIndex32Ei_nid_postfix(&it, 2) == 0x1F600 && it.pos == 1, "setIndex32 snaps trail to lead");
    Expect(_ZN6icu_6822UCharCharacterIterator14first32PostIncEv_nid_postfix(&it) == 'A' && it.pos == 1, "UChar first32PostInc");
    Expect(_ZN6icu_6817CharacterIterator14first32PostIncEv_nid_postfix(reinterpret_cast<Icu::CharacterIterator*>(&it)) == 'A' && it.pos == 1,
        "CharacterIterator first32PostInc");

    Expect(_ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix(&it, 2, 0) == 2, "move Start");
    Expect(_ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix(&it, 1, 1) == 3, "move Current");
    Expect(_ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix(&it, -10, 2) == 0, "move End clamped");

    Expect(_ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix(&it, 2, 0) == 3, "move32 Start skips surrogate");
    Expect(_ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix(&it, -1, 1) == 1, "move32 Current back");
    Expect(_ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix(&it, -2, 2) == 1, "move32 End back 2");

    Icu::UCharPointer nextPtr{u"XYZ"};
    _ZN6icu_6822UCharCharacterIterator7setTextENS_14ConstChar16PtrEi_nid_postfix(&it, &nextPtr, 3);
    Expect(it.textLength == 3 && it.pos == 0 && _ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix(&it) == u'X', "setText updates text");

    Icu::UCharPointer nullPtr{nullptr};
    _ZN6icu_6822UCharCharacterIterator7setTextENS_14ConstChar16PtrEi_nid_postfix(&it, &nullPtr, 5);
    Expect(it.textLength == 0 && _ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix(&it) == Icu::CharacterIteratorDone, "setText null resets");

    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(&it);
    Expect(Throws([] { _ZN6icu_6822UCharCharacterIterator5firstEv_nid_postfix(nullptr); }), "null self throws");
}

} // namespace

int main() {
    std::int32_t err = Success;
    u_setMemoryFunctions_nid_postfix(nullptr, &HostAlloc, &HostRealloc, &HostFree, &err);
    Expect(err == Success, "setMemoryFunctions");

    TestForwardAndBaseCharacterIterator();
    TestUCharCharacterIteratorLifecycleAndIdentity();
    TestCodeUnitAndCodePointIteration();

    Expect(gLiveAllocations == 0, "no leaked allocations");
    return 0;
}
