#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"
#include "prx/libSceNKWebKit/src/PasteboardCustomDataAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfVector.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using NKWebKit::WebCoreAbi::PasteboardCustomData;
using NKWebKit::WebCoreAbi::PasteboardCustomDataEntry;
using NKWebKit::WebCoreAbi::PasteboardCustomDataPlatformData;
using NKWebKit::WebCoreAbi::SharedBuffer;
using NKWebKit::WtfAbi::Decoder;
using NKWebKit::WtfAbi::Encoder;
using NKWebKit::WtfAbi::SHA1;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::StringView;
using NKWebKit::WtfAbi::Vector;

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "PasteboardCustomData check failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

template <typename F>
void RequireGuestFault(F&& fn) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        caught = std::string(error.what()).find("called with an input the console module faults on") != std::string::npos;
    }
    Require(caught);
}

template <typename F>
void RequireNotImplemented(F&& fn) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        caught = std::string(error.what()).find(" not implemented") != std::string::npos;
    }
    Require(caught);
}

PasteboardCustomData DecodeCustomData(Decoder* dec) {
    alignas(PasteboardCustomData) unsigned char storage[sizeof(PasteboardCustomData)];
    std::memset(storage, 0xA5, sizeof(storage));
    auto* slot = reinterpret_cast<PasteboardCustomData*>(storage);
    PasteboardCustomData* returned =
        _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(slot, dec);
    Require(returned == slot);
    PasteboardCustomData result(std::move(*slot));
    slot->~PasteboardCustomData();
    return result;
}

String Make(const char* text) {
    return _ZN3WTF10StringImpl6createEPKhj(
        reinterpret_cast<const unsigned char*>(text),
        static_cast<unsigned>(std::strlen(text)));
}

String Make16(const char16_t* text, unsigned length) {
    return _ZN3WTF10StringImpl6createEPKDsj(text, length);
}

std::u16string Units(const String& string) {
    if (!string.impl) return u"<null>";
    const StringView view = NKWebKit::WtfAbi::ViewOf(string.impl);
    std::u16string result;
    result.reserve(view.length);
    for (unsigned i = 0; i < view.length; ++i) {
        result.push_back(NKWebKit::WtfAbi::CodeUnitAt(view, i));
    }
    return result;
}

SHA1 InitialSha1() {
    SHA1 sha1{};
    sha1.hash[0] = 0x67452301u;
    sha1.hash[1] = 0xefcdab89u;
    sha1.hash[2] = 0x98badcfeu;
    sha1.hash[3] = 0x10325476u;
    sha1.hash[4] = 0xc3d2e1f0u;
    return sha1;
}

void DestroyEntryManual(PasteboardCustomDataEntry& entry) {
    entry.~PasteboardCustomDataEntry();
}

void TestEntryDefaultCopyMoveAndAssign() {
    alignas(PasteboardCustomDataEntry) unsigned char storageA[sizeof(PasteboardCustomDataEntry)];
    alignas(PasteboardCustomDataEntry) unsigned char storageB[sizeof(PasteboardCustomDataEntry)];
    alignas(PasteboardCustomDataEntry) unsigned char storageC[sizeof(PasteboardCustomDataEntry)];
    auto* a = reinterpret_cast<PasteboardCustomDataEntry*>(storageA);
    auto* b = reinterpret_cast<PasteboardCustomDataEntry*>(storageB);
    auto* c = reinterpret_cast<PasteboardCustomDataEntry*>(storageC);

    std::memset(storageA, 0xAA, sizeof(storageA));
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(a);
    Require(a->type.impl == nullptr);
    Require(a->customData.impl == nullptr);
    Require(a->platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(a->platformData.string == nullptr);

    a->type = Make("text/plain");
    a->customData = Make("custom-value");
    String platStr = Make("platform-value");
    a->platformData.string = platStr.impl;
    platStr.impl = nullptr;
    a->platformData.index = PasteboardCustomDataPlatformData::kIndexString;

    const unsigned typeRefBefore = a->type.impl->refCount;
    const unsigned customRefBefore = a->customData.impl->refCount;
    const unsigned platRefBefore = a->platformData.string->refCount;

    _ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_(b, a);
    Require(b->type.impl == a->type.impl);
    Require(b->customData.impl == a->customData.impl);
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(b->platformData.string == a->platformData.string);
    Require(a->type.impl->refCount == typeRefBefore + 2u);
    Require(a->customData.impl->refCount == customRefBefore + 2u);
    Require(a->platformData.string->refCount == platRefBefore + 2u);

    _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(c, b);
    Require(b->type.impl == nullptr);
    Require(b->customData.impl == nullptr);
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexValueless);
    Require(c->type.impl == a->type.impl);
    Require(c->customData.impl == a->customData.impl);
    Require(c->platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(c->platformData.string == a->platformData.string);
    Require(a->type.impl->refCount == typeRefBefore + 2u);

    alignas(PasteboardCustomDataEntry) unsigned char storageValuelessCopy[sizeof(PasteboardCustomDataEntry)];
    auto* valuelessCopy = reinterpret_cast<PasteboardCustomDataEntry*>(storageValuelessCopy);
    _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(valuelessCopy, b);
    Require(valuelessCopy->platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(valuelessCopy->platformData.string == nullptr);

    auto& selfAssignRef = _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(c, c);
    Require(&selfAssignRef == c);
    Require(c->type.impl == a->type.impl);
    auto& selfMoveRef = _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(c, c);
    Require(&selfMoveRef == c);
    Require(c->type.impl == a->type.impl);

    auto& assignedRef = _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(b, a);
    Require(&assignedRef == b);
    Require(Units(b->type) == u"text/plain");
    Require(Units(b->customData) == u"custom-value");
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(a->type.impl->refCount == typeRefBefore + 4u);

    alignas(PasteboardCustomDataEntry) unsigned char storageD[sizeof(PasteboardCustomDataEntry)];
    auto* d = reinterpret_cast<PasteboardCustomDataEntry*>(storageD);
    _ZN7WebCore20PasteboardCustomData5EntryC2Ev(d);
    d->type = Make("old/type");
    d->customData = Make("old/custom");
    auto& moveAssignedRef = _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(d, b);
    Require(&moveAssignedRef == d);
    Require(Units(d->type) == u"text/plain");
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexValueless);

    alignas(PasteboardCustomDataEntry) unsigned char storageE[sizeof(PasteboardCustomDataEntry)];
    auto* e = reinterpret_cast<PasteboardCustomDataEntry*>(storageE);
    _ZN7WebCore20PasteboardCustomData5EntryC2EOS1_(e, d);
    Require(Units(e->type) == u"text/plain");
    Require(d->platformData.index == PasteboardCustomDataPlatformData::kIndexValueless);

    DestroyEntryManual(*e);
    DestroyEntryManual(*d);
    DestroyEntryManual(*valuelessCopy);
    DestroyEntryManual(*c);
    DestroyEntryManual(*b);
    DestroyEntryManual(*a);
}

void TestEntrySharedBufferRefCounting() {
    SharedBuffer sharedBuf{2u};
    alignas(PasteboardCustomDataEntry) unsigned char storageA[sizeof(PasteboardCustomDataEntry)];
    alignas(PasteboardCustomDataEntry) unsigned char storageB[sizeof(PasteboardCustomDataEntry)];
    auto* a = reinterpret_cast<PasteboardCustomDataEntry*>(storageA);
    auto* b = reinterpret_cast<PasteboardCustomDataEntry*>(storageB);

    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(a);
    a->type = Make("image/png");
    a->platformData.buffer = &sharedBuf;
    a->platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;

    _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(b, a);
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer);
    Require(b->platformData.buffer == &sharedBuf);
    Require(sharedBuf.refCount == 3u);

    alignas(PasteboardCustomDataEntry) unsigned char storageEmpty[sizeof(PasteboardCustomDataEntry)];
    auto* empty = reinterpret_cast<PasteboardCustomDataEntry*>(storageEmpty);
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(empty);
    _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(b, empty);
    Require(sharedBuf.refCount == 2u);
    Require(b->platformData.index == PasteboardCustomDataPlatformData::kIndexString);

    sharedBuf.refCount = 1u;
    RequireNotImplemented([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(a, empty); });
    Require(sharedBuf.refCount == 1u);

    SharedBuffer zeroBuf{0u};
    alignas(PasteboardCustomDataEntry) unsigned char storageZero[sizeof(PasteboardCustomDataEntry)];
    alignas(PasteboardCustomDataEntry) unsigned char storageDest[sizeof(PasteboardCustomDataEntry)];
    auto* zeroEntry = reinterpret_cast<PasteboardCustomDataEntry*>(storageZero);
    auto* destEntry = reinterpret_cast<PasteboardCustomDataEntry*>(storageDest);
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(zeroEntry);
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(destEntry);
    zeroEntry->platformData.buffer = &zeroBuf;
    zeroEntry->platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;

    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(destEntry, zeroEntry); });
    Require(zeroEntry->platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer);
    Require(zeroEntry->platformData.buffer == &zeroBuf);
    Require(destEntry->platformData.index == PasteboardCustomDataPlatformData::kIndexString);

    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(destEntry, zeroEntry); });
    Require(zeroEntry->platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer);
    Require(zeroEntry->platformData.buffer == &zeroBuf);
    Require(destEntry->platformData.index == PasteboardCustomDataPlatformData::kIndexString);

    zeroEntry->platformData.buffer = nullptr;
    zeroEntry->platformData.index = PasteboardCustomDataPlatformData::kIndexString;

    sharedBuf.refCount = 2u;
    _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(destEntry, a);
    Require(sharedBuf.refCount == 2u);
    Require(destEntry->platformData.buffer == &sharedBuf);
    Require(a->platformData.index == PasteboardCustomDataPlatformData::kIndexValueless);

    _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(a, destEntry);
    Require(sharedBuf.refCount == 2u);
    Require(a->platformData.buffer == &sharedBuf);
    Require(destEntry->platformData.index == PasteboardCustomDataPlatformData::kIndexValueless);

    DestroyEntryManual(*zeroEntry);
    DestroyEntryManual(*destEntry);
    DestroyEntryManual(*empty);
    DestroyEntryManual(*b);
    DestroyEntryManual(*a);
    Require(sharedBuf.refCount == 1u);
}

void TestPasteboardCustomDataLifecycle() {
    alignas(PasteboardCustomData) unsigned char storageDefault[sizeof(PasteboardCustomData)];
    auto* def = reinterpret_cast<PasteboardCustomData*>(storageDefault);
    std::memset(storageDefault, 0xCC, sizeof(storageDefault));
    _ZN7WebCore20PasteboardCustomDataC1Ev(def);
    Require(def->origin.impl == nullptr);
    Require(def->data.buffer == nullptr);
    Require(def->data.size == 0u);
    Require(def->data.capacity == 0u);
    _ZN7WebCore20PasteboardCustomDataD1Ev(def);

    alignas(PasteboardCustomData) unsigned char storageDef2[sizeof(PasteboardCustomData)];
    auto* def2 = reinterpret_cast<PasteboardCustomData*>(storageDef2);
    _ZN7WebCore20PasteboardCustomDataC2Ev(def2);
    _ZN7WebCore20PasteboardCustomDataD2Ev(def2);

    String origin = Make("https://example.com");
    Vector<PasteboardCustomDataEntry> entries(2u);
    new (&entries.buffer[0]) PasteboardCustomDataEntry();
    entries.buffer[0].type = Make("text/plain");
    entries.buffer[0].customData = Make("hello");
    new (&entries.buffer[1]) PasteboardCustomDataEntry();
    const char16_t wideVal[] = {0x65E5, 0x672C, 0x8A9E};
    entries.buffer[1].type = Make("text/html");
    entries.buffer[1].customData = Make16(wideVal, 3u);
    entries.size = 2u;

    alignas(PasteboardCustomData) unsigned char storageA[sizeof(PasteboardCustomData)];
    auto* a = reinterpret_cast<PasteboardCustomData*>(storageA);
    _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
        a, &origin, &entries);
    Require(origin.impl == nullptr);
    Require(entries.buffer == nullptr);
    Require(entries.size == 0u);
    Require(Units(a->origin) == u"https://example.com");
    Require(a->data.size == 2u);
    Require(Units(a->data[0].type) == u"text/plain");
    Require(Units(a->data[0].customData) == u"hello");
    Require(Units(a->data[1].type) == u"text/html");
    Require(Units(a->data[1].customData) == std::u16string(wideVal, 3u));

    alignas(PasteboardCustomData) unsigned char storageCopy[sizeof(PasteboardCustomData)];
    auto* copy = reinterpret_cast<PasteboardCustomData*>(storageCopy);
    _ZN7WebCore20PasteboardCustomDataC1ERKS0_(copy, a);
    Require(Units(copy->origin) == u"https://example.com");
    Require(copy->data.size == 2u);
    Require(copy->data.buffer != a->data.buffer);
    Require(Units(copy->data[0].customData) == u"hello");
    Require(Units(copy->data[1].customData) == std::u16string(wideVal, 3u));

    alignas(PasteboardCustomData) unsigned char storageCopy2[sizeof(PasteboardCustomData)];
    auto* copy2 = reinterpret_cast<PasteboardCustomData*>(storageCopy2);
    _ZN7WebCore20PasteboardCustomDataC2ERKS0_(copy2, copy);
    Require(copy2->data.size == 2u);

    alignas(PasteboardCustomData) unsigned char storageMove[sizeof(PasteboardCustomData)];
    auto* moved = reinterpret_cast<PasteboardCustomData*>(storageMove);
    _ZN7WebCore20PasteboardCustomDataC1EOS0_(moved, copy);
    Require(copy->origin.impl == nullptr);
    Require(copy->data.buffer == nullptr);
    Require(copy->data.size == 0u);
    Require(Units(moved->origin) == u"https://example.com");
    Require(moved->data.size == 2u);

    alignas(PasteboardCustomData) unsigned char storageMove2[sizeof(PasteboardCustomData)];
    auto* moved2 = reinterpret_cast<PasteboardCustomData*>(storageMove2);
    _ZN7WebCore20PasteboardCustomDataC2EOS0_(moved2, moved);
    Require(moved->data.size == 0u);
    Require(moved2->data.size == 2u);

    auto& selfAssign = _ZN7WebCore20PasteboardCustomDataaSERKS0_(moved2, moved2);
    Require(&selfAssign == moved2);
    Require(moved2->data.size == 2u);

    String origin2 = Make("https://other.invalid");
    Vector<PasteboardCustomDataEntry> entries2(1u);
    new (&entries2.buffer[0]) PasteboardCustomDataEntry();
    entries2.buffer[0].type = Make("application/custom");
    entries2.buffer[0].customData = Make("payload");
    entries2.size = 1u;

    alignas(PasteboardCustomData) unsigned char storageParts2[sizeof(PasteboardCustomData)];
    auto* parts2 = reinterpret_cast<PasteboardCustomData*>(storageParts2);
    _ZN7WebCore20PasteboardCustomDataC2EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
        parts2, &origin2, &entries2);
    Require(Units(parts2->origin) == u"https://other.invalid");

    auto& assignRef = _ZN7WebCore20PasteboardCustomDataaSERKS0_(moved2, parts2);
    Require(&assignRef == moved2);
    Require(Units(moved2->origin) == u"https://other.invalid");
    Require(moved2->data.size == 1u);
    Require(Units(moved2->data[0].type) == u"application/custom");
    Require(Units(moved2->data[0].customData) == u"payload");

    String emptyCapOrigin = Make("https://empty-cap.example");
    Vector<PasteboardCustomDataEntry> emptyWithCap(3u);
    emptyWithCap.size = 0u;
    alignas(PasteboardCustomData) unsigned char storageEmptyCap[sizeof(PasteboardCustomData)];
    alignas(PasteboardCustomData) unsigned char storageEmptyCapCopy[sizeof(PasteboardCustomData)];
    auto* emptyCap = reinterpret_cast<PasteboardCustomData*>(storageEmptyCap);
    auto* emptyCapCopy = reinterpret_cast<PasteboardCustomData*>(storageEmptyCapCopy);
    _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
        emptyCap, &emptyCapOrigin, &emptyWithCap);
    Require(emptyCap->data.buffer != nullptr);
    Require(emptyCap->data.capacity == 3u);
    Require(emptyCap->data.size == 0u);
    _ZN7WebCore20PasteboardCustomDataC1ERKS0_(emptyCapCopy, emptyCap);
    Require(emptyCapCopy->data.size == 0u);
    Require(Units(emptyCapCopy->origin) == u"https://empty-cap.example");

    _ZN7WebCore20PasteboardCustomDataD1Ev(emptyCapCopy);
    _ZN7WebCore20PasteboardCustomDataD1Ev(emptyCap);
    _ZN7WebCore20PasteboardCustomDataD1Ev(parts2);
    _ZN7WebCore20PasteboardCustomDataD2Ev(moved2);
    _ZN7WebCore20PasteboardCustomDataD1Ev(moved);
    _ZN7WebCore20PasteboardCustomDataD2Ev(copy2);
    _ZN7WebCore20PasteboardCustomDataD1Ev(copy);
    _ZN7WebCore20PasteboardCustomDataD1Ev(a);
}

void TestRefCountAndOwnershipHardening() {
    {
        String s = Make("dup-release");
        StringImpl* rawImpl = s.impl;
        Require(rawImpl->refCount == 2u);
        s.impl = nullptr;

        alignas(PasteboardCustomDataEntry) unsigned char storageTarget[sizeof(PasteboardCustomDataEntry)];
        alignas(PasteboardCustomDataEntry) unsigned char storageEmpty[sizeof(PasteboardCustomDataEntry)];
        auto* target = reinterpret_cast<PasteboardCustomDataEntry*>(storageTarget);
        auto* empty = reinterpret_cast<PasteboardCustomDataEntry*>(storageEmpty);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(target);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(empty);
        target->type.impl = rawImpl;
        target->customData.impl = rawImpl;

        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(target, empty); });
        Require(target->type.impl == rawImpl);
        Require(target->customData.impl == rawImpl);
        Require(rawImpl->refCount == 2u);

        rawImpl->refCount = 4u;
        _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(target, empty);
        Require(target->type.impl == nullptr);
        Require(target->customData.impl == nullptr);

        DestroyEntryManual(*empty);
        DestroyEntryManual(*target);
    }

    {
        String s = Make("wrap-retain");
        StringImpl* rawImpl = s.impl;
        const unsigned savedRef = rawImpl->refCount;
        rawImpl->refCount = std::numeric_limits<unsigned>::max() - 1u;

        alignas(PasteboardCustomDataEntry) unsigned char storageSrc[sizeof(PasteboardCustomDataEntry)];
        alignas(PasteboardCustomDataEntry) unsigned char storageDst[sizeof(PasteboardCustomDataEntry)];
        auto* src = reinterpret_cast<PasteboardCustomDataEntry*>(storageSrc);
        auto* dst = reinterpret_cast<PasteboardCustomDataEntry*>(storageDst);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(src);
        src->type.impl = rawImpl;
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(dst, src); });
        Require(rawImpl->refCount == std::numeric_limits<unsigned>::max() - 1u);

        rawImpl->refCount = std::numeric_limits<unsigned>::max() - 3u;
        src->customData.impl = rawImpl;
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(dst, src); });
        Require(rawImpl->refCount == std::numeric_limits<unsigned>::max() - 3u);

        src->type.impl = nullptr;
        src->customData.impl = nullptr;
        rawImpl->refCount = savedRef;
        DestroyEntryManual(*src);
    }

    {
        StringImpl stackImpl{2u, 0u, nullptr, 4u};
        alignas(PasteboardCustomDataEntry) unsigned char storageTarget[sizeof(PasteboardCustomDataEntry)];
        alignas(PasteboardCustomDataEntry) unsigned char storageEmpty[sizeof(PasteboardCustomDataEntry)];
        auto* target = reinterpret_cast<PasteboardCustomDataEntry*>(storageTarget);
        auto* empty = reinterpret_cast<PasteboardCustomDataEntry*>(storageEmpty);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(target);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(empty);
        target->type.impl = &stackImpl;
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(target, empty); });
        Require(target->type.impl == &stackImpl);
        target->type.impl = nullptr;
        DestroyEntryManual(*empty);
        DestroyEntryManual(*target);
    }

    {
        unsigned char stackChars[8]{'a', 'b', 'c', 0};
        auto* ownedImpl = static_cast<StringImpl*>(_ZN3WTF10fastMallocEm(sizeof(StringImpl)));
        ownedImpl->refCount = 2u;
        ownedImpl->length = 3u;
        ownedImpl->data = stackChars;
        ownedImpl->hashAndFlags = 5u;

        alignas(PasteboardCustomDataEntry) unsigned char storageTarget[sizeof(PasteboardCustomDataEntry)];
        alignas(PasteboardCustomDataEntry) unsigned char storageEmpty[sizeof(PasteboardCustomDataEntry)];
        auto* target = reinterpret_cast<PasteboardCustomDataEntry*>(storageTarget);
        auto* empty = reinterpret_cast<PasteboardCustomDataEntry*>(storageEmpty);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(target);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(empty);
        target->type.impl = ownedImpl;
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(target, empty); });
        Require(target->type.impl == ownedImpl);
        target->type.impl = nullptr;
        _ZN3WTF8fastFreeEPv(ownedImpl);
        DestroyEntryManual(*empty);
        DestroyEntryManual(*target);
    }

    {
        alignas(PasteboardCustomDataEntry) unsigned char stackEntries[sizeof(PasteboardCustomDataEntry) * 2u]{};
        alignas(PasteboardCustomData) unsigned char storageBad[sizeof(PasteboardCustomData)];
        alignas(PasteboardCustomData) unsigned char storageOut[sizeof(PasteboardCustomData)];
        auto* bad = reinterpret_cast<PasteboardCustomData*>(storageBad);
        auto* out = reinterpret_cast<PasteboardCustomData*>(storageOut);
        _ZN7WebCore20PasteboardCustomDataC1Ev(bad);
        _ZN7WebCore20PasteboardCustomDataC1Ev(out);
        bad->data.buffer = reinterpret_cast<PasteboardCustomDataEntry*>(stackEntries);
        bad->data.capacity = 2u;
        bad->data.size = 0u;

        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataD1Ev(bad); });
        Require(bad->data.buffer == reinterpret_cast<PasteboardCustomDataEntry*>(stackEntries));
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(bad, out); });
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(out, bad); });
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(out, bad); });

        String badOrigin;
        Vector<PasteboardCustomDataEntry> badVec;
        badVec.buffer = nullptr;
        badVec.capacity = 4u;
        badVec.size = 0u;
        RequireGuestFault([&] {
            _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
                out, &badOrigin, &badVec);
        });
        badVec.buffer = reinterpret_cast<PasteboardCustomDataEntry*>(stackEntries);
        badVec.capacity = 1u;
        badVec.size = 2u;
        RequireGuestFault([&] {
            _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
                out, &badOrigin, &badVec);
        });
        badVec.buffer = nullptr;
        badVec.capacity = 0u;
        badVec.size = 0u;

        bad->data.buffer = nullptr;
        bad->data.capacity = 0u;
        bad->data.size = 0u;
        _ZN7WebCore20PasteboardCustomDataD1Ev(out);
        _ZN7WebCore20PasteboardCustomDataD1Ev(bad);
    }

    {
        String badEntryOrigin = Make("https://bad-entry.example");
        Vector<PasteboardCustomDataEntry> badEntryVec(1u);
        new (&badEntryVec.buffer[0]) PasteboardCustomDataEntry();
        badEntryVec.buffer[0].platformData.index = 99;
        badEntryVec.size = 1u;

        alignas(PasteboardCustomData) unsigned char storageDst[sizeof(PasteboardCustomData)];
        auto* dst = reinterpret_cast<PasteboardCustomData*>(storageDst);
        _ZN7WebCore20PasteboardCustomDataC1Ev(dst);
        RequireGuestFault([&] {
            _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
                dst, &badEntryOrigin, &badEntryVec);
        });
        Require(badEntryOrigin.impl != nullptr);
        Require(badEntryVec.size == 1u);

        alignas(PasteboardCustomData) unsigned char storageBadMove[sizeof(PasteboardCustomData)];
        auto* badMove = reinterpret_cast<PasteboardCustomData*>(storageBadMove);
        _ZN7WebCore20PasteboardCustomDataC1Ev(badMove);
        badMove->data.buffer = badEntryVec.buffer;
        badMove->data.capacity = badEntryVec.capacity;
        badMove->data.size = badEntryVec.size;
        badEntryVec.buffer = nullptr;
        badEntryVec.capacity = 0u;
        badEntryVec.size = 0u;

        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(dst, badMove); });
        Require(badMove->data.size == 1u);

        badMove->data.buffer[0].platformData.index = PasteboardCustomDataPlatformData::kIndexString;
        _ZN7WebCore20PasteboardCustomDataD1Ev(badMove);
        _ZN7WebCore20PasteboardCustomDataD1Ev(dst);
    }
}

#if defined(__linux__)
std::uintptr_t gHookTargetPage = 0;
std::size_t gHookPageSize = 0;
unsigned gHookCalls = 0;
unsigned gHookTriggerCall = 0;

void FailHostWriteOnCall(std::uintptr_t address, std::size_t) {
    if (gHookTargetPage == 0 || gHookPageSize == 0) return;
    if (address < gHookTargetPage || address >= gHookTargetPage + gHookPageSize) return;
    ++gHookCalls;
    if (gHookCalls == gHookTriggerCall) {
        Require(::mprotect(reinterpret_cast<void*>(gHookTargetPage), gHookPageSize, PROT_READ) == 0);
    }
}

void TestFailedMovePreservesSingleOwner() {
    const std::size_t pageSize = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* pageA = ::mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void* pageB = ::mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(pageA != MAP_FAILED && pageB != MAP_FAILED);

    auto* src = static_cast<PasteboardCustomDataEntry*>(pageA);
    auto* dst = static_cast<PasteboardCustomDataEntry*>(pageB);
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(src);
    _ZN7WebCore20PasteboardCustomData5EntryC1Ev(dst);
    src->type = Make("move/src");
    dst->type = Make("move/dst");
    StringImpl* const srcImpl = src->type.impl;
    StringImpl* const dstImpl = dst->type.impl;

    gHookTargetPage = reinterpret_cast<std::uintptr_t>(pageA);
    gHookPageSize = pageSize;
    gHookCalls = 0;
    gHookTriggerCall = 2u;
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(dst, src); });
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(::mprotect(pageA, pageSize, PROT_READ | PROT_WRITE) == 0);
    Require(src->type.impl == srcImpl);
    Require(dst->type.impl == dstImpl);
    Require(srcImpl->refCount == 2u);
    Require(dstImpl->refCount == 2u);

    gHookTargetPage = reinterpret_cast<std::uintptr_t>(pageB);
    gHookPageSize = pageSize;
    gHookCalls = 0;
    gHookTriggerCall = 2u;
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(dst, src); });
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(::mprotect(pageB, pageSize, PROT_READ | PROT_WRITE) == 0);
    Require(src->type.impl == srcImpl);
    Require(dst->type.impl == dstImpl);
    Require(srcImpl->refCount == 2u);
    Require(dstImpl->refCount == 2u);

    DestroyEntryManual(*dst);
    DestroyEntryManual(*src);
    Require(::munmap(pageB, pageSize) == 0);
    Require(::munmap(pageA, pageSize) == 0);
    gHookTargetPage = 0;
    gHookPageSize = 0;
}

void TestLateSharedBufferReleaseFaultPreservesOwnership() {
    const std::size_t pageSize = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* bufPage = ::mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(bufPage != MAP_FAILED);
    auto* sharedBuf = static_cast<SharedBuffer*>(bufPage);
    sharedBuf->refCount = 2u;

    {
        alignas(PasteboardCustomDataEntry) unsigned char storageTarget[sizeof(PasteboardCustomDataEntry)];
        alignas(PasteboardCustomDataEntry) unsigned char storageSrc[sizeof(PasteboardCustomDataEntry)];
        auto* target = reinterpret_cast<PasteboardCustomDataEntry*>(storageTarget);
        auto* src = reinterpret_cast<PasteboardCustomDataEntry*>(storageSrc);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(target);
        _ZN7WebCore20PasteboardCustomData5EntryC1Ev(src);
        target->type = Make("target/entry");
        target->platformData.buffer = sharedBuf;
        target->platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;
        src->type = Make("source/entry");
        StringImpl* const targetTypeImpl = target->type.impl;
        StringImpl* const srcTypeImpl = src->type.impl;

        gHookTargetPage = reinterpret_cast<std::uintptr_t>(bufPage);
        gHookPageSize = pageSize;
        gHookCalls = 0;
        gHookTriggerCall = 2u;
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(target, src); });
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
        Require(::mprotect(bufPage, pageSize, PROT_READ | PROT_WRITE) == 0);
        Require(target->type.impl == targetTypeImpl);
        Require(target->platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer);
        Require(target->platformData.buffer == sharedBuf);
        Require(sharedBuf->refCount == 2u);
        Require(targetTypeImpl->refCount == 2u);
        Require(srcTypeImpl->refCount == 2u);

        gHookCalls = 0;
        gHookTriggerCall = 2u;
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(target, src); });
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
        Require(::mprotect(bufPage, pageSize, PROT_READ | PROT_WRITE) == 0);
        Require(target->type.impl == targetTypeImpl);
        Require(target->platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer);
        Require(target->platformData.buffer == sharedBuf);
        Require(src->type.impl == srcTypeImpl);
        Require(sharedBuf->refCount == 2u);
        Require(targetTypeImpl->refCount == 2u);
        Require(srcTypeImpl->refCount == 2u);

        DestroyEntryManual(*src);
        DestroyEntryManual(*target);
        Require(sharedBuf->refCount == 1u);
    }

    sharedBuf->refCount = 2u;
    {
        String origin = Make("https://container-target.example");
        Vector<PasteboardCustomDataEntry> entries(1u);
        new (&entries.buffer[0]) PasteboardCustomDataEntry();
        entries.buffer[0].type = Make("image/png");
        entries.buffer[0].platformData.buffer = sharedBuf;
        entries.buffer[0].platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;
        entries.size = 1u;

        alignas(PasteboardCustomData) unsigned char storageTarget[sizeof(PasteboardCustomData)];
        alignas(PasteboardCustomData) unsigned char storageSrc[sizeof(PasteboardCustomData)];
        auto* target = reinterpret_cast<PasteboardCustomData*>(storageTarget);
        auto* src = reinterpret_cast<PasteboardCustomData*>(storageSrc);
        _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
            target, &origin, &entries);
        _ZN7WebCore20PasteboardCustomDataC1Ev(src);
        src->origin = Make("https://container-src.example");

        StringImpl* const targetOriginImpl = target->origin.impl;
        PasteboardCustomDataEntry* const targetBuf = target->data.buffer;
        StringImpl* const srcOriginImpl = src->origin.impl;

        gHookTargetPage = reinterpret_cast<std::uintptr_t>(bufPage);
        gHookPageSize = pageSize;
        gHookCalls = 0;
        gHookTriggerCall = 2u;
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(target, src); });
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
        Require(::mprotect(bufPage, pageSize, PROT_READ | PROT_WRITE) == 0);
        Require(target->origin.impl == targetOriginImpl);
        Require(target->data.buffer == targetBuf);
        Require(target->data.size == 1u);
        Require(sharedBuf->refCount == 2u);
        Require(srcOriginImpl->refCount == 2u);

        gHookCalls = 0;
        gHookTriggerCall = 2u;
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(FailHostWriteOnCall);
        RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataD1Ev(target); });
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
        Require(::mprotect(bufPage, pageSize, PROT_READ | PROT_WRITE) == 0);
        Require(target->origin.impl == targetOriginImpl);
        Require(target->data.buffer == targetBuf);
        Require(target->data.size == 1u);
        Require(sharedBuf->refCount == 2u);

        _ZN7WebCore20PasteboardCustomDataD1Ev(target);
        Require(sharedBuf->refCount == 1u);
        _ZN7WebCore20PasteboardCustomDataD1Ev(src);
    }

    Require(::munmap(bufPage, pageSize) == 0);
    gHookTargetPage = 0;
    gHookPageSize = 0;
}
#endif

void TestFromPersistenceDecoderRoundTrip() {
    Encoder enc;
    _ZN3WTF11Persistence7EncoderC1Ev(&enc);
    _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
    String origin = Make("https://origin.example");
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, origin);

    _ZN3WTF11Persistence7EncoderlsEm(&enc, 2ull);
    String k1 = Make("text/plain");
    String v1 = Make("plain-custom");
    const char16_t wide[] = {0x3042, 0x3044, 0x3046};
    String k2 = Make("text/html");
    String v2 = Make16(wide, 3u);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k1);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, v1);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k2);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, v2);

    _ZN3WTF11Persistence7EncoderlsEm(&enc, 4ull);
    String tMissing = Make("application/absent");
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k1);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k2);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, tMissing);
    _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k1);

    _ZN3WTF11Persistence7Encoder14encodeChecksumEv(&enc);

    Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
    PasteboardCustomData decoded = DecodeCustomData(&dec);

    Require(_ZN3WTF11Persistence7Decoder14verifyChecksumEv(&dec));
    Require(Units(decoded.origin) == u"https://origin.example");
    Require(decoded.data.size == 3u);
    Require(Units(decoded.data[0].type) == u"text/html");
    Require(Units(decoded.data[0].customData) == std::u16string(wide, 3u));
    Require(decoded.data[0].platformData.index == PasteboardCustomDataPlatformData::kIndexString);
    Require(decoded.data[0].platformData.string == nullptr);

    Require(Units(decoded.data[1].type) == u"application/absent");
    Require(decoded.data[1].customData.impl == nullptr);

    Require(Units(decoded.data[2].type) == u"text/plain");
    Require(Units(decoded.data[2].customData) == u"plain-custom");

    _ZN3WTF11Persistence7EncoderD1Ev(&enc);

    {
        Encoder largeEnc;
        _ZN3WTF11Persistence7EncoderC1Ev(&largeEnc);
        _ZN3WTF11Persistence7EncoderlsEj(&largeEnc, 1u);
        String largeOrigin = Make("https://scale.example");
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(largeEnc, largeOrigin);
        constexpr std::uint64_t kCount = 2000ull;
        _ZN3WTF11Persistence7EncoderlsEm(&largeEnc, kCount);
        for (std::uint64_t i = 0; i < kCount; ++i) {
            const std::string keyStr = "type/" + std::to_string(i);
            const std::string valStr = "val/" + std::to_string(i);
            String k = Make(keyStr.c_str());
            String v = Make(valStr.c_str());
            _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(largeEnc, k);
            _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(largeEnc, v);
        }
        _ZN3WTF11Persistence7EncoderlsEm(&largeEnc, kCount);
        for (std::uint64_t i = 0; i < kCount; ++i) {
            const std::string keyStr = "type/" + std::to_string(i);
            String k = Make(keyStr.c_str());
            _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(largeEnc, k);
        }
        Decoder largeDec{largeEnc.buffer, largeEnc.size, largeEnc.buffer, InitialSha1()};
        PasteboardCustomData largeRes = DecodeCustomData(&largeDec);
        Require(largeRes.data.size == kCount);
        Require(Units(largeRes.data[0].type) == u"type/0");
        Require(Units(largeRes.data[kCount - 1u].customData) == u"val/1999");
        _ZN3WTF11Persistence7EncoderD1Ev(&largeEnc);
    }
}

void TestFromPersistenceDecoderErrorCases() {
    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 2u);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
        String origin = Make("https://dup.example");
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, origin);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 2ull);
        String k = Make("dup");
        String v = Make("v");
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k);
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, v);
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, k);
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, v);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0ull);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
        String nonNullOrigin = Make("https://oversized-map.example");
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, nonNullOrigin);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0x100000000ull);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0ull);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
        String nonNullOrigin = Make("https://oversized-ordered.example");
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, nonNullOrigin);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0ull);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0x100000000ull);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        const std::uint8_t tiny[2] = {1, 0};
        Decoder dec{tiny, sizeof(tiny), tiny, InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 2u);
        Decoder badCursorDec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        badCursorDec.sha1.cursor = 64u;
        PasteboardCustomData slot;
        RequireGuestFault([&] {
            (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(
                &slot, &badCursorDec);
        });
        Require(badCursorDec.bufferPosition == enc.buffer);

        Decoder boundaryCursorDec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        boundaryCursorDec.sha1.cursor = 63u;
        PasteboardCustomData boundaryRes = DecodeCustomData(&boundaryCursorDec);
        Require(boundaryRes.origin.impl == nullptr);
        Require(boundaryCursorDec.bufferPosition == enc.buffer + sizeof(std::uint32_t));
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        constexpr std::size_t kPayloadBytes = 64u * 1024u * 1024u;
        std::vector<std::uint8_t> raw;
        auto appendU32 = [&](std::uint32_t v) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
            raw.insert(raw.end(), p, p + sizeof(v));
        };
        auto appendU64 = [&](std::uint64_t v) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
            raw.insert(raw.end(), p, p + sizeof(v));
        };
        auto appendAscii = [&](const char* s) {
            const std::uint32_t len = static_cast<std::uint32_t>(std::strlen(s));
            appendU32(len);
            raw.push_back(1u);
            raw.insert(raw.end(), reinterpret_cast<const std::uint8_t*>(s), reinterpret_cast<const std::uint8_t*>(s) + len);
        };
        appendU32(1u);
        appendAscii("https://byte-cap.example");
        appendU64(1ull);
        appendAscii("big");
        appendU32(static_cast<std::uint32_t>(kPayloadBytes));
        raw.push_back(1u);
        const std::size_t stopOffset = raw.size();
        raw.resize(stopOffset + kPayloadBytes + 16u, 0u);

        Decoder dec{raw.data(), raw.size(), raw.data(), InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        Require(dec.bufferPosition == raw.data() + stopOffset);
    }

    {
        std::vector<std::uint8_t> raw;
        auto appendU32 = [&](std::uint32_t v) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
            raw.insert(raw.end(), p, p + sizeof(v));
        };
        auto appendU64 = [&](std::uint64_t v) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
            raw.insert(raw.end(), p, p + sizeof(v));
        };
        const char* originStr = "https://count-cap.example";
        appendU32(1u);
        appendU32(static_cast<std::uint32_t>(std::strlen(originStr)));
        raw.push_back(1u);
        raw.insert(
            raw.end(),
            reinterpret_cast<const std::uint8_t*>(originStr),
            reinterpret_cast<const std::uint8_t*>(originStr) + std::strlen(originStr));
        appendU64(65537ull);
        const std::size_t stopOffset = raw.size();
        raw.resize(stopOffset + 65537u * 8u + 16u, 0u);

        Decoder dec{raw.data(), raw.size(), raw.data(), InitialSha1()};
        PasteboardCustomData res = DecodeCustomData(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        Require(dec.bufferPosition == raw.data() + stopOffset);
    }
}

void TestGuestPointerSafetyAndUnimplementedSharedBufferPaths() {
    PasteboardCustomDataEntry entry;
    PasteboardCustomData data;
    String origin;
    Vector<PasteboardCustomDataEntry> vec;
    Decoder dec{nullptr, 0u, nullptr, InitialSha1()};

    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC2Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(&entry, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(&entry, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC2EOS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(&entry, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(nullptr, &entry); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(&entry, nullptr); });

    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC2Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(nullptr, &data); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(&data, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC2ERKS0_(nullptr, &data); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(nullptr, &data); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(&data, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC2EOS0_(nullptr, &data); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(nullptr, &origin, &vec); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&data, nullptr, &vec); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&data, &origin, nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataD1Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataD2Ev(nullptr); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(nullptr, &data); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(&data, nullptr); });
    RequireGuestFault([&] { (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&data, nullptr); });
    RequireGuestFault([&] { (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(nullptr, &dec); });

    RequireNotImplemented([] { (void)_ZN7WebCore20PasteboardCustomData16fromSharedBufferERKNS_12SharedBufferE(); });
    RequireNotImplemented([] { (void)_ZNK7WebCore20PasteboardCustomData18createSharedBufferEv(); });

#if defined(__linux__)
    const std::size_t pageSize = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* roPage = ::mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roPage != MAP_FAILED);
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1Ev(static_cast<PasteboardCustomData*>(roPage)); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1Ev(static_cast<PasteboardCustomDataEntry*>(roPage)); });
    RequireGuestFault([&] { (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&data, static_cast<Decoder*>(roPage)); });

    Encoder enc;
    _ZN3WTF11Persistence7EncoderC1Ev(&enc);
    _ZN3WTF11Persistence7EncoderlsEj(&enc, 2u);
    Decoder roResultDec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
    RequireGuestFault([&] {
        (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(
            static_cast<PasteboardCustomData*>(roPage), &roResultDec);
    });
    Require(roResultDec.bufferPosition == enc.buffer);
    _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    ::munmap(roPage, pageSize);

    void* nonePage = ::mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(nonePage != MAP_FAILED);
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(&data, static_cast<const PasteboardCustomData*>(nonePage)); });
    RequireGuestFault([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(&entry, static_cast<const PasteboardCustomDataEntry*>(nonePage)); });
    ::munmap(nonePage, pageSize);
#endif
}

void* APS5_VABI HeapAllocate(std::size_t size) { return std::malloc(size == 0 ? 1 : size); }
void APS5_VABI HeapFree(void* pointer) { std::free(pointer); }
void* APS5_VABI HeapCallocate(std::size_t count, std::size_t size) {
    return std::calloc(count == 0 ? 1 : count, size == 0 ? 1 : size);
}
void* APS5_VABI HeapReallocate(void* pointer, std::size_t size) {
    return std::realloc(pointer, size == 0 ? 1 : size);
}
void* APS5_VABI UnexpectedAlign(std::size_t, std::size_t) { std::abort(); }
void* APS5_VABI UnexpectedRealign(void*, std::size_t, std::size_t) { std::abort(); }
int APS5_VABI UnexpectedPosixAlign(void**, std::size_t, std::size_t) { std::abort(); }

}  // namespace

int main() {
    std::array<void*, 10> heapApi{
        reinterpret_cast<void*>(HeapAllocate),
        reinterpret_cast<void*>(HeapFree),
        reinterpret_cast<void*>(HeapCallocate),
        reinterpret_cast<void*>(HeapReallocate),
        reinterpret_cast<void*>(UnexpectedAlign),
        reinterpret_cast<void*>(UnexpectedRealign),
        reinterpret_cast<void*>(UnexpectedPosixAlign),
    };
    ApplicationHeapRegister_nid_no_patch(heapApi.data());
    TestEntryDefaultCopyMoveAndAssign();
    TestEntrySharedBufferRefCounting();
    TestPasteboardCustomDataLifecycle();
    TestRefCountAndOwnershipHardening();
#if defined(__linux__)
    TestFailedMovePreservesSingleOwner();
    TestLateSharedBufferReleaseFaultPreservesOwnership();
#endif
    TestFromPersistenceDecoderRoundTrip();
    TestFromPersistenceDecoderErrorCases();
    TestGuestPointerSafetyAndUnimplementedSharedBufferPaths();
    return 0;
}
