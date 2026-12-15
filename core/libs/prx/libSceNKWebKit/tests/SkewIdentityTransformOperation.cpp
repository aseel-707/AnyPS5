#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::TextStream;
using WebCore::FloatSize;
using WebCore::IdentityTransformOperation;
using WebCore::LegacyTransformOperation;
using WebCore::SkewTransformOperation;
using WebCore::TransformationMatrix;

template<typename TOperation>
struct OwnedOp {
    TOperation* ptr{nullptr};

    OwnedOp() = default;
    explicit OwnedOp(TOperation* p) : ptr(p) {}
    OwnedOp(const OwnedOp&) = delete;
    OwnedOp& operator=(const OwnedOp&) = delete;
    OwnedOp(OwnedOp&& other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
    ~OwnedOp() { reset(); }

    TOperation* get() const { return ptr; }
    TOperation* operator->() const { return ptr; }
    TOperation& operator*() const { return *ptr; }
    explicit operator bool() const { return ptr != nullptr; }

    void reset() {
        TOperation* p = ptr;
        ptr = nullptr;
        if (!p)
            return;
        auto* base = reinterpret_cast<LegacyTransformOperation*>(p);
        if (--base->m_refCount == 0) {
            base->m_refCount = 1;
            using DeletingDestructor = void (APS5_VABI*)(void*);
            auto* vtable = static_cast<DeletingDestructor*>(base->m_vptr);
            vtable[1](p);
        }
    }
};

constexpr std::uint32_t kSkewX = 9;
constexpr std::uint32_t kSkewY = 10;
constexpr std::uint32_t kSkew = 11;
constexpr std::uint32_t kPerspective = static_cast<std::uint32_t>(WebCore::TransformOperation::Type::Perspective);
constexpr std::uint32_t kIdentity = static_cast<std::uint32_t>(WebCore::TransformOperation::Type::Identity);

void Check(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "SkewIdentityTransformOperation check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

template<typename TFunc>
bool ThrowsFault(TFunc&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        fn();
    } catch (const std::runtime_error& error) {
        return NotImplementedCalls_nid_no_patch() == before &&
            std::strstr(error.what(), "faults on") != nullptr;
    } catch (...) {
        return false;
    }
    return false;
}

bool Near(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) <= eps;
}

TextStream NewStream() {
    NKWebKit::WtfAbi::StringBuilder builder{};
    builder.shouldCrashOnOverflow = true;
    builder.is8Bit = true;
    TextStream stream{builder};
    stream.formattingFlags = 0;
    stream.multiLineMode = false;
    stream.indent = 0;
    return stream;
}

std::string ReleaseStream(TextStream& stream) {
    String released = _ZN3WTF10TextStream7releaseEv(&stream);
    if (!released.impl)
        return {};
    Require((released.impl->hashAndFlags & 4) != 0);
    return std::string(static_cast<const char*>(released.impl->data), released.impl->length);
}

void PopulateStreamWithOwnedString(TextStream& stream, const char* prefix) {
    TextStream temp = NewStream();
    _ZN3WTF10TextStreamlsEPKc(&temp, prefix);
    String owned = _ZN3WTF10TextStream7releaseEv(&temp);
    _ZN3WTF10TextStreamlsERKNS_6StringE(&stream, owned);
}

OwnedOp<SkewTransformOperation> CreateSkew(double angleX, double angleY, std::uint32_t type) {
    SkewTransformOperation* raw = nullptr;
    Require(_ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(&raw, angleX, angleY, type) == &raw);
    return OwnedOp<SkewTransformOperation>(raw);
}

OwnedOp<IdentityTransformOperation> CreateIdentity() {
    IdentityTransformOperation* raw = nullptr;
    Require(_ZN7WebCore26IdentityTransformOperation6createEv(&raw) == &raw);
    return OwnedOp<IdentityTransformOperation>(raw);
}

struct ReadOnlyPage {
    void* address{nullptr};
    std::size_t size{0};

    ReadOnlyPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        address = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Require(address != nullptr);
#else
        long page = sysconf(_SC_PAGESIZE);
        size = page > 0 ? static_cast<std::size_t>(page) : 4096;
        address = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(address != MAP_FAILED);
#endif
    }

    void LockReadOnly() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(address, size, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(address, size, PROT_READ) == 0);
#endif
    }

    void UnlockReadWrite() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(address, size, PAGE_READWRITE, &oldProtect) != 0);
#else
        Require(mprotect(address, size, PROT_READ | PROT_WRITE) == 0);
#endif
    }

    void LockNoAccess() {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(address, size, PAGE_NOACCESS, &oldProtect) != 0);
#else
        Require(mprotect(address, size, PROT_NONE) == 0);
#endif
    }

    ~ReadOnlyPage() {
        if (!address)
            return;
#ifdef _WIN32
        VirtualFree(address, 0, MEM_RELEASE);
#else
        munmap(address, size);
#endif
    }
};

struct OperationVtableSlots {
    void (APS5_VABI* d1)(void*);
    void (APS5_VABI* d0)(void*);
    LegacyTransformOperation** (APS5_VABI* cloneSret)(LegacyTransformOperation**, const void*);
    bool (APS5_VABI* equals)(const void*, const LegacyTransformOperation&);
    bool (APS5_VABI* isIdentity)(const void*);
    bool (APS5_VABI* apply)(const void*, TransformationMatrix&, const FloatSize&);
    LegacyTransformOperation** (APS5_VABI* blendSret)(LegacyTransformOperation**, void*, const LegacyTransformOperation*, double, bool);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const void*);
    bool (APS5_VABI* isRepresentableIn2D)(const void*);
    void (APS5_VABI* dump)(const void*, TextStream&);
};

const OperationVtableSlots& SlotsOf(const LegacyTransformOperation* op) {
    return *static_cast<const OperationVtableSlots*>(op->m_vptr);
}

void TestSkewLifecycleAndQueries() {
    auto op = CreateSkew(15.0, -30.0, kSkew);
    Require(static_cast<bool>(op));
    Require(_ZN3WTF14fastMallocSizeEPKv(op.get()) == sizeof(SkewTransformOperation));
    Require(op->m_base.m_vptr != nullptr);
    Require(op->m_base.m_refCount == 1);
    Require(op->m_base.m_type == kSkew);
    Require(Near(_ZNK7WebCore22SkewTransformOperation6angleXEv(op.get()), 15.0));
    Require(Near(_ZNK7WebCore22SkewTransformOperation6angleYEv(op.get()), -30.0));
    Require(!_ZNK7WebCore22SkewTransformOperation10isIdentityEv(op.get()));
    Require(_ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(op.get()));

    auto zero = CreateSkew(0.0, 0.0, kSkewX);
    Require(_ZNK7WebCore22SkewTransformOperation10isIdentityEv(zero.get()));
    Require(!_ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(zero.get()));

    auto onlyY = CreateSkew(0.0, 12.5, kSkewY);
    Require(!_ZNK7WebCore22SkewTransformOperation10isIdentityEv(onlyY.get()));
    Require(_ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(onlyY.get()));

    for (auto ctor : {&_ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE,
                      &_ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE}) {
        alignas(8) unsigned char storage[sizeof(SkewTransformOperation)];
        std::memset(storage, 0xA5, sizeof(storage));
        auto* stackOp = reinterpret_cast<SkewTransformOperation*>(storage);
        ctor(stackOp, 45.0, 10.0, kSkew);
        Require(stackOp->m_base.m_vptr == op->m_base.m_vptr);
        Require(stackOp->m_base.m_refCount == 1);
        Require(stackOp->m_base.m_type == kSkew);
        Require(Near(stackOp->m_angleX, 45.0));
        Require(Near(stackOp->m_angleY, 10.0));
        _ZN7WebCore22SkewTransformOperationD1Ev(stackOp);
        _ZN7WebCore22SkewTransformOperationD2Ev(stackOp);
    }

    Require(ThrowsFault([] {
        SkewTransformOperation* bad = nullptr;
        _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(&bad, 1.0, 2.0, kIdentity);
    }));
    Require(ThrowsFault([] {
        SkewTransformOperation bad{};
        _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(&bad, 1.0, 2.0, kPerspective);
    }));
}

void TestSkewSretAbiAndVtable() {
    SkewTransformOperation* raw = nullptr;
    Require(_ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(&raw, 20.0, 40.0, kSkew) == &raw);
    Require(raw != nullptr && raw->m_base.m_refCount == 1 && raw->m_base.m_type == kSkew);
    Require(Near(raw->m_angleX, 20.0) && Near(raw->m_angleY, 40.0));

    const auto& slots = SlotsOf(&raw->m_base);
    Require(!slots.isIdentity(raw));
    Require(slots.isAffectedByTransformOrigin(raw));
    Require(slots.isRepresentableIn2D(raw));

    LegacyTransformOperation* cloned = nullptr;
    Require(slots.cloneSret(&cloned, raw) == &cloned);
    Require(cloned != nullptr && cloned != &raw->m_base && cloned->m_refCount == 1);
    Require(slots.equals(raw, *cloned));

    LegacyTransformOperation* blended = nullptr;
    Require(slots.blendSret(&blended, raw, nullptr, 0.5, false) == &blended);
    Require(blended != nullptr && blended != &raw->m_base);
    auto* blendedSkew = reinterpret_cast<SkewTransformOperation*>(blended);
    Require(Near(blendedSkew->m_angleX, 10.0) && Near(blendedSkew->m_angleY, 20.0));

    slots.d0(blended);
    slots.d0(cloned);
    slots.d1(raw);
    slots.d0(raw);
}

void TestSkewApplyEqualBlendDump() {
    auto a = CreateSkew(10.0, 20.0, kSkew);
    auto b = CreateSkew(30.0, -20.0, kSkew);
    auto sameAsA = CreateSkew(10.0, 20.0, kSkew);
    auto skewX = CreateSkew(10.0, 20.0, kSkewX);

    Require(_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(a.get(), sameAsA->m_base));
    Require(!_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(a.get(), b->m_base));
    Require(!_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(a.get(), skewX->m_base));

    TransformationMatrix matrix;
    Require(!_ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(a.get(), matrix, FloatSize{100.0f, 50.0f}));
    TransformationMatrix expected;
    _ZN7WebCore20TransformationMatrix4skewEdd(&expected, 10.0, 20.0);
    Require(std::memcmp(&matrix, &expected, sizeof(matrix)) == 0);

    LegacyTransformOperation* midRaw = nullptr;
    Require(_ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&midRaw, b.get(), &a->m_base, 0.5, false) == &midRaw);
    OwnedOp<LegacyTransformOperation> mid(midRaw);
    auto* midSkew = reinterpret_cast<SkewTransformOperation*>(mid.get());
    Require(midSkew->m_base.m_type == kSkew);
    Require(Near(midSkew->m_angleX, 20.0));
    Require(Near(midSkew->m_angleY, 0.0));

    LegacyTransformOperation* fromNullRaw = nullptr;
    Require(_ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&fromNullRaw, b.get(), nullptr, 0.25, false) == &fromNullRaw);
    OwnedOp<LegacyTransformOperation> fromNull(fromNullRaw);
    auto* fromNullSkew = reinterpret_cast<SkewTransformOperation*>(fromNull.get());
    Require(Near(fromNullSkew->m_angleX, 7.5));
    Require(Near(fromNullSkew->m_angleY, -5.0));

    LegacyTransformOperation* toIdRaw = nullptr;
    Require(_ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&toIdRaw, b.get(), &a->m_base, 0.5, true) == &toIdRaw);
    OwnedOp<LegacyTransformOperation> toId(toIdRaw);
    auto* toIdSkew = reinterpret_cast<SkewTransformOperation*>(toId.get());
    Require(Near(toIdSkew->m_angleX, 15.0));
    Require(Near(toIdSkew->m_angleY, -10.0));

    Require(b->m_base.m_refCount == 1);
    {
        LegacyTransformOperation* mismatchRaw = nullptr;
        Require(_ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&mismatchRaw, b.get(), &skewX->m_base, 0.5, false) == &mismatchRaw);
        OwnedOp<LegacyTransformOperation> mismatch(mismatchRaw);
        Require(mismatch.get() == &b->m_base);
        Require(b->m_base.m_refCount == 2);
    }
    Require(b->m_base.m_refCount == 1);

    TextStream stream = NewStream();
    _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(a.get(), stream);
    Require(ReleaseStream(stream) == "skew(10deg, 20deg)");

    auto fractional = CreateSkew(15.5, 0.0, kSkewX);
    stream = NewStream();
    _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(fractional.get(), stream);
    Require(ReleaseStream(stream) == "skewX(15.50deg, 0deg)");

    auto skewY = CreateSkew(0.0, -7.25, kSkewY);
    stream = NewStream();
    _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(skewY.get(), stream);
    Require(ReleaseStream(stream) == "skewY(0deg, -7.25deg)");

    TextStream populated = NewStream();
    PopulateStreamWithOwnedString(populated, "prefix:");
    Require(populated.text.string.impl != nullptr && populated.text.string.impl->refCount == 2);
    _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(a.get(), populated);
    Require(ReleaseStream(populated) == "prefix:skew(10deg, 20deg)");
}

void TestIdentityAll() {
    auto id = CreateIdentity();
    Require(static_cast<bool>(id));
    Require(_ZN3WTF14fastMallocSizeEPKv(id.get()) == sizeof(IdentityTransformOperation));
    Require(id->m_base.m_vptr != nullptr);
    Require(id->m_base.m_refCount == 1);
    Require(id->m_base.m_type == kIdentity);
    Require(_ZNK7WebCore26IdentityTransformOperation10isIdentityEv(id.get()));

    for (auto ctor : {&_ZN7WebCore26IdentityTransformOperationC1Ev, &_ZN7WebCore26IdentityTransformOperationC2Ev}) {
        alignas(8) unsigned char storage[sizeof(IdentityTransformOperation)];
        std::memset(storage, 0xA5, sizeof(storage));
        auto* stackId = reinterpret_cast<IdentityTransformOperation*>(storage);
        ctor(stackId);
        Require(stackId->m_base.m_vptr == id->m_base.m_vptr);
        Require(stackId->m_base.m_refCount == 1 && stackId->m_base.m_type == kIdentity);
        _ZN7WebCore26IdentityTransformOperationD1Ev(stackId);
        _ZN7WebCore26IdentityTransformOperationD2Ev(stackId);
    }

    LegacyTransformOperation* clonedRaw = nullptr;
    Require(_ZNK7WebCore26IdentityTransformOperation5cloneEv(&clonedRaw, id.get()) == &clonedRaw);
    OwnedOp<LegacyTransformOperation> cloned(clonedRaw);
    Require(cloned.get() != nullptr && cloned.get() != &id->m_base);
    Require(cloned->m_type == kIdentity && cloned->m_refCount == 1);
    Require(_ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(id.get(), *cloned));

    auto skew = CreateSkew(0.0, 0.0, kSkew);
    Require(!_ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(id.get(), skew->m_base));

    TransformationMatrix matrix;
    matrix.m_matrix[3][0] = 42.0;
    const TransformationMatrix before = matrix;
    Require(!_ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(id.get(), matrix, FloatSize{10.0f, 20.0f}));
    Require(std::memcmp(&matrix, &before, sizeof(matrix)) == 0);

    Require(id->m_base.m_refCount == 1);
    {
        LegacyTransformOperation* blendedRaw = nullptr;
        Require(_ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(&blendedRaw, id.get(), &skew->m_base, 0.5, true) == &blendedRaw);
        OwnedOp<LegacyTransformOperation> blended(blendedRaw);
        Require(blended.get() == &id->m_base);
        Require(id->m_base.m_refCount == 2);
    }
    Require(id->m_base.m_refCount == 1);

    TextStream stream = NewStream();
    _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(id.get(), stream);
    Require(ReleaseStream(stream) == "identity");

    TextStream populated = NewStream();
    PopulateStreamWithOwnedString(populated, "prefix:");
    Require(populated.text.string.impl != nullptr && populated.text.string.impl->refCount == 2);
    _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(id.get(), populated);
    Require(ReleaseStream(populated) == "prefix:identity");

    IdentityTransformOperation* raw = nullptr;
    Require(_ZN7WebCore26IdentityTransformOperation6createEv(&raw) == &raw);
    Require(raw != nullptr && raw->m_base.m_type == kIdentity && raw->m_base.m_refCount == 1);
    const auto& slots = SlotsOf(&raw->m_base);
    Require(slots.isIdentity(raw));
    Require(!slots.isAffectedByTransformOrigin(raw));
    Require(slots.isRepresentableIn2D(raw));
    slots.d0(raw);
}

void TestGuestPointerSafety() {
    TransformationMatrix matrix;
    TextStream stream{};
    LegacyTransformOperation* outBase = nullptr;
    auto skew = CreateSkew(5.0, 10.0, kSkew);
    auto id = CreateIdentity();

    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(nullptr, 1.0, 2.0, kSkew); }));
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(nullptr, 1.0, 2.0, kSkew); }));
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation6angleXEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation6angleYEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation5cloneEv(nullptr, skew.get()); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation5cloneEv(&outBase, nullptr); }));
    using SkewEqRawFn = bool (APS5_VABI*)(const SkewTransformOperation*, const LegacyTransformOperation*);
    using SkewApplyRawFn = bool (APS5_VABI*)(const SkewTransformOperation*, TransformationMatrix*, const FloatSize*);
    using SkewDumpRawFn = void (APS5_VABI*)(const SkewTransformOperation*, TextStream*);
    using IdentityDumpRawFn = void (APS5_VABI*)(const IdentityTransformOperation*, TextStream*);
    auto* const skewEqRaw = reinterpret_cast<SkewEqRawFn>(&_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE);
    auto* const skewApplyRaw = reinterpret_cast<SkewApplyRawFn>(&_ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE);
    auto* const skewDumpRaw = reinterpret_cast<SkewDumpRawFn>(&_ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE);
    auto* const identityDumpRaw = reinterpret_cast<IdentityDumpRawFn>(&_ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE);
    const FloatSize zeroSize{};

    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(nullptr, skew->m_base)); }));
    Require(ThrowsFault([&] { static_cast<void>(skewEqRaw(skew.get(), nullptr)); }));
    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(nullptr, matrix, FloatSize{})); }));
    Require(ThrowsFault([&] { static_cast<void>(skewApplyRaw(skew.get(), nullptr, &zeroSize)); }));
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(nullptr, skew.get(), &id->m_base, 0.5, false); }));
    Require(skew->m_base.m_refCount == 1);
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&outBase, nullptr, nullptr, 0.5, false); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));
    Require(ThrowsFault([&] { skewDumpRaw(skew.get(), nullptr); }));

    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation6createEv(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperationC1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation5cloneEv(nullptr, id.get()); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation5cloneEv(&outBase, nullptr); }));
    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(nullptr, id->m_base)); }));
    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(nullptr, matrix, FloatSize{})); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(nullptr, id.get(), nullptr, 0.5, false); }));
    Require(id->m_base.m_refCount == 1);
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(&outBase, nullptr, nullptr, 0.5, false); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));
    Require(ThrowsFault([&] { identityDumpRaw(id.get(), nullptr); }));

    {
        SkewTransformOperation badSkew{};
        badSkew.m_base.m_type = 99;
        TextStream populated = NewStream();
        PopulateStreamWithOwnedString(populated, "prefix:");
        StringImpl* savedImpl = populated.text.string.impl;
        Require(savedImpl != nullptr && savedImpl->refCount == 2);
        Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(&badSkew, populated); }));
        Require(populated.text.string.impl == savedImpl && savedImpl->refCount == 2);
        Require(ReleaseStream(populated) == "prefix:");

        IdentityTransformOperation badId{};
        badId.m_base.m_type = 99;
        TextStream populatedId = NewStream();
        PopulateStreamWithOwnedString(populatedId, "prefix:");
        StringImpl* savedIdImpl = populatedId.text.string.impl;
        Require(savedIdImpl != nullptr && savedIdImpl->refCount == 2);
        Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(&badId, populatedId); }));
        Require(populatedId.text.string.impl == savedIdImpl && savedIdImpl->refCount == 2);
        Require(ReleaseStream(populatedId) == "prefix:");
    }

    ReadOnlyPage roPage;
    auto* roSkew = static_cast<SkewTransformOperation*>(roPage.address);
    _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(roSkew, 10.0, 20.0, kSkew);
    auto* roMatrix = reinterpret_cast<TransformationMatrix*>(static_cast<unsigned char*>(roPage.address) + 64);
    new (roMatrix) TransformationMatrix();
    auto* roStream = new (static_cast<unsigned char*>(roPage.address) + 256) TextStream(NewStream());
    PopulateStreamWithOwnedString(*roStream, "prefix:");
    StringImpl* roStreamImpl = roStream->text.string.impl;
    Require(roStreamImpl != nullptr && roStreamImpl->refCount == 2);
    auto* roId = reinterpret_cast<IdentityTransformOperation*>(static_cast<unsigned char*>(roPage.address) + 512);
    _ZN7WebCore26IdentityTransformOperationC1Ev(roId);
    auto* roSkewResult = reinterpret_cast<SkewTransformOperation**>(static_cast<unsigned char*>(roPage.address) + 640);
    *roSkewResult = nullptr;
    auto* roIdResult = reinterpret_cast<IdentityTransformOperation**>(static_cast<unsigned char*>(roPage.address) + 656);
    *roIdResult = nullptr;
    auto* roBaseResult = reinterpret_cast<LegacyTransformOperation**>(static_cast<unsigned char*>(roPage.address) + 672);
    *roBaseResult = nullptr;
    roPage.LockReadOnly();

    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(roSkewResult, 1.0, 2.0, kSkew); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation5cloneEv(roBaseResult, skew.get()); }));
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(roBaseResult, skew.get(), &id->m_base, 0.5, false); }));
    Require(skew->m_base.m_refCount == 1);
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(roSkew, 1.0, 2.0, kSkew); }));
    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(skew.get(), *roMatrix, FloatSize{})); }));
    Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(skew.get(), *roStream); }));
    Require(roStreamImpl->refCount == 2);
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&outBase, roSkew, &id->m_base, 0.5, false); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation6createEv(roIdResult); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation5cloneEv(roBaseResult, id.get()); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(roBaseResult, id.get(), nullptr, 0.5, false); }));
    Require(id->m_base.m_refCount == 1);
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperationC1Ev(roId); }));
    Require(ThrowsFault([&] { _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(&outBase, roId, nullptr, 0.5, false); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(id.get(), *roStream); }));
    Require(roStreamImpl->refCount == 2);

    roPage.UnlockReadWrite();
    Require(roStream->text.string.impl == roStreamImpl && roStreamImpl->refCount == 2);
    Require(ReleaseStream(*roStream) == "prefix:");
    roStream->~TextStream();

    ReadOnlyPage noAccessPage;
    noAccessPage.LockNoAccess();
    auto* unreadableSkew = static_cast<const SkewTransformOperation*>(noAccessPage.address);
    Require(ThrowsFault([&] { static_cast<void>(_ZNK7WebCore22SkewTransformOperation6angleXEv(unreadableSkew)); }));
    Require(ThrowsFault([&] { _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(&outBase, skew.get(), &unreadableSkew->m_base, 0.5, false); }));

    {
        ReadOnlyPage roChars;
        std::memcpy(roChars.address, "prefix:", 7);
        StringImpl bufImpl{4, 64, roChars.address, 4};
        TextStream writableStream = NewStream();
        writableStream.text.buffer = &bufImpl;
        writableStream.text.characters8 = static_cast<unsigned char*>(roChars.address);
        writableStream.text.length = 7;
        writableStream.text.is8Bit = true;
        roChars.LockReadOnly();

        Require(ThrowsFault([&] { _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(skew.get(), writableStream); }));
        Require(writableStream.text.length == 7 && writableStream.text.buffer == &bufImpl && bufImpl.refCount == 4);
        Require(ThrowsFault([&] { _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(id.get(), writableStream); }));
        Require(writableStream.text.length == 7 && writableStream.text.buffer == &bufImpl && bufImpl.refCount == 4);

        roChars.UnlockReadWrite();
        writableStream.text.buffer = nullptr;
        writableStream.text.characters8 = nullptr;
        writableStream.text.length = 0;
    }

    {
        std::size_t pageSize = 4096;
        unsigned char* twoPages = nullptr;
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        twoPages = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Require(twoPages != nullptr);
#else
        const long page = sysconf(_SC_PAGESIZE);
        pageSize = page > 0 ? static_cast<std::size_t>(page) : 4096;
        void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        twoPages = static_cast<unsigned char*>(mapped);
#endif
        unsigned char* boundary = twoPages + pageSize - 8;
        std::memset(boundary, 0x5A, 8);
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(twoPages + pageSize, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(twoPages + pageSize, pageSize, PROT_READ) == 0);
#endif
        Require(ThrowsFault([&] {
            _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(
                reinterpret_cast<SkewTransformOperation*>(boundary), 12.0, 34.0, kSkew);
        }));
        for (std::size_t i = 0; i < 8; ++i)
            Require(boundary[i] == 0x5A);

        Require(ThrowsFault([&] {
            _ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE(
                reinterpret_cast<SkewTransformOperation*>(boundary), 12.0, 34.0, kSkew);
        }));
        for (std::size_t i = 0; i < 8; ++i)
            Require(boundary[i] == 0x5A);

        Require(ThrowsFault([&] {
            _ZN7WebCore26IdentityTransformOperationC1Ev(
                reinterpret_cast<IdentityTransformOperation*>(boundary));
        }));
        for (std::size_t i = 0; i < 8; ++i)
            Require(boundary[i] == 0x5A);

        Require(ThrowsFault([&] {
            _ZN7WebCore26IdentityTransformOperationC2Ev(
                reinterpret_cast<IdentityTransformOperation*>(boundary));
        }));
        for (std::size_t i = 0; i < 8; ++i)
            Require(boundary[i] == 0x5A);

#ifdef _WIN32
        Require(VirtualProtect(twoPages + pageSize, pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
        Require(mprotect(twoPages + pageSize, pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
        auto* spanningSkew = reinterpret_cast<SkewTransformOperation*>(boundary);
        _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(spanningSkew, 12.0, 34.0, kSkew);
        Require(spanningSkew->m_base.m_type == kSkew && spanningSkew->m_angleX == 12.0 && spanningSkew->m_angleY == 34.0);
        _ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE(spanningSkew, 56.0, 78.0, kSkewX);
        Require(spanningSkew->m_base.m_type == kSkewX && spanningSkew->m_angleX == 56.0 && spanningSkew->m_angleY == 78.0);

        auto* spanningId = reinterpret_cast<IdentityTransformOperation*>(boundary);
        _ZN7WebCore26IdentityTransformOperationC1Ev(spanningId);
        Require(spanningId->m_base.m_type == kIdentity && spanningId->m_base.m_refCount == 1);
        _ZN7WebCore26IdentityTransformOperationC2Ev(spanningId);
        Require(spanningId->m_base.m_type == kIdentity && spanningId->m_base.m_refCount == 1);

#ifdef _WIN32
        VirtualFree(twoPages, 0, MEM_RELEASE);
#else
        munmap(twoPages, pageSize * 2);
#endif
    }
}

} // namespace

int main() {
    TestSkewLifecycleAndQueries();
    TestSkewSretAbiAndVtable();
    TestSkewApplyEqualBlendDump();
    TestIdentityAll();
    TestGuestPointerSafety();
    return 0;
}
