#include "prx/libc/include/ApplicationHeap.hpp"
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
#include <new>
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
void RequireThrows(F&& fn) {
    bool caught = false;
    try {
        fn();
    } catch (const std::exception&) {
        caught = true;
    }
    Require(caught);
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
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(a, empty); });
    Require(sharedBuf.refCount == 1u);

    sharedBuf.refCount = 2u;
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

    _ZN7WebCore20PasteboardCustomDataD1Ev(parts2);
    _ZN7WebCore20PasteboardCustomDataD2Ev(moved2);
    _ZN7WebCore20PasteboardCustomDataD1Ev(moved);
    _ZN7WebCore20PasteboardCustomDataD2Ev(copy2);
    _ZN7WebCore20PasteboardCustomDataD1Ev(copy);
    _ZN7WebCore20PasteboardCustomDataD1Ev(a);
}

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
    PasteboardCustomData decoded = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);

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
}

void TestFromPersistenceDecoderErrorCases() {
    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 2u);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);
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
        PasteboardCustomData res = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
        String nullOrigin;
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, nullOrigin);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0x100000000ull);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        Encoder enc;
        _ZN3WTF11Persistence7EncoderC1Ev(&enc);
        _ZN3WTF11Persistence7EncoderlsEj(&enc, 1u);
        String nullOrigin;
        _ZN3WTF11Persistence5CoderINS_6StringEE6encodeERNS0_7EncoderERKS2_(enc, nullOrigin);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0ull);
        _ZN3WTF11Persistence7EncoderlsEm(&enc, 0x100000000ull);
        Decoder dec{enc.buffer, enc.size, enc.buffer, InitialSha1()};
        PasteboardCustomData res = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
        _ZN3WTF11Persistence7EncoderD1Ev(&enc);
    }

    {
        const std::uint8_t tiny[2] = {1, 0};
        Decoder dec{tiny, sizeof(tiny), tiny, InitialSha1()};
        PasteboardCustomData res = _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(&dec);
        Require(res.origin.impl == nullptr);
        Require(res.data.size == 0u);
    }
}

void TestGuestPointerSafetyAndUnimplementedSharedBufferPaths() {
    PasteboardCustomDataEntry entry;
    PasteboardCustomData data;
    String origin;
    Vector<PasteboardCustomDataEntry> vec;

    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC2Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(&entry, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(&entry, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC2EOS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(&entry, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(nullptr, &entry); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(&entry, nullptr); });

    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC2Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(nullptr, &data); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(&data, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC2ERKS0_(nullptr, &data); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(nullptr, &data); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1EOS0_(&data, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC2EOS0_(nullptr, &data); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(nullptr, &origin, &vec); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&data, nullptr, &vec); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&data, &origin, nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataD1Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataD2Ev(nullptr); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(nullptr, &data); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataaSERKS0_(&data, nullptr); });
    RequireThrows([&] { (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(nullptr); });

    RequireThrows([] { (void)_ZN7WebCore20PasteboardCustomData16fromSharedBufferERKNS_12SharedBufferE(); });
    RequireThrows([] { (void)_ZNK7WebCore20PasteboardCustomData18createSharedBufferEv(); });

#if defined(__linux__)
    const std::size_t pageSize = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* roPage = ::mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roPage != MAP_FAILED);
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1Ev(static_cast<PasteboardCustomData*>(roPage)); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1Ev(static_cast<PasteboardCustomDataEntry*>(roPage)); });
    RequireThrows([&] { (void)_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(static_cast<Decoder*>(roPage)); });
    ::munmap(roPage, pageSize);

    void* nonePage = ::mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(nonePage != MAP_FAILED);
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomDataC1ERKS0_(&data, static_cast<const PasteboardCustomData*>(nonePage)); });
    RequireThrows([&] { _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(&entry, static_cast<const PasteboardCustomDataEntry*>(nonePage)); });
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
    TestFromPersistenceDecoderRoundTrip();
    TestFromPersistenceDecoderErrorCases();
    TestGuestPointerSafetyAndUnimplementedSharedBufferPaths();
    return 0;
}
