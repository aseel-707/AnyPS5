#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using NKWebKit::WebCoreAbi::KeyedDecoderPtr;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using WebCore::SharedBuffer;
using WebCore::SharedBufferByteVector;
using WebCore::SharedBufferCharVector;
using WebCore::SharedBufferDataSegment;
using WebCore::SharedBufferDataSegmentVectorEntry;
using WebCore::SharedBufferDataView;

void Check(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "SharedBufferSlice4 check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

template<typename TFunction>
bool ThrowsGuestFault(TFunction&& function, const char* expectedExport) {
    const auto notImplementedBefore = NotImplementedCalls_nid_no_patch();
    try {
        function();
    } catch (const std::runtime_error& error) {
        const std::string_view message(error.what());
        const std::string expected = std::string(expectedExport) + " called with an input the console module faults on";
        return NotImplementedCalls_nid_no_patch() == notImplementedBefore &&
            message.find(expected) != std::string_view::npos;
    } catch (...) {
        return false;
    }
    return false;
}

template<typename TFunction>
bool ThrowsNotImplemented(TFunction&& function, const char* expectedExport) {
    const auto notImplementedBefore = NotImplementedCalls_nid_no_patch();
    try {
        function();
    } catch (const std::runtime_error& error) {
        const std::string_view message(error.what());
        return NotImplementedCalls_nid_no_patch() == notImplementedBefore + 1 &&
            message.find(expectedExport) != std::string_view::npos;
    } catch (...) {
        return false;
    }
    return false;
}

void DestroyBuffer(SharedBuffer* buffer) {
    if (!buffer) return;
    _ZN7WebCore12SharedBufferD1Ev(buffer);
    _ZN3WTF8fastFreeEPv(buffer);
}

String MakeString(const std::string& text) {
    return _ZN3WTF6String8fromUTF8EPKhm(reinterpret_cast<const unsigned char*>(text.data()), text.size());
}

std::string StringToStd(const String& s) {
    if (!s.impl) return {};
    const auto view = NKWebKit::WtfAbi::ViewOf(s.impl);
    std::string out;
    out.reserve(view.length);
    for (unsigned i = 0; i < view.length; ++i) {
        out.push_back(static_cast<char>(NKWebKit::WtfAbi::CodeUnitAt(view, i)));
    }
    return out;
}

void TestCreateAndSretAbi() {
    using CreateEmptyFn = SharedBuffer**(APS5_VABI*)(SharedBuffer**);
    using CreateCharFn = SharedBuffer**(APS5_VABI*)(SharedBuffer**, const char*, std::size_t);
    using CreateU8Fn = SharedBuffer**(APS5_VABI*)(SharedBuffer**, const unsigned char*, std::size_t);
    using CopyFn = SharedBuffer**(APS5_VABI*)(SharedBuffer**, const SharedBuffer*);
    using GetSomeDataFn = SharedBufferDataView*(APS5_VABI*)(SharedBufferDataView*, const SharedBuffer*, std::size_t);

    const CreateEmptyFn createEmpty = &_ZN7WebCore12SharedBuffer6createEv;
    const CreateCharFn createChar = &_ZN7WebCore12SharedBuffer6createEPKcm;
    const CreateU8Fn createU8 = &_ZN7WebCore12SharedBuffer6createEPKhm;
    const CopyFn copyFn = &_ZNK7WebCore12SharedBuffer4copyEv;
    const GetSomeDataFn getSomeDataFn = &_ZNK7WebCore12SharedBuffer11getSomeDataEm;

    SharedBuffer* empty = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(createEmpty(&empty) == &empty);
    Require(empty != nullptr);
    Require(_ZN3WTF14fastMallocSizeEPKv(empty) == sizeof(SharedBuffer));
    Require(empty->m_refCount == 1u);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(empty) == 0u);
    Require(_ZNK7WebCore12SharedBuffer7isEmptyEv(empty));
    Require(_ZNK7WebCore12SharedBuffer4dataEv(empty) == nullptr);
    Require(_ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(empty) == nullptr);
    Require(_ZNK7WebCore12SharedBuffer5beginEv(empty) == _ZNK7WebCore12SharedBuffer3endEv(empty));
    DestroyBuffer(empty);

    const char* hello = "Hello, WebKit!";
    SharedBuffer* fromChars = nullptr;
    Require(createChar(&fromChars, hello, std::strlen(hello)) == &fromChars);
    Require(fromChars != nullptr);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(fromChars) == std::strlen(hello));
    Require(!_ZNK7WebCore12SharedBuffer7isEmptyEv(fromChars));
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(fromChars), hello, std::strlen(hello)) == 0);

    const unsigned char rawBytes[] = {0x00, 0xAB, 0xCD, 0xEF, 0x42};
    SharedBuffer* fromU8 = nullptr;
    Require(createU8(&fromU8, rawBytes, sizeof(rawBytes)) == &fromU8);
    Require(fromU8 != nullptr);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(fromU8) == sizeof(rawBytes));
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(fromU8), rawBytes, sizeof(rawBytes)) == 0);

    SharedBuffer* copied = nullptr;
    Require(copyFn(&copied, fromChars) == &copied);
    Require(copied != nullptr && copied != fromChars);
    Require(_ZNK7WebCore12SharedBuffereqERKS0_(copied, fromChars));
    Require(!_ZNK7WebCore12SharedBufferneERKS0_(copied, fromChars));
    Require(_ZNK7WebCore12SharedBufferneERKS0_(copied, fromU8));

    SharedBufferDataView view{};
    Require(getSomeDataFn(&view, fromChars, 7) == &view);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&view) == 7u);
    Require(std::memcmp(_ZNK7WebCore20SharedBufferDataView4dataEv(&view), "WebKit!", 7) == 0);
    _ZN7WebCore20SharedBufferDataViewD1Ev(&view);

    SharedBuffer* zeroLen = nullptr;
    Require(createChar(&zeroLen, nullptr, 0) == &zeroLen);
    Require(zeroLen != nullptr && _ZNK7WebCore12SharedBuffer7isEmptyEv(zeroLen));
    DestroyBuffer(zeroLen);

    DestroyBuffer(copied);
    DestroyBuffer(fromU8);
    DestroyBuffer(fromChars);
}

void TestVectorCreateAndConstructors() {
    auto* charRaw = static_cast<char*>(_ZN3WTF10fastMallocEm(5));
    std::memcpy(charRaw, "abcde", 5);
    SharedBufferCharVector cvec{charRaw, 5u, 5u};
    SharedBuffer* fromCharVec = nullptr;
    Require(_ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&fromCharVec, &cvec) == &fromCharVec);
    Require(cvec.buffer == nullptr && cvec.capacity == 0u && cvec.size == 0u);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(fromCharVec) == 5u);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(fromCharVec), "abcde", 5) == 0);
    DestroyBuffer(fromCharVec);

    auto* byteRaw = static_cast<std::uint8_t*>(_ZN3WTF10fastMallocEm(4));
    byteRaw[0] = 0x10;
    byteRaw[1] = 0x20;
    byteRaw[2] = 0x30;
    byteRaw[3] = 0x40;
    SharedBufferByteVector bvec{byteRaw, 4u, 4u};
    SharedBuffer* fromByteVec = nullptr;
    Require(_ZN7WebCore12SharedBuffer6createEON3WTF6VectorIhLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&fromByteVec, &bvec) == &fromByteVec);
    Require(bvec.buffer == nullptr && bvec.capacity == 0u && bvec.size == 0u);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(fromByteVec) == 4u);
    const std::uint8_t* ptr = _ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(fromByteVec);
    Require(ptr[0] == 0x10 && ptr[1] == 0x20 && ptr[2] == 0x30 && ptr[3] == 0x40);
    DestroyBuffer(fromByteVec);

    alignas(8) unsigned char storage[sizeof(SharedBuffer)];
    auto* buf = reinterpret_cast<SharedBuffer*>(storage);

    std::memset(storage, 0xA5, sizeof(storage));
    _ZN7WebCore12SharedBufferC1Ev(buf);
    Require(_ZNK7WebCore12SharedBuffer7isEmptyEv(buf));
    _ZN7WebCore12SharedBufferD1Ev(buf);

    std::memset(storage, 0xA5, sizeof(storage));
    _ZN7WebCore12SharedBufferC2Ev(buf);
    Require(_ZNK7WebCore12SharedBuffer7isEmptyEv(buf));
    _ZN7WebCore12SharedBufferD2Ev(buf);

    _ZN7WebCore12SharedBufferC1EPKcm(buf, "xy", 2);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(buf) == 2u);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(buf), "xy", 2) == 0);
    _ZN7WebCore12SharedBufferD1Ev(buf);

    _ZN7WebCore12SharedBufferC2EPKcm(buf, "zw", 2);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(buf) == 2u);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(buf), "zw", 2) == 0);
    _ZN7WebCore12SharedBufferD2Ev(buf);

    const unsigned char u8Data[] = {1, 2, 3};
    _ZN7WebCore12SharedBufferC1EPKhm(buf, u8Data, 3);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(buf) == 3u);
    _ZN7WebCore12SharedBufferD1Ev(buf);

    _ZN7WebCore12SharedBufferC2EPKhm(buf, u8Data, 3);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(buf) == 3u);
    _ZN7WebCore12SharedBufferD2Ev(buf);

    auto* v1Raw = static_cast<char*>(_ZN3WTF10fastMallocEm(3));
    std::memcpy(v1Raw, "123", 3);
    SharedBufferCharVector v1{v1Raw, 3u, 3u};
    _ZN7WebCore12SharedBufferC1EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(buf, &v1);
    Require(v1.buffer == nullptr && _ZNK7WebCore12SharedBuffer4sizeEv(buf) == 3u);
    _ZN7WebCore12SharedBufferD1Ev(buf);

    auto* v2Raw = static_cast<char*>(_ZN3WTF10fastMallocEm(3));
    std::memcpy(v2Raw, "456", 3);
    SharedBufferCharVector v2{v2Raw, 3u, 3u};
    _ZN7WebCore12SharedBufferC2EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(buf, &v2);
    Require(v2.buffer == nullptr && _ZNK7WebCore12SharedBuffer4sizeEv(buf) == 3u);
    _ZN7WebCore12SharedBufferD2Ev(buf);
}

void TestMultiSegmentAppendCombineCompareAndViews() {
    SharedBuffer* a = nullptr;
    SharedBuffer* b = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&a);
    _ZN7WebCore12SharedBuffer6createEv(&b);

    _ZN7WebCore12SharedBuffer6appendEPKcm(a, "foo", 3);
    _ZN7WebCore12SharedBuffer6appendEPKcm(a, "bar", 3);
    auto* bazRaw = static_cast<char*>(_ZN3WTF10fastMallocEm(3));
    std::memcpy(bazRaw, "baz", 3);
    SharedBufferCharVector bazVec{bazRaw, 3u, 3u};
    _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(a, &bazVec);
    Require(bazVec.buffer == nullptr);

    Require(_ZNK7WebCore12SharedBuffer4sizeEv(a) == 9u);
    const auto* beginIt = _ZNK7WebCore12SharedBuffer5beginEv(a);
    const auto* endIt = _ZNK7WebCore12SharedBuffer3endEv(a);
    Require(endIt - beginIt == 3);
    Require(beginIt[0].beginPosition == 0u && _ZNK7WebCore12SharedBuffer11DataSegment4sizeEv(beginIt[0].segment) == 3u);
    Require(beginIt[1].beginPosition == 3u && std::memcmp(_ZNK7WebCore12SharedBuffer11DataSegment4dataEv(beginIt[1].segment), "bar", 3) == 0);
    Require(beginIt[2].beginPosition == 6u && std::memcmp(_ZNK7WebCore12SharedBuffer11DataSegment4dataEv(beginIt[2].segment), "baz", 3) == 0);

    _ZN7WebCore12SharedBuffer6appendEPKcm(b, "fo", 2);
    _ZN7WebCore12SharedBuffer6appendEPKcm(b, "obarb", 5);
    _ZN7WebCore12SharedBuffer6appendEPKcm(b, "az", 2);
    Require(_ZNK7WebCore12SharedBuffereqERKS0_(a, b));
    Require(!_ZNK7WebCore12SharedBufferneERKS0_(a, b));
    Require(_ZNK7WebCore12SharedBuffer3endEv(a) - _ZNK7WebCore12SharedBuffer5beginEv(a) == 3);
    Require(_ZNK7WebCore12SharedBuffer3endEv(b) - _ZNK7WebCore12SharedBuffer5beginEv(b) == 3);

    SharedBufferDataView v0{};
    _ZNK7WebCore12SharedBuffer11getSomeDataEm(&v0, a, 0);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&v0) == 3u);
    Require(std::memcmp(_ZNK7WebCore20SharedBufferDataView4dataEv(&v0), "foo", 3) == 0);

    SharedBufferDataView v4{};
    _ZNK7WebCore12SharedBuffer11getSomeDataEm(&v4, a, 4);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&v4) == 2u);
    Require(std::memcmp(_ZNK7WebCore20SharedBufferDataView4dataEv(&v4), "ar", 2) == 0);

    SharedBufferDataView vCopy1{};
    _ZN7WebCore20SharedBufferDataViewC1ERKS0_(&vCopy1, &v4);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&vCopy1) == 2u);
    SharedBufferDataView vCopy2{};
    _ZN7WebCore20SharedBufferDataViewC2ERKS0_(&vCopy2, &v0);
    Require(_ZN7WebCore20SharedBufferDataViewaSERKS0_(&vCopy2, &v4) == &vCopy2);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&vCopy2) == 2u);
    Require(_ZN7WebCore20SharedBufferDataViewaSERKS0_(&vCopy2, &vCopy2) == &vCopy2);

    SharedBufferDataSegment* segMove1 = v0.m_segment;
    segMove1->m_refCount += 1u;
    SharedBufferDataView constructed1{};
    _ZN7WebCore20SharedBufferDataViewC1EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(&constructed1, &segMove1, 1);
    Require(segMove1 == nullptr);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&constructed1) == 2u);
    Require(std::memcmp(_ZNK7WebCore20SharedBufferDataView4dataEv(&constructed1), "oo", 2) == 0);
    _ZN7WebCore20SharedBufferDataViewD1Ev(&constructed1);

    SharedBufferDataSegment* segMove2 = v0.m_segment;
    segMove2->m_refCount += 1u;
    SharedBufferDataView constructed2{};
    _ZN7WebCore20SharedBufferDataViewC2EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(&constructed2, &segMove2, 2);
    Require(segMove2 == nullptr);
    Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&constructed2) == 1u);
    Require(_ZNK7WebCore20SharedBufferDataView4dataEv(&constructed2)[0] == 'o');
    _ZN7WebCore20SharedBufferDataViewD2Ev(&constructed2);

    _ZN7WebCore20SharedBufferDataViewD1Ev(&vCopy2);
    _ZN7WebCore20SharedBufferDataViewD2Ev(&vCopy1);
    _ZN7WebCore20SharedBufferDataViewD1Ev(&v4);
    _ZN7WebCore20SharedBufferDataViewD1Ev(&v0);

    _ZN7WebCore12SharedBuffer6appendERKS0_(a, a);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(a) == 18u);
    _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(a);
    Require(_ZNK7WebCore12SharedBuffer3endEv(a) - _ZNK7WebCore12SharedBuffer5beginEv(a) == 1);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(a), "foobarbazfoobarbaz", 18) == 0);

    _ZNK7WebCore12SharedBuffer23hintMemoryNotNeededSoonEv(a);

    _ZN7WebCore12SharedBuffer5clearEv(a);
    Require(_ZNK7WebCore12SharedBuffer7isEmptyEv(a));
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(a) == 0u);
    Require(_ZNK7WebCore12SharedBuffer4dataEv(a) == nullptr);

    DestroyBuffer(b);
    DestroyBuffer(a);
}

void TestHexAndDecoderAndTryCreateArrayBuffer() {
    const unsigned char bytes[] = {0x00, 0x0F, 0xA5, 0xFF};
    SharedBuffer* buf = nullptr;
    _ZN7WebCore12SharedBuffer6createEPKhm(&buf, bytes, sizeof(bytes));
    const String hex = _ZNK7WebCore12SharedBuffer11toHexStringEv(buf);
    Require(StringToStd(hex) == "000FA5FF");

    SharedBuffer* empty = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&empty);
    const String emptyHex = _ZNK7WebCore12SharedBuffer11toHexStringEv(empty);
    Require(emptyHex.impl != nullptr && emptyHex.impl->length == 0u);

    KeyedDecoderPtr decoder = _ZNK7WebCore12SharedBuffer7decoderEv(empty);
    Require(decoder.ptr != nullptr);

    KeyedDecoderPtr nonEmptyDecoder = _ZNK7WebCore12SharedBuffer7decoderEv(buf);
    Require(nonEmptyDecoder.ptr != nullptr);

    Require(ThrowsNotImplemented([&] { _ZNK7WebCore12SharedBuffer20tryCreateArrayBufferEv(); },
        "_ZNK7WebCore12SharedBuffer20tryCreateArrayBufferEv"));

    DestroyBuffer(empty);
    DestroyBuffer(buf);
}

void TestFileFactoriesAndMappedFileData() {
    std::error_code ec;
    const auto base = std::filesystem::temp_directory_path(ec);
    Require(!ec);
#ifdef _WIN32
    const auto dir = base / ("nkwebkit-sb4-" + std::to_string(GetCurrentProcessId()));
#else
    const auto dir = base / ("nkwebkit-sb4-" + std::to_string(getpid()));
#endif
    std::filesystem::create_directories(dir, ec);
    Require(!ec);
    const auto dirUtf8 = dir.u8string();
    AddPathAlias_nid_no_patch("/sb4tmp", reinterpret_cast<const char*>(dirUtf8.c_str()));

    const std::string payload = "SharedBuffer file payload 0123456789";
    {
        std::ofstream out(dir / "sample.bin", std::ios::binary);
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    {
        std::ofstream out(dir / "empty.bin", std::ios::binary);
    }

    const String samplePath = MakeString("/sb4tmp/sample.bin");
    const String emptyPath = MakeString("/sb4tmp/empty.bin");
    const String missingPath = MakeString("/sb4tmp/does-not-exist.bin");

    SharedBuffer* readBuf = nullptr;
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readBuf, &samplePath) == &readBuf);
    Require(readBuf != nullptr);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(readBuf) == payload.size());
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(readBuf), payload.data(), payload.size()) == 0);
    DestroyBuffer(readBuf);

    SharedBuffer* readEmpty = nullptr;
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readEmpty, &emptyPath) == &readEmpty);
    Require(readEmpty != nullptr && _ZNK7WebCore12SharedBuffer7isEmptyEv(readEmpty));
    DestroyBuffer(readEmpty);

    SharedBuffer* readMissing = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readMissing, &missingPath) == &readMissing);
    Require(readMissing == nullptr);

    SharedBuffer* mappedBuf = nullptr;
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedBuf, &samplePath) == &mappedBuf);
    Require(mappedBuf != nullptr);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(mappedBuf) == payload.size());
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(mappedBuf), payload.data(), payload.size()) == 0);
    DestroyBuffer(mappedBuf);

    SharedBuffer* mappedMissing = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedMissing, &missingPath) == &mappedMissing);
    Require(mappedMissing == nullptr);

    SharedBuffer* mappedEmpty = nullptr;
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedEmpty, &emptyPath) == &mappedEmpty);
    Require(mappedEmpty != nullptr && _ZNK7WebCore12SharedBuffer7isEmptyEv(mappedEmpty));
    DestroyBuffer(mappedEmpty);

    const String dirPath = MakeString("/sb4tmp");
    SharedBuffer* readDir = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readDir, &dirPath) == &readDir);
    Require(readDir == nullptr);

    SharedBuffer* mappedDir = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedDir, &dirPath) == &mappedDir);
    Require(mappedDir == nullptr);

#ifndef _WIN32
    {
        std::ofstream out(dir / "oversized.bin", std::ios::binary);
    }
    std::filesystem::resize_file(dir / "oversized.bin", static_cast<std::uintmax_t>(std::numeric_limits<std::uint32_t>::max()) + 1u, ec);
    if (!ec) {
        const String oversizedPath = MakeString("/sb4tmp/oversized.bin");
        SharedBuffer* readOversized = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
        Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readOversized, &oversizedPath) == &readOversized);
        Require(readOversized == nullptr);

        SharedBuffer* mappedOversized = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
        Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedOversized, &oversizedPath) == &mappedOversized);
        Require(mappedOversized == nullptr);
    }

    AddPathAlias_nid_no_patch("/sb4dev", "/dev");
    const String devZeroPath = MakeString("/sb4dev/zero");
    SharedBuffer* readDevZero = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readDevZero, &devZeroPath) == &readDevZero);
    Require(readDevZero == nullptr);

    SharedBuffer* mappedDevZero = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedDevZero, &devZeroPath) == &mappedDevZero);
    Require(mappedDevZero == nullptr);
    RemovePathAlias_nid_no_patch("/sb4dev");

    const auto fifoHostPath = dir / "pipe.fifo";
    Require(::mkfifo(fifoHostPath.c_str(), 0600) == 0);
    const String fifoPath = MakeString("/sb4tmp/pipe.fifo");
    SharedBuffer* readFifo = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(&readFifo, &fifoPath) == &readFifo);
    Require(readFifo == nullptr);

    SharedBuffer* mappedFifo = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1234});
    Require(_ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(&mappedFifo, &fifoPath) == &mappedFifo);
    Require(mappedFifo == nullptr);
#endif

    WTF::MappedFileData mapped1{};
    bool ok1 = false;
    _ZN3WTF14FileSystemImpl14MappedFileDataC1ERKNS_6StringENS0_14MappedFileModeERb(&mapped1, samplePath, 0, ok1);
    Require(ok1 && mapped1.size == payload.size());
    SharedBuffer stackMapped1{};
    _ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE(&stackMapped1, &mapped1);
    Require(mapped1.data == nullptr && mapped1.size == 0u);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(&stackMapped1) == payload.size());
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(&stackMapped1), payload.data(), payload.size()) == 0);
    _ZN7WebCore12SharedBufferD1Ev(&stackMapped1);

    WTF::MappedFileData mapped2{};
    bool ok2 = false;
    _ZN3WTF14FileSystemImpl14MappedFileDataC1ERKNS_6StringENS0_14MappedFileModeERb(&mapped2, samplePath, 0, ok2);
    Require(ok2 && mapped2.size == payload.size());
    SharedBuffer stackMapped2{};
    _ZN7WebCore12SharedBufferC2EON3WTF14FileSystemImpl14MappedFileDataE(&stackMapped2, &mapped2);
    Require(mapped2.data == nullptr && mapped2.size == 0u);
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(&stackMapped2) == payload.size());
    _ZN7WebCore12SharedBufferD2Ev(&stackMapped2);

    RemovePathAlias_nid_no_patch("/sb4tmp");
    std::filesystem::remove_all(dir, ec);
}

void TestInvalidGuestPointers() {
    auto* invalidPtr = reinterpret_cast<SharedBuffer*>(std::uintptr_t{0x1000});
    SharedBuffer* out = nullptr;

    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6createEv(nullptr); },
        "_ZN7WebCore12SharedBuffer6createEv"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6createEv(reinterpret_cast<SharedBuffer**>(std::uintptr_t{0x1000})); },
        "_ZN7WebCore12SharedBuffer6createEv"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6createEPKcm(&out, nullptr, 4); },
        "_ZN7WebCore12SharedBuffer6createEPKcm"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6createEPKcm(&out, reinterpret_cast<const char*>(std::uintptr_t{0x1000}), 4); },
        "_ZN7WebCore12SharedBuffer6createEPKcm"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBufferC1Ev(nullptr); },
        "_ZN7WebCore12SharedBufferC1Ev"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBufferC1Ev(invalidPtr); },
        "_ZN7WebCore12SharedBufferC1Ev"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBufferD1Ev(nullptr); },
        "_ZN7WebCore12SharedBufferD1Ev"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4sizeEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer4sizeEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4sizeEv(invalidPtr); },
        "_ZNK7WebCore12SharedBuffer4sizeEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4dataEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11toHexStringEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer11toHexStringEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer23hintMemoryNotNeededSoonEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer23hintMemoryNotNeededSoonEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11DataSegment4dataEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer11DataSegment4dataEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11DataSegment4sizeEv(nullptr); },
        "_ZNK7WebCore12SharedBuffer11DataSegment4sizeEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore20SharedBufferDataView4dataEv(nullptr); },
        "_ZNK7WebCore20SharedBufferDataView4dataEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore20SharedBufferDataView4sizeEv(nullptr); },
        "_ZNK7WebCore20SharedBufferDataView4sizeEv"));

    SharedBuffer* valid = nullptr;
    _ZN7WebCore12SharedBuffer6createEPKcm(&valid, "hi", 2);
    SharedBufferDataView view{};
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11getSomeDataEm(&view, valid, 2); },
        "_ZNK7WebCore12SharedBuffer11getSomeDataEm"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11getSomeDataEm(nullptr, valid, 0); },
        "_ZNK7WebCore12SharedBuffer11getSomeDataEm"));
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(valid, nullptr, 5); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));
    DestroyBuffer(valid);
}

void TestConsistencyAndBoundaryEdgeCases() {
    SharedBuffer* multi = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&multi);
    _ZN7WebCore12SharedBuffer6appendEPKcm(multi, "abc", 3);
    _ZN7WebCore12SharedBuffer6appendEPKcm(multi, "def", 3);
    Require(multi->m_size == 6u && multi->m_segments.size == 2u);

    multi->m_size = 10u;
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(multi); },
        "_ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv"));
    Require(multi->m_segments.size == 2u);
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11toHexStringEv(multi); },
        "_ZNK7WebCore12SharedBuffer11toHexStringEv"));
    multi->m_size = 6u;
    _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(multi);
    Require(multi->m_segments.size == 1u);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(multi), "abcdef", 6) == 0);

    multi->m_size = static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()) / 2u + 1u;
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11toHexStringEv(multi); },
        "_ZNK7WebCore12SharedBuffer11toHexStringEv"));

    multi->m_size = 64u;
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer7decoderEv(multi); },
        "_ZNK7WebCore12SharedBuffer7decoderEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(multi); },
        "_ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4dataEv(multi); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(multi); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    multi->m_size = 6u;

    SharedBufferDataSegment* singleSeg = multi->m_segments.inlineBuffer[0].segment;
    Require(singleSeg != nullptr);
    const std::uint32_t savedCap = singleSeg->m_storage.vector.capacity;
    singleSeg->m_storage.vector.capacity = 2u;
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(multi); },
        "_ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4dataEv(multi); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer7decoderEv(multi); },
        "_ZNK7WebCore12SharedBuffer7decoderEv"));
    singleSeg->m_storage.vector.capacity = savedCap;

    const std::uint32_t savedInlineCap = multi->m_segments.capacity;
    multi->m_segments.capacity = 2u;
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(multi, "x", 1); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));
    multi->m_segments.capacity = savedInlineCap;
    DestroyBuffer(multi);

    SharedBuffer* emptyBadSize = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&emptyBadSize);
    emptyBadSize->m_size = 4u;
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(emptyBadSize); },
        "_ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv"));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4dataEv(emptyBadSize); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    emptyBadSize->m_size = 0u;
    DestroyBuffer(emptyBadSize);

    SharedBuffer* tableOwner = nullptr;
    SharedBuffer* otherOwner = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&tableOwner);
    _ZN7WebCore12SharedBuffer6createEv(&otherOwner);
    _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "aa", 2);
    _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "bb", 2);
    _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "cc", 2);
    Require(tableOwner->m_segments.capacity == 4u && tableOwner->m_segments.size == 3u);

    SharedBufferDataSegmentVectorEntry fakeTable[4]{};
    const SharedBufferDataSegmentVectorEntry sentinel{0x12345678u, reinterpret_cast<SharedBufferDataSegment*>(std::uintptr_t{0x87654321u})};
    fakeTable[0] = sentinel;
    fakeTable[1] = sentinel;
    SharedBufferDataSegmentVectorEntry* const savedTablePtr = tableOwner->m_segments.buffer;
    const std::uint32_t savedTableCap = tableOwner->m_segments.capacity;
    const std::uint32_t savedTableSize = tableOwner->m_segments.size;

    tableOwner->m_segments.buffer = fakeTable;
    tableOwner->m_segments.capacity = 4u;
    tableOwner->m_segments.size = 0u;
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "zz", 2); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));
    Require(fakeTable[0].beginPosition == sentinel.beginPosition && fakeTable[0].segment == sentinel.segment);

    _ZN7WebCore12SharedBuffer6appendEPKcm(otherOwner, "11", 2);
    _ZN7WebCore12SharedBuffer6appendEPKcm(otherOwner, "22", 2);
    _ZN7WebCore12SharedBuffer6appendEPKcm(otherOwner, "33", 2);
    Require(otherOwner->m_segments.capacity == 4u && otherOwner->m_segments.size == 3u);
    const SharedBufferDataSegmentVectorEntry otherSlotBefore = otherOwner->m_segments.buffer[3];
    tableOwner->m_segments.buffer = otherOwner->m_segments.buffer;
    tableOwner->m_segments.capacity = 4u;
    tableOwner->m_segments.size = 3u;
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "zz", 2); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));
    Require(otherOwner->m_segments.buffer[3].beginPosition == otherSlotBefore.beginPosition &&
        otherOwner->m_segments.buffer[3].segment == otherSlotBefore.segment);

    tableOwner->m_segments.buffer = savedTablePtr;
    tableOwner->m_segments.capacity = 8u;
    tableOwner->m_segments.size = 3u;
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "zz", 2); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));

    tableOwner->m_segments.capacity = savedTableCap;
    tableOwner->m_segments.size = 2u;
    const SharedBufferDataSegmentVectorEntry liveSlot2Before = savedTablePtr[2];
    Require(ThrowsGuestFault([&] { _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "zz", 2); },
        "_ZN7WebCore12SharedBuffer6appendEPKcm"));
    Require(savedTablePtr[2].beginPosition == liveSlot2Before.beginPosition &&
        savedTablePtr[2].segment == liveSlot2Before.segment);
    Require(tableOwner->m_size == 6u && tableOwner->m_segments.size == 2u);

    tableOwner->m_segments.capacity = savedTableCap;
    tableOwner->m_segments.size = savedTableSize;
    _ZN7WebCore12SharedBuffer6appendEPKcm(tableOwner, "dd", 2);
    Require(tableOwner->m_segments.size == 4u && tableOwner->m_size == 8u);
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(tableOwner), "aabbccdd", 8) == 0);
    DestroyBuffer(otherOwner);
    DestroyBuffer(tableOwner);

    SharedBuffer* many = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&many);
    for (int i = 0; i < 16; ++i) {
        const char chunk[2] = {static_cast<char>('A' + i), static_cast<char>('a' + i)};
        _ZN7WebCore12SharedBuffer6appendEPKcm(many, chunk, 2);
    }
    Require(_ZNK7WebCore12SharedBuffer4sizeEv(many) == 32u);
    for (std::size_t pos = 0; pos < 32u; ++pos) {
        SharedBufferDataView v{};
        _ZNK7WebCore12SharedBuffer11getSomeDataEm(&v, many, pos);
        const char expected = (pos % 2u == 0u) ? static_cast<char>('A' + pos / 2u) : static_cast<char>('a' + pos / 2u);
        Require(_ZNK7WebCore20SharedBufferDataView4sizeEv(&v) == (2u - (pos % 2u)));
        Require(_ZNK7WebCore20SharedBufferDataView4dataEv(&v)[0] == expected);
        _ZN7WebCore20SharedBufferDataViewD1Ev(&v);
    }
    SharedBufferDataView oob{};
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer11getSomeDataEm(&oob, many, 32u); },
        "_ZNK7WebCore12SharedBuffer11getSomeDataEm"));
    DestroyBuffer(many);
}

void TestMovedVectorOwnershipAndFlattenHardening() {
    SharedBuffer* dst = nullptr;
    _ZN7WebCore12SharedBuffer6createEv(&dst);

    char stackBytes[16] = "stack-not-owned";
    SharedBufferCharVector emptyUnowned{stackBytes, 16u, 0u};
    Require(ThrowsGuestFault([&] {
        _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(dst, &emptyUnowned);
    }, "_ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE"));
    Require(emptyUnowned.buffer == stackBytes && emptyUnowned.capacity == 16u && emptyUnowned.size == 0u);

    SharedBufferCharVector nonEmptyUnowned{stackBytes, 16u, 5u};
    SharedBuffer* createdUnowned = nullptr;
    Require(ThrowsGuestFault([&] {
        _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(&createdUnowned, &nonEmptyUnowned);
    }, "_ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE"));
    Require(createdUnowned == nullptr);
    Require(nonEmptyUnowned.buffer == stackBytes && nonEmptyUnowned.capacity == 16u && nonEmptyUnowned.size == 5u);

    auto* smallFast = static_cast<char*>(_ZN3WTF10fastMallocEm(8));
    std::memcpy(smallFast, "12345678", 8);
    SharedBufferCharVector overCap{smallFast, 16u, 0u};
    Require(ThrowsGuestFault([&] {
        _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(dst, &overCap);
    }, "_ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE"));
    Require(overCap.buffer == smallFast);

    SharedBufferCharVector zeroCapNonNull{smallFast, 0u, 0u};
    Require(ThrowsGuestFault([&] {
        _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(dst, &zeroCapNonNull);
    }, "_ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE"));
    Require(zeroCapNonNull.buffer == smallFast);

    SharedBufferCharVector validEmptyReserved{smallFast, 8u, 0u};
    _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(dst, &validEmptyReserved);
    Require(validEmptyReserved.buffer == nullptr && validEmptyReserved.capacity == 0u && validEmptyReserved.size == 0u);
    Require(_ZNK7WebCore12SharedBuffer7isEmptyEv(dst));

    _ZN7WebCore12SharedBuffer6appendEPKcm(dst, "owned", 5);
    SharedBufferDataSegment* const existingSeg = dst->m_segments.inlineBuffer[0].segment;
    Require(existingSeg != nullptr && existingSeg->m_storage.vector.buffer != nullptr);
    SharedBufferCharVector aliasedPayload{existingSeg->m_storage.vector.buffer, existingSeg->m_storage.vector.capacity, 0u};
    Require(ThrowsGuestFault([&] {
        _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(dst, &aliasedPayload);
    }, "_ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE"));
    Require(std::memcmp(_ZNK7WebCore12SharedBuffer4dataEv(dst), "owned", 5) == 0);
    DestroyBuffer(dst);

#ifdef _WIN32
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    const std::size_t pageSize = sysInfo.dwPageSize;
    auto* pages = static_cast<char*>(VirtualAlloc(nullptr, pageSize * 2u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Require(pages != nullptr);
#else
    const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    auto* pages = static_cast<char*>(mmap(nullptr, pageSize * 2u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
#endif
    auto* straddling = reinterpret_cast<SharedBuffer*>(pages + pageSize - offsetof(SharedBuffer, m_segments) - offsetof(WebCore::SharedBufferDataSegmentVector, inlineBuffer));
    _ZN7WebCore12SharedBufferC1Ev(straddling);
    _ZN7WebCore12SharedBuffer6appendEPKcm(straddling, "abc", 3);
    _ZN7WebCore12SharedBuffer6appendEPKcm(straddling, "def", 3);
    SharedBufferDataSegmentVectorEntry* const straddlingTableBefore = straddling->m_segments.buffer;
    const std::uint32_t straddlingCapBefore = straddling->m_segments.capacity;
    const std::uint32_t straddlingSizeBefore = straddling->m_segments.size;

#ifdef _WIN32
    DWORD oldProtect = 0;
    Require(VirtualProtect(pages + pageSize, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
    Require(mprotect(pages + pageSize, pageSize, PROT_READ) == 0);
#endif
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(straddling); },
        "_ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv"));
    Require(straddling->m_segments.buffer == straddlingTableBefore);
    Require(straddling->m_segments.capacity == straddlingCapBefore);
    Require(straddling->m_segments.size == straddlingSizeBefore);
    Require(ThrowsGuestFault([&] { _ZNK7WebCore12SharedBuffer4dataEv(straddling); },
        "_ZNK7WebCore12SharedBuffer4dataEv"));
    Require(straddling->m_segments.buffer == straddlingTableBefore);
    Require(straddling->m_segments.size == straddlingSizeBefore);

#ifdef _WIN32
    Require(VirtualProtect(pages + pageSize, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
    Require(mprotect(pages + pageSize, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
    const char* flattenedStraddling = _ZNK7WebCore12SharedBuffer4dataEv(straddling);
    Require(flattenedStraddling != nullptr && std::memcmp(flattenedStraddling, "abcdef", 6) == 0);
    _ZN7WebCore12SharedBufferD1Ev(straddling);
#ifdef _WIN32
    Require(VirtualFree(pages, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(pages, pageSize * 2u) == 0);
#endif

    for (int iter = 0; iter < 64; ++iter) {
        SharedBuffer* shared = nullptr;
        _ZN7WebCore12SharedBuffer6createEv(&shared);
        _ZN7WebCore12SharedBuffer6appendEPKcm(shared, "hello", 5);
        _ZN7WebCore12SharedBuffer6appendEPKcm(shared, ", ", 2);
        _ZN7WebCore12SharedBuffer6appendEPKcm(shared, "world!", 6);
        Require(shared->m_segments.size == 3u && shared->m_size == 13u);

        constexpr int kThreads = 4;
        std::atomic<int> ready{0};
        std::atomic<bool> start{false};
        const char* results[kThreads]{};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                ready.fetch_add(1, std::memory_order_acq_rel);
                while (!start.load(std::memory_order_acquire)) {
                }
                results[t] = _ZNK7WebCore12SharedBuffer4dataEv(shared);
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads) {
        }
        start.store(true, std::memory_order_release);
        for (auto& thread : threads) {
            thread.join();
        }
        Require(results[0] != nullptr);
        Require(std::memcmp(results[0], "hello, world!", 13) == 0);
        for (int t = 1; t < kThreads; ++t) {
            Require(results[t] == results[0]);
        }
        Require(shared->m_segments.size == 1u);
        DestroyBuffer(shared);
    }
}

}  // namespace

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestCreateAndSretAbi();
    TestVectorCreateAndConstructors();
    TestMultiSegmentAppendCombineCompareAndViews();
    TestHexAndDecoderAndTryCreateArrayBuffer();
    TestFileFactoriesAndMappedFileData();
    TestInvalidGuestPointers();
    TestConsistencyAndBoundaryEdgeCases();
    TestMovedVectorOwnershipAndFlattenHardening();
    return 0;
}
