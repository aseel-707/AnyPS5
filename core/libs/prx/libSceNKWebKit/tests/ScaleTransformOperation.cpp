#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <cmath>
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

#include "../src/WtfTextAbi.hpp"

namespace {

using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringBuilder;
using NKWebKit::WtfAbi::TextStream;
using OpType = WebCore::TransformOperation::Type;

void Check(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "ScaleTransformOperation check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

bool Near(double a, double b, double eps = 1.0e-9) {
    return std::abs(a - b) <= eps;
}

template<typename Function>
bool ThrowsInvalid(Function function) {
    try {
        function();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

template<typename Function>
bool ThrowsGuestFault(Function function) {
    const auto before = NotImplementedCalls_nid_no_patch();
    try {
        function();
    } catch (const std::runtime_error& error) {
        const std::string msg = error.what();
        return msg.find("faults on") != std::string::npos
            && NotImplementedCalls_nid_no_patch() == before;
    }
    return false;
}

TextStream NewStream() {
    StringBuilder builder{String()};
    builder.shouldCrashOnOverflow = true;
    builder.is8Bit = true;
    TextStream stream{builder};
    stream.formattingFlags = 0;
    stream.multiLineMode = false;
    stream.indent = 0;
    return stream;
}

std::string Release(TextStream& stream) {
    String released = _ZN3WTF10TextStream7releaseEv(&stream);
    std::string result;
    if (!released.impl) return result;
    Require(released.impl->hashAndFlags & 4);
    for (unsigned i = 0; i < released.impl->length; ++i) {
        result.push_back(static_cast<char>(static_cast<const unsigned char*>(released.impl->data)[i]));
    }
    return result;
}

struct GuardedPages {
    unsigned char* base = nullptr;
    std::size_t pageSize = 0;

    GuardedPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
        DWORD previous = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_READONLY, &previous) != 0);
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_NOACCESS, &previous) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
        void* mapped = mmap(nullptr, pageSize * 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
        Require(mprotect(base + pageSize, pageSize, PROT_READ) == 0);
        Require(mprotect(base + pageSize * 2, pageSize, PROT_NONE) == 0);
#endif
    }

    GuardedPages(const GuardedPages&) = delete;
    GuardedPages& operator=(const GuardedPages&) = delete;

    ~GuardedPages() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 3);
#endif
    }

    unsigned char* ReadOnly() const { return base + pageSize; }
    unsigned char* Guard() const { return base + pageSize * 2; }
};

void TestMatrixScale3d() {
    WebCore::TransformationMatrix mat;
    mat.m_matrix[0][0] = 2.0;
    mat.m_matrix[0][1] = 3.0;
    mat.m_matrix[1][1] = 4.0;
    mat.m_matrix[2][2] = 5.0;
    mat.m_matrix[3][0] = 7.0;
    auto* ret = _ZN7WebCore20TransformationMatrix7scale3dEddd(&mat, 2.0, -3.0, 0.5);
    Require(ret == &mat);
    Require(Near(mat.m_matrix[0][0], 4.0));
    Require(Near(mat.m_matrix[0][1], 6.0));
    Require(Near(mat.m_matrix[1][1], -12.0));
    Require(Near(mat.m_matrix[2][2], 2.5));
    Require(Near(mat.m_matrix[3][0], 7.0));
    Require(Near(mat.m_matrix[3][3], 1.0));

    GuardedPages pages;
    auto* guardMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.Guard());
    auto* roMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.ReadOnly());
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix7scale3dEddd(nullptr, 1.0, 1.0, 1.0); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix7scale3dEddd(guardMat, 1.0, 1.0, 1.0); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix7scale3dEddd(roMat, 1.0, 1.0, 1.0); }));
}

WebCore::ScaleTransformOperation* CreateScale2(double sx, double sy, OpType type) {
    WebCore::ScaleTransformOperation* out = nullptr;
    auto** ret = _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(&out, sx, sy, type);
    Require(ret == &out && out != nullptr);
    return out;
}

WebCore::ScaleTransformOperation* CreateScale3(double sx, double sy, double sz, OpType type) {
    WebCore::ScaleTransformOperation* out = nullptr;
    auto** ret = _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(&out, sx, sy, sz, type);
    Require(ret == &out && out != nullptr);
    return out;
}

WebCore::ScaleTransformOperation* CloneScale(const WebCore::ScaleTransformOperation* op) {
    WebCore::TransformOperation* out = nullptr;
    auto** ret = _ZNK7WebCore23ScaleTransformOperation5cloneEv(&out, op);
    Require(ret == &out && out != nullptr);
    return static_cast<WebCore::ScaleTransformOperation*>(out);
}

WebCore::TransformOperation* BlendScale(
    WebCore::ScaleTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity) {
    WebCore::TransformOperation* out = nullptr;
    auto** ret = _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(&out, self, from, progress, blendToIdentity);
    Require(ret == &out && out != nullptr);
    return out;
}

void TestConstructorsAndCreate() {
    WebCore::ScaleTransformOperation op{};
    _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(&op, 2.0, 3.0, 4.0, OpType::Scale3D);
    Require(op.m_vptr != nullptr);
    Require(op.m_refCount == 1);
    Require(op.m_type == OpType::Scale3D);
    Require(_ZNK7WebCore23ScaleTransformOperation1xEv(&op) == 2.0);
    Require(_ZNK7WebCore23ScaleTransformOperation1yEv(&op) == 3.0);
    Require(_ZNK7WebCore23ScaleTransformOperation1zEv(&op) == 4.0);
    _ZN7WebCore23ScaleTransformOperationD1Ev(&op);

    WebCore::ScaleTransformOperation op2{};
    _ZN7WebCore23ScaleTransformOperationC2EdddNS_18TransformOperation13OperationTypeE(&op2, 1.5, 2.5, 1.0, OpType::Scale);
    Require(op2.m_type == OpType::Scale);
    Require(op2.m_x == 1.5 && op2.m_y == 2.5 && op2.m_z == 1.0);
    _ZN7WebCore23ScaleTransformOperationD2Ev(&op2);

    auto* s2 = CreateScale2(2.0, 3.0, OpType::Scale);
    Require(s2->m_x == 2.0 && s2->m_y == 3.0 && s2->m_z == 1.0 && s2->m_type == OpType::Scale);
    _ZN7WebCore23ScaleTransformOperationD0Ev(s2);

    auto* s3 = CreateScale3(2.0, 3.0, 4.0, OpType::Scale3D);
    Require(s3->m_x == 2.0 && s3->m_y == 3.0 && s3->m_z == 4.0 && s3->m_type == OpType::Scale3D);
    _ZN7WebCore23ScaleTransformOperationD0Ev(s3);

    Require(ThrowsInvalid([&] {
        WebCore::ScaleTransformOperation* out = nullptr;
        _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(&out, 1.0, 1.0, OpType::Translate);
    }));
    Require(ThrowsInvalid([&] {
        WebCore::ScaleTransformOperation* out = nullptr;
        _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(&out, 1.0, 1.0, 1.0, OpType::Rotate);
    }));
    Require(ThrowsInvalid([&] {
        WebCore::ScaleTransformOperation bad{};
        _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(&bad, 1.0, 1.0, 1.0, OpType::Skew);
    }));
}

void TestQueriesAndApply() {
    auto* id = CreateScale3(1.0, 1.0, 1.0, OpType::Scale);
    Require(_ZNK7WebCore23ScaleTransformOperation10isIdentityEv(id));
    Require(!_ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv(id));
    Require(_ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(id));
    _ZN7WebCore23ScaleTransformOperationD0Ev(id);

    auto* s3 = CreateScale3(2.0, 3.0, 4.0, OpType::Scale3D);
    Require(!_ZNK7WebCore23ScaleTransformOperation10isIdentityEv(s3));
    Require(_ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv(s3));
    Require(!_ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(s3));

    WebCore::TransformationMatrix mat;
    const WebCore::FloatSize box{100.0f, 200.0f};
    Require(!_ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(s3, mat, box));
    Require(Near(mat.m_matrix[0][0], 2.0));
    Require(Near(mat.m_matrix[1][1], 3.0));
    Require(Near(mat.m_matrix[2][2], 4.0));
    _ZN7WebCore23ScaleTransformOperationD0Ev(s3);
}

void TestCloneEqualityDump() {
    auto* a = CreateScale3(2.0, 3.5, 4.0, OpType::Scale3D);
    auto* cloned = CloneScale(a);
    Require(cloned != a);
    Require(_ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(a, *cloned));

    auto* diffType = CreateScale3(2.0, 3.5, 4.0, OpType::Scale);
    Require(!_ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(a, *diffType));

    auto* diffVal = CreateScale3(2.0, 3.5, 5.0, OpType::Scale3D);
    Require(!_ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(a, *diffVal));

    TextStream stream = NewStream();
    _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(a, stream);
    Require(Release(stream) == "scale3d(2, 3.50, 4)");

    auto* zOp = CreateScale3(1.0, 1.0, 2.0, OpType::ScaleZ);
    TextStream zStream = NewStream();
    _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(zOp, zStream);
    Require(Release(zStream) == "scaleZ(1, 1, 2)");

    _ZN7WebCore23ScaleTransformOperationD0Ev(zOp);
    _ZN7WebCore23ScaleTransformOperationD0Ev(diffVal);
    _ZN7WebCore23ScaleTransformOperationD0Ev(diffType);
    _ZN7WebCore23ScaleTransformOperationD0Ev(cloned);
    _ZN7WebCore23ScaleTransformOperationD0Ev(a);
}

void TestBlendAndVtable() {
    auto* to = CreateScale3(3.0, 5.0, 1.0, OpType::Scale);

    auto* toId = static_cast<WebCore::ScaleTransformOperation*>(BlendScale(to, nullptr, 0.5, true));
    Require(Near(toId->m_x, 2.0) && Near(toId->m_y, 3.0) && Near(toId->m_z, 1.0) && toId->m_type == OpType::Scale);
    _ZN7WebCore23ScaleTransformOperationD0Ev(toId);

    auto* fromNull = static_cast<WebCore::ScaleTransformOperation*>(BlendScale(to, nullptr, 0.25, false));
    Require(Near(fromNull->m_x, 1.5) && Near(fromNull->m_y, 2.0) && Near(fromNull->m_z, 1.0) && fromNull->m_type == OpType::Scale);
    _ZN7WebCore23ScaleTransformOperationD0Ev(fromNull);

    auto* from3d = CreateScale3(1.0, 1.0, 5.0, OpType::Scale3D);
    auto* mixed = static_cast<WebCore::ScaleTransformOperation*>(BlendScale(to, from3d, 0.5, false));
    Require(mixed->m_type == OpType::Scale3D);
    Require(Near(mixed->m_x, 2.0) && Near(mixed->m_y, 3.0) && Near(mixed->m_z, 3.0));
    _ZN7WebCore23ScaleTransformOperationD0Ev(mixed);
    _ZN7WebCore23ScaleTransformOperationD0Ev(from3d);

    WebCore::TransformOperation foreign{};
    foreign.m_type = OpType::Rotate;
    const auto beforeRef = to->m_refCount;
    auto* samePtr = BlendScale(to, &foreign, 0.5, false);
    Require(samePtr == to && to->m_refCount == beforeRef + 1);
    to->deref();

    auto vtable = static_cast<const void* const*>(to->m_vptr);
    using PrimitiveTypeFn = OpType (APS5_VABI*)(const WebCore::ScaleTransformOperation*);
    using SelfOrCopyFn = WebCore::TransformOperation** (APS5_VABI*)(WebCore::TransformOperation**, WebCore::ScaleTransformOperation*, const WebCore::FloatSize&);
    auto primFn = reinterpret_cast<PrimitiveTypeFn>(const_cast<void*>(vtable[8]));
    Require(primFn(to) == OpType::Scale);
    auto selfOrCopyFn = reinterpret_cast<SelfOrCopyFn>(const_cast<void*>(vtable[3]));
    WebCore::TransformOperation* selfCopy = nullptr;
    auto** selfCopyRet = selfOrCopyFn(&selfCopy, to, WebCore::FloatSize{10.0f, 10.0f});
    Require(selfCopyRet == &selfCopy && selfCopy == to && to->m_refCount == 2);
    to->deref();
    to->deref();
}

void TestWtfRefSretAbi() {
    static_assert(!std::is_trivially_destructible_v<WTF::Ref<WebCore::ScaleTransformOperation>>);
    static_assert(!std::is_trivially_destructible_v<WTF::Ref<WebCore::TransformOperation>>);

    using Create2SretFn = WTF::Ref<WebCore::ScaleTransformOperation> (APS5_VABI*)(double, double, OpType);
    using Create3SretFn = WTF::Ref<WebCore::ScaleTransformOperation> (APS5_VABI*)(double, double, double, OpType);
    using CloneSretFn = WTF::Ref<WebCore::TransformOperation> (APS5_VABI*)(const WebCore::ScaleTransformOperation*);
    using BlendSretFn = WTF::Ref<WebCore::TransformOperation> (APS5_VABI*)(WebCore::ScaleTransformOperation*, const WebCore::TransformOperation*, double, bool);
    using SelfOrCopySretFn = WTF::Ref<WebCore::TransformOperation> (APS5_VABI*)(WebCore::ScaleTransformOperation*, const WebCore::FloatSize&);

    auto create2 = reinterpret_cast<Create2SretFn>(&_ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE);
    auto create3 = reinterpret_cast<Create3SretFn>(&_ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE);
    auto clone = reinterpret_cast<CloneSretFn>(&_ZNK7WebCore23ScaleTransformOperation5cloneEv);
    auto blend = reinterpret_cast<BlendSretFn>(&_ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb);

    auto ref2 = create2(2.0, 3.0, OpType::Scale);
    Require(ref2.get() != nullptr && ref2->m_x == 2.0 && ref2->m_y == 3.0 && ref2->m_z == 1.0 && ref2->m_type == OpType::Scale);

    auto ref3 = create3(4.0, 5.0, 6.0, OpType::Scale3D);
    Require(ref3.get() != nullptr && ref3->m_x == 4.0 && ref3->m_y == 5.0 && ref3->m_z == 6.0 && ref3->m_type == OpType::Scale3D);

    auto clonedRef = clone(ref3.get());
    Require(clonedRef.get() != nullptr && clonedRef.get() != ref3.get());
    auto* cloned = static_cast<WebCore::ScaleTransformOperation*>(clonedRef.get());
    Require(cloned->m_x == 4.0 && cloned->m_y == 5.0 && cloned->m_z == 6.0 && cloned->m_type == OpType::Scale3D);

    auto blendedRef = blend(ref3.get(), ref2.get(), 0.5, false);
    auto* blended = static_cast<WebCore::ScaleTransformOperation*>(blendedRef.get());
    Require(blended != nullptr && blended->m_type == OpType::Scale3D);
    Require(Near(blended->m_x, 3.0) && Near(blended->m_y, 4.0) && Near(blended->m_z, 3.5));

    auto vtable = static_cast<const void* const*>(ref3->m_vptr);
    auto selfOrCopy = reinterpret_cast<SelfOrCopySretFn>(const_cast<void*>(vtable[3]));
    {
        auto selfRef = selfOrCopy(ref3.get(), WebCore::FloatSize{10.0f, 20.0f});
        Require(selfRef.get() == ref3.get() && ref3->m_refCount == 2);
    }
    Require(ref3->m_refCount == 1);
}

void TestGuestPointers() {
    GuardedPages pages;
    auto* guardOp = reinterpret_cast<WebCore::ScaleTransformOperation*>(pages.Guard());
    auto* roOp = reinterpret_cast<WebCore::ScaleTransformOperation*>(pages.ReadOnly());
    auto* guardMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.Guard());
    auto* roMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.ReadOnly());
    auto* guardStream = reinterpret_cast<TextStream*>(pages.Guard());
    auto* roStream = reinterpret_cast<TextStream*>(pages.ReadOnly());
    auto* guardScaleOut = reinterpret_cast<WebCore::ScaleTransformOperation**>(pages.Guard());
    auto* roScaleOut = reinterpret_cast<WebCore::ScaleTransformOperation**>(pages.ReadOnly());
    auto* guardOpOut = reinterpret_cast<WebCore::TransformOperation**>(pages.Guard());
    auto* roOpOut = reinterpret_cast<WebCore::TransformOperation**>(pages.ReadOnly());

    WebCore::TransformationMatrix mat;
    const WebCore::FloatSize box{10.0f, 20.0f};
    TextStream stream = NewStream();

    auto* valid = CreateScale3(2.0, 3.0, 4.0, OpType::Scale3D);
    WebCore::TransformOperation* outOp = nullptr;

    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(nullptr, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(guardScaleOut, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(roScaleOut, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(nullptr, 1.0, 1.0, 1.0, OpType::Scale3D); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(guardScaleOut, 1.0, 1.0, 1.0, OpType::Scale3D); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(roScaleOut, 1.0, 1.0, 1.0, OpType::Scale3D); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(nullptr, 1.0, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(guardOp, 1.0, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(roOp, 1.0, 1.0, 1.0, OpType::Scale); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperationD1Ev(nullptr); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperationD2Ev(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation1xEv(nullptr); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation1xEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation1yEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation1zEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation10isIdentityEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5cloneEv(nullptr, valid); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5cloneEv(roOpOut, valid); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5cloneEv(&outOp, guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(guardOp, *valid); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(valid, *guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(guardOp, mat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(valid, *guardMat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(valid, *roMat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(guardOp, stream); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(valid, *guardStream); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(valid, *roStream); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(nullptr, valid, valid, 0.5, false); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(guardOpOut, valid, valid, 0.5, false); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(roOpOut, valid, valid, 0.5, false); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(&outOp, guardOp, valid, 0.5, false); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(&outOp, valid, guardOp, 0.5, false); }));

    auto vtable = static_cast<const void* const*>(valid->m_vptr);
    using SelfOrCopyFn = WebCore::TransformOperation** (APS5_VABI*)(WebCore::TransformOperation**, WebCore::ScaleTransformOperation*, const WebCore::FloatSize&);
    auto selfOrCopyFn = reinterpret_cast<SelfOrCopyFn>(const_cast<void*>(vtable[3]));
    const auto beforeRef = valid->m_refCount;
    Require(ThrowsGuestFault([&] { selfOrCopyFn(nullptr, valid, box); }));
    Require(ThrowsGuestFault([&] { selfOrCopyFn(roOpOut, valid, box); }));
    Require(valid->m_refCount == beforeRef);

    WebCore::TransformOperation foreign{};
    foreign.m_type = OpType::Translate;
    Require(ThrowsGuestFault([&] { _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(&outOp, roOp, &foreign, 0.5, false); }));

    _ZN7WebCore23ScaleTransformOperationD0Ev(valid);
}

}  // namespace

int main() {
    TestMatrixScale3d();
    TestConstructorsAndCreate();
    TestQueriesAndApply();
    TestCloneEqualityDump();
    TestBlendAndVtable();
    TestWtfRefSretAbi();
    TestGuestPointers();
    return 0;
}
