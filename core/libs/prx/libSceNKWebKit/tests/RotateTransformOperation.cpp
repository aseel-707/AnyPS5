#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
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
        std::fprintf(stderr, "RotateTransformOperation check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

bool Near(double a, double b, double eps = 1.0e-6) {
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

void TestMatrixRotate3d() {
    WebCore::TransformationMatrix matZ;
    auto* ret = _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&matZ, 0.0, 0.0, 1.0, 90.0);
    Require(ret == &matZ);
    Require(Near(matZ.m_matrix[0][0], 0.0) && Near(matZ.m_matrix[0][1], 1.0));
    Require(Near(matZ.m_matrix[1][0], -1.0) && Near(matZ.m_matrix[1][1], 0.0));
    Require(Near(matZ.m_matrix[2][2], 1.0));

    WebCore::TransformationMatrix matX;
    _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&matX, 2.0, 0.0, 0.0, 90.0);
    Require(Near(matX.m_matrix[0][0], 1.0));
    Require(Near(matX.m_matrix[1][1], 0.0) && Near(matX.m_matrix[1][2], 1.0));
    Require(Near(matX.m_matrix[2][1], -1.0) && Near(matX.m_matrix[2][2], 0.0));

    WebCore::TransformationMatrix matY;
    _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&matY, 0.0, 1.0, 0.0, 90.0);
    Require(Near(matY.m_matrix[0][0], 0.0) && Near(matY.m_matrix[0][2], -1.0));
    Require(Near(matY.m_matrix[1][1], 1.0));
    Require(Near(matY.m_matrix[2][0], 1.0) && Near(matY.m_matrix[2][2], 0.0));

    WebCore::TransformationMatrix matArb;
    _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&matArb, 1.0, 1.0, 1.0, 120.0);
    Require(Near(matArb.m_matrix[0][1], 1.0) && Near(matArb.m_matrix[1][2], 1.0) && Near(matArb.m_matrix[2][0], 1.0));

    WebCore::TransformationMatrix matZero;
    _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&matZero, 0.0, 0.0, 0.0, 45.0);
    Require(Near(matZero.m_matrix[0][0], 1.0) && Near(matZero.m_matrix[1][1], 1.0) && Near(matZero.m_matrix[2][2], 1.0));

    GuardedPages pages;
    auto* guardMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.Guard());
    auto* roMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.ReadOnly());
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix8rotate3dEdddd(nullptr, 0.0, 0.0, 1.0, 45.0); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix8rotate3dEdddd(guardMat, 0.0, 0.0, 1.0, 45.0); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore20TransformationMatrix8rotate3dEdddd(roMat, 0.0, 0.0, 1.0, 45.0); }));
}

void TestConstructorsAndCreate() {
    WebCore::RotateTransformOperation op{};
    _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(&op, 1.0, 2.0, 3.0, 45.0, OpType::Rotate3D);
    Require(op.m_vptr != nullptr);
    Require(op.m_refCount == 1);
    Require(op.m_type == OpType::Rotate3D);
    Require(_ZNK7WebCore24RotateTransformOperation1xEv(&op) == 1.0);
    Require(_ZNK7WebCore24RotateTransformOperation1yEv(&op) == 2.0);
    Require(_ZNK7WebCore24RotateTransformOperation1zEv(&op) == 3.0);
    Require(_ZNK7WebCore24RotateTransformOperation5angleEv(&op) == 45.0);
    _ZN7WebCore24RotateTransformOperationD1Ev(&op);

    WebCore::RotateTransformOperation op2{};
    _ZN7WebCore24RotateTransformOperationC2EddddNS_18TransformOperation13OperationTypeE(&op2, 0.0, 0.0, 1.0, 30.0, OpType::Rotate);
    Require(op2.m_type == OpType::Rotate && op2.m_angle == 30.0);
    _ZN7WebCore24RotateTransformOperationD2Ev(&op2);

    auto ref1 = _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(60.0, OpType::Rotate);
    auto* r1 = static_cast<WebCore::RotateTransformOperation*>(ref1.m_ptr);
    Require(r1->m_x == 0.0 && r1->m_y == 0.0 && r1->m_z == 1.0 && r1->m_angle == 60.0 && r1->m_type == OpType::Rotate);
    _ZN7WebCore24RotateTransformOperationD0Ev(r1);

    auto ref4 = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(1.0, 0.0, 0.0, 90.0, OpType::RotateX);
    auto* r4 = static_cast<WebCore::RotateTransformOperation*>(ref4.m_ptr);
    Require(r4->m_x == 1.0 && r4->m_y == 0.0 && r4->m_z == 0.0 && r4->m_angle == 90.0 && r4->m_type == OpType::RotateX);
    _ZN7WebCore24RotateTransformOperationD0Ev(r4);

    Require(ThrowsInvalid([&] {
        _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(45.0, OpType::Scale);
    }));
    Require(ThrowsInvalid([&] {
        _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 45.0, OpType::Translate);
    }));
    Require(ThrowsInvalid([&] {
        WebCore::RotateTransformOperation bad{};
        _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(&bad, 0.0, 0.0, 1.0, 45.0, OpType::Skew);
    }));
}

void TestQueriesAndApply() {
    auto idRef = _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(0.0, OpType::Rotate);
    auto* id = static_cast<WebCore::RotateTransformOperation*>(idRef.m_ptr);
    Require(_ZNK7WebCore24RotateTransformOperation10isIdentityEv(id));
    Require(!_ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv(id));
    Require(_ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(id));
    _ZN7WebCore24RotateTransformOperationD0Ev(id);

    auto r3Ref = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 1.0, 0.0, 90.0, OpType::RotateY);
    auto* r3 = static_cast<WebCore::RotateTransformOperation*>(r3Ref.m_ptr);
    Require(!_ZNK7WebCore24RotateTransformOperation10isIdentityEv(r3));
    Require(_ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv(r3));
    Require(!_ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(r3));

    WebCore::TransformationMatrix mat;
    const WebCore::FloatSize box{100.0f, 200.0f};
    Require(!_ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(r3, mat, box));
    Require(Near(mat.m_matrix[0][0], 0.0) && Near(mat.m_matrix[0][2], -1.0));
    Require(Near(mat.m_matrix[2][0], 1.0) && Near(mat.m_matrix[2][2], 0.0));
    _ZN7WebCore24RotateTransformOperationD0Ev(r3);
}

void TestCloneEqualityDump() {
    auto aRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 45.5, OpType::Rotate);
    auto* a = static_cast<WebCore::RotateTransformOperation*>(aRef.m_ptr);
    auto cloneRef = _ZNK7WebCore24RotateTransformOperation5cloneEv(a);
    auto* cloned = static_cast<WebCore::RotateTransformOperation*>(cloneRef.m_ptr);
    Require(cloned != a);
    Require(_ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(a, *cloned));

    auto diffTypeRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 45.5, OpType::RotateZ);
    auto* diffType = static_cast<WebCore::RotateTransformOperation*>(diffTypeRef.m_ptr);
    Require(!_ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(a, *diffType));

    auto diffAngleRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 90.0, OpType::Rotate);
    auto* diffAngle = static_cast<WebCore::RotateTransformOperation*>(diffAngleRef.m_ptr);
    Require(!_ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(a, *diffAngle));

    TextStream stream = NewStream();
    _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(a, stream);
    Require(Release(stream) == "rotate(0, 0, 1, 45.50deg)");

    _ZN7WebCore24RotateTransformOperationD0Ev(diffAngle);
    _ZN7WebCore24RotateTransformOperationD0Ev(diffType);
    _ZN7WebCore24RotateTransformOperationD0Ev(cloned);
    _ZN7WebCore24RotateTransformOperationD0Ev(a);
}

void TestBlendAndVtable() {
    auto toRef = _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(90.0, OpType::Rotate);
    auto* to = static_cast<WebCore::RotateTransformOperation*>(toRef.m_ptr);

    auto toIdRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(to, nullptr, 0.25, true);
    auto* toId = static_cast<WebCore::RotateTransformOperation*>(toIdRef.m_ptr);
    Require(Near(toId->m_angle, 67.5) && toId->m_type == OpType::Rotate);
    _ZN7WebCore24RotateTransformOperationD0Ev(toId);

    auto fromNullRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(to, nullptr, 0.5, false);
    auto* fromNull = static_cast<WebCore::RotateTransformOperation*>(fromNullRef.m_ptr);
    Require(Near(fromNull->m_angle, 45.0) && fromNull->m_type == OpType::Rotate);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromNull);

    auto fromSameRef = _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(30.0, OpType::Rotate);
    auto* fromSame = static_cast<WebCore::RotateTransformOperation*>(fromSameRef.m_ptr);
    auto linearRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(to, fromSame, 0.5, false);
    auto* linear = static_cast<WebCore::RotateTransformOperation*>(linearRef.m_ptr);
    Require(Near(linear->m_angle, 60.0) && linear->m_type == OpType::Rotate);
    _ZN7WebCore24RotateTransformOperationD0Ev(linear);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromSame);

    auto fromOppRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(-1.0, 0.0, 0.0, 30.0, OpType::Rotate3D);
    auto toPosRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(1.0, 0.0, 0.0, 90.0, OpType::Rotate3D);
    auto* fromOpp = static_cast<WebCore::RotateTransformOperation*>(fromOppRef.m_ptr);
    auto* toPos = static_cast<WebCore::RotateTransformOperation*>(toPosRef.m_ptr);
    auto oppRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toPos, fromOpp, 0.5, false);
    auto* opp = static_cast<WebCore::RotateTransformOperation*>(oppRef.m_ptr);
    Require(Near(opp->m_x, 1.0) && Near(opp->m_angle, 30.0));
    _ZN7WebCore24RotateTransformOperationD0Ev(opp);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromOpp);

    auto fromYRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 1.0, 0.0, 90.0, OpType::RotateY);
    auto* fromY = static_cast<WebCore::RotateTransformOperation*>(fromYRef.m_ptr);
    auto slerpMidRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toPos, fromY, 0.5, false);
    auto* slerpMid = static_cast<WebCore::RotateTransformOperation*>(slerpMidRef.m_ptr);
    Require(slerpMid->m_type == OpType::Rotate3D);
    Require(Near(slerpMid->m_x, slerpMid->m_y, 1.0e-5) && Near(slerpMid->m_z, 0.0, 1.0e-5));
    Require(slerpMid->m_angle > 60.0 && slerpMid->m_angle < 80.0);
    _ZN7WebCore24RotateTransformOperationD0Ev(slerpMid);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromY);
    _ZN7WebCore24RotateTransformOperationD0Ev(toPos);

    auto fromPosZRef = _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(30.0, OpType::Rotate);
    auto toNegZRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, -1.0, 90.0, OpType::Rotate3D);
    auto* fromPosZ = static_cast<WebCore::RotateTransformOperation*>(fromPosZRef.m_ptr);
    auto* toNegZ = static_cast<WebCore::RotateTransformOperation*>(toNegZRef.m_ptr);
    auto negZEndRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toNegZ, fromPosZ, 1.0, false);
    auto* negZEnd = static_cast<WebCore::RotateTransformOperation*>(negZEndRef.m_ptr);
    Require(negZEnd->m_type == OpType::Rotate);
    Require(Near(negZEnd->m_x, 0.0) && Near(negZEnd->m_y, 0.0) && Near(negZEnd->m_z, 1.0) && Near(negZEnd->m_angle, -90.0));
    WebCore::TransformationMatrix matBlended;
    WebCore::TransformationMatrix matDest;
    const WebCore::FloatSize box{10.0f, 10.0f};
    _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(negZEnd, matBlended, box);
    _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(toNegZ, matDest, box);
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            Require(Near(matBlended.m_matrix[row][col], matDest.m_matrix[row][col]));
        }
    }
    auto negZMidRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toNegZ, fromPosZ, 0.5, false);
    auto* negZMid = static_cast<WebCore::RotateTransformOperation*>(negZMidRef.m_ptr);
    Require(negZMid->m_type == OpType::Rotate && Near(negZMid->m_angle, -30.0));
    _ZN7WebCore24RotateTransformOperationD0Ev(negZMid);
    _ZN7WebCore24RotateTransformOperationD0Ev(negZEnd);
    _ZN7WebCore24RotateTransformOperationD0Ev(toNegZ);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromPosZ);

    const double maxFinite = std::numeric_limits<double>::max();
    auto fromLargeRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(maxFinite, maxFinite, 0.0, 90.0, OpType::Rotate3D);
    auto fromUnitDiagRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(1.0, 1.0, 0.0, 90.0, OpType::Rotate3D);
    auto toZ3dRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 90.0, OpType::Rotate3D);
    auto* fromLarge = static_cast<WebCore::RotateTransformOperation*>(fromLargeRef.m_ptr);
    auto* fromUnitDiag = static_cast<WebCore::RotateTransformOperation*>(fromUnitDiagRef.m_ptr);
    auto* toZ3d = static_cast<WebCore::RotateTransformOperation*>(toZ3dRef.m_ptr);
    auto largeBlendRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toZ3d, fromLarge, 0.5, false);
    auto unitBlendRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toZ3d, fromUnitDiag, 0.5, false);
    auto* largeBlend = static_cast<WebCore::RotateTransformOperation*>(largeBlendRef.m_ptr);
    auto* unitBlend = static_cast<WebCore::RotateTransformOperation*>(unitBlendRef.m_ptr);
    Require(largeBlend->m_x > 0.1 && largeBlend->m_y > 0.1 && largeBlend->m_z > 0.1);
    Require(Near(largeBlend->m_x, unitBlend->m_x) && Near(largeBlend->m_y, unitBlend->m_y) && Near(largeBlend->m_z, unitBlend->m_z));
    Require(Near(largeBlend->m_angle, unitBlend->m_angle));
    _ZN7WebCore24RotateTransformOperationD0Ev(unitBlend);
    _ZN7WebCore24RotateTransformOperationD0Ev(largeBlend);
    _ZN7WebCore24RotateTransformOperationD0Ev(toZ3d);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromUnitDiag);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromLarge);

    auto fromXRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(1.0, 0.0, 0.0, 90.0, OpType::Rotate3D);
    auto toNearXRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(1.0, 0.001, 0.0, 90.0, OpType::Rotate3D);
    auto toNearOppXRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(-1.0, 0.001, 0.0, 90.0, OpType::Rotate3D);
    auto* fromX = static_cast<WebCore::RotateTransformOperation*>(fromXRef.m_ptr);
    auto* toNearX = static_cast<WebCore::RotateTransformOperation*>(toNearXRef.m_ptr);
    auto* toNearOppX = static_cast<WebCore::RotateTransformOperation*>(toNearOppXRef.m_ptr);
    auto nearStartRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toNearX, fromX, 0.0, false);
    auto* nearStart = static_cast<WebCore::RotateTransformOperation*>(nearStartRef.m_ptr);
    Require(Near(nearStart->m_x, 1.0, 1.0e-9) && Near(nearStart->m_y, 0.0, 1.0e-9) && Near(nearStart->m_z, 0.0, 1.0e-9));
    Require(Near(nearStart->m_angle, 90.0));
    auto nearOppStartRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(toNearOppX, fromX, 0.0, false);
    auto* nearOppStart = static_cast<WebCore::RotateTransformOperation*>(nearOppStartRef.m_ptr);
    Require(Near(nearOppStart->m_x, 1.0, 1.0e-9) && Near(nearOppStart->m_y, 0.0, 1.0e-9) && Near(nearOppStart->m_z, 0.0, 1.0e-9));
    Require(Near(nearOppStart->m_angle, 90.0));
    _ZN7WebCore24RotateTransformOperationD0Ev(nearOppStart);
    _ZN7WebCore24RotateTransformOperationD0Ev(nearStart);
    _ZN7WebCore24RotateTransformOperationD0Ev(toNearOppX);
    _ZN7WebCore24RotateTransformOperationD0Ev(toNearX);
    _ZN7WebCore24RotateTransformOperationD0Ev(fromX);

    WebCore::TransformOperation foreign{};
    foreign.m_type = OpType::Scale;
    const auto beforeRef = to->m_refCount;
    auto sameRef = _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(to, &foreign, 0.5, false);
    Require(sameRef.m_ptr == to && to->m_refCount == beforeRef + 1);
    to->deref();

    auto vtable = static_cast<const void* const*>(to->m_vptr);
    using PrimitiveTypeFn = OpType (APS5_VABI*)(const WebCore::RotateTransformOperation*);
    using SelfOrCopyFn = WebCore::TransformOperationRef (APS5_VABI*)(WebCore::RotateTransformOperation*, const WebCore::FloatSize&);
    auto primFn = reinterpret_cast<PrimitiveTypeFn>(const_cast<void*>(vtable[8]));
    Require(primFn(to) == OpType::Rotate);
    auto selfOrCopyFn = reinterpret_cast<SelfOrCopyFn>(const_cast<void*>(vtable[3]));
    auto selfCopy = selfOrCopyFn(to, WebCore::FloatSize{10.0f, 10.0f});
    Require(selfCopy.m_ptr == to && to->m_refCount == 2);
    to->deref();
    to->deref();
}

void TestGuestPointers() {
    GuardedPages pages;
    auto* guardOp = reinterpret_cast<WebCore::RotateTransformOperation*>(pages.Guard());
    auto* roOp = reinterpret_cast<WebCore::RotateTransformOperation*>(pages.ReadOnly());
    auto* guardMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.Guard());
    auto* roMat = reinterpret_cast<WebCore::TransformationMatrix*>(pages.ReadOnly());
    auto* guardStream = reinterpret_cast<TextStream*>(pages.Guard());
    auto* roStream = reinterpret_cast<TextStream*>(pages.ReadOnly());

    WebCore::TransformationMatrix mat;
    const WebCore::FloatSize box{10.0f, 20.0f};
    TextStream stream = NewStream();

    auto validRef = _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(0.0, 0.0, 1.0, 45.0, OpType::Rotate);
    auto* valid = static_cast<WebCore::RotateTransformOperation*>(validRef.m_ptr);

    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(nullptr, 0.0, 0.0, 1.0, 45.0, OpType::Rotate); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(guardOp, 0.0, 0.0, 1.0, 45.0, OpType::Rotate); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(roOp, 0.0, 0.0, 1.0, 45.0, OpType::Rotate); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperationD1Ev(nullptr); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperationD2Ev(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation1xEv(nullptr); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation1xEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation1yEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation1zEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation5angleEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation10isIdentityEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation5cloneEv(guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(guardOp, *valid); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(valid, *guardOp); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(guardOp, mat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(valid, *guardMat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(valid, *roMat, box); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(guardOp, stream); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(valid, *guardStream); }));
    Require(ThrowsGuestFault([&] { _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(valid, *roStream); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(guardOp, valid, 0.5, false); }));
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(valid, guardOp, 0.5, false); }));

    WebCore::TransformOperation foreign{};
    foreign.m_type = OpType::Translate;
    Require(ThrowsGuestFault([&] { _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(roOp, &foreign, 0.5, false); }));

    _ZN7WebCore24RotateTransformOperationD0Ev(valid);
}

}  // namespace

int main() {
    TestMatrixRotate3d();
    TestConstructorsAndCreate();
    TestQueriesAndApply();
    TestCloneEqualityDump();
    TestBlendAndVtable();
    TestGuestPointers();
    return 0;
}
