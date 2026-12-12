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
using WebCore::FloatSize;
using WebCore::Matrix3DTransformOperation;
using WebCore::MatrixTransformOperation;
using WebCore::MatrixTransformOperationRef;
using WebCore::TransformationMatrix;
using WebCore::TransformOperation;

void Check(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "MatrixTransformOperation check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

bool Near(double a, double b, double eps = 1e-6) {
    return std::fabs(a - b) <= eps;
}

bool MatrixNear(const TransformationMatrix& a, const TransformationMatrix& b, double eps = 1e-6) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!Near(a.m_matrix[r][c], b.m_matrix[r][c], eps))
                return false;
        }
    }
    return true;
}

template<typename Function>
bool ThrowsFault(Function function) {
    try {
        function();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

TransformationMatrix Make2D(double a, double b, double c, double d, double e, double f) {
    TransformationMatrix m;
    m.m_matrix[0][0] = a;
    m.m_matrix[0][1] = b;
    m.m_matrix[1][0] = c;
    m.m_matrix[1][1] = d;
    m.m_matrix[3][0] = e;
    m.m_matrix[3][1] = f;
    return m;
}

std::string ReadStreamText(const TextStream& stream) {
    if (stream.text.length <= 0)
        return {};
    if (stream.text.is8Bit && stream.text.characters8)
        return std::string(reinterpret_cast<const char*>(stream.text.characters8), static_cast<std::size_t>(stream.text.length));
    if (stream.text.string.impl && stream.text.string.impl->length && stream.text.string.impl->data)
        return std::string(reinterpret_cast<const char*>(stream.text.string.impl->data), stream.text.string.impl->length);
    return {};
}

void InitTextStream(TextStream& stream) {
    std::memset(&stream, 0, sizeof(stream));
    stream.text.is8Bit = true;
    stream.multiLineMode = true;
}

void ReleaseTextStream(TextStream& stream) {
    if (stream.text.buffer) {
        if (--stream.text.buffer->refCount == 0)
            _ZN3WTF8fastFreeEPv(stream.text.buffer);
        stream.text.buffer = nullptr;
    }
    if (stream.text.string.impl) {
        if (--stream.text.string.impl->refCount == 0)
            _ZN3WTF8fastFreeEPv(stream.text.string.impl);
        stream.text.string.impl = nullptr;
    }
    stream.text.characters8 = nullptr;
    stream.text.length = 0;
}

void TestMatrix2DLifecycleAndQueries() {
    auto id = _ZN7WebCore24MatrixTransformOperation6createEdddddd(1.0, 0.0, 0.0, 1.0, 0.0, 0.0);
    Require(static_cast<bool>(id));
    Require(id->m_refCount == 1);
    Require(id->m_type == static_cast<std::uint8_t>(OpType::Matrix));
    Require(id->m_vptr != nullptr);
    Require(_ZNK7WebCore24MatrixTransformOperation10isIdentityEv(id.get()));
    Require(!_ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(id.get()));

    TransformationMatrix src = Make2D(2.0, 0.5, -0.5, 3.0, 10.0, -20.0);
    src.m_matrix[2][3] = 0.25;
    auto fromMat = _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(src);
    Require(static_cast<bool>(fromMat));
    Require(fromMat->m_a == 2.0 && fromMat->m_b == 0.5 && fromMat->m_c == -0.5);
    Require(fromMat->m_d == 3.0 && fromMat->m_e == 10.0 && fromMat->m_f == -20.0);
    Require(!_ZNK7WebCore24MatrixTransformOperation10isIdentityEv(fromMat.get()));
    Require(_ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(fromMat.get()));

    TransformationMatrix roundTrip = _ZNK7WebCore24MatrixTransformOperation6matrixEv(fromMat.get());
    Require(MatrixNear(roundTrip, Make2D(2.0, 0.5, -0.5, 3.0, 10.0, -20.0)));

    MatrixTransformOperation stackC1{};
    _ZN7WebCore24MatrixTransformOperationC1Edddddd(&stackC1, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0);
    Require(stackC1.m_refCount == 1 && stackC1.m_type == static_cast<std::uint8_t>(OpType::Matrix));
    Require(stackC1.m_a == 1.0 && stackC1.m_f == 6.0);
    _ZN7WebCore24MatrixTransformOperationD1Ev(&stackC1);

    MatrixTransformOperation stackC2{};
    _ZN7WebCore24MatrixTransformOperationC2Edddddd(&stackC2, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackC1, *reinterpret_cast<const TransformOperation*>(&stackC2)));
    _ZN7WebCore24MatrixTransformOperationD2Ev(&stackC2);

    MatrixTransformOperation stackMatC1{};
    _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(&stackMatC1, src);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackMatC1, *reinterpret_cast<const TransformOperation*>(fromMat.get())));

    MatrixTransformOperation stackMatC2{};
    _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(&stackMatC2, src);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackMatC1, *reinterpret_cast<const TransformOperation*>(&stackMatC2)));

    auto cloned = _ZNK7WebCore24MatrixTransformOperation5cloneEv(fromMat.get());
    Require(static_cast<bool>(cloned));
    Require(cloned.get() != reinterpret_cast<TransformOperation*>(fromMat.get()));
    Require(cloned->m_refCount == 1);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(fromMat.get(), *cloned));

    TransformOperation otherType{};
    otherType.m_type = OpType::Matrix3D;
    Require(!_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(fromMat.get(), otherType));

    auto nanOp = _ZN7WebCore24MatrixTransformOperation6createEdddddd(
        std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0, 1.0, 0.0, 0.0);
    Require(!_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        nanOp.get(), *reinterpret_cast<const TransformOperation*>(nanOp.get())));
}

void TestMatrix2DApplyAndDump() {
    auto op = _ZN7WebCore24MatrixTransformOperation6createEdddddd(2.0, 0.0, 0.0, 3.0, 10.0, 20.0);
    TransformationMatrix target = Make2D(1.0, 0.0, 0.0, 1.0, 5.0, 7.0);
    FloatSize box{100.0f, 200.0f};
    Require(!_ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op.get(), target, box));
    Require(MatrixNear(target, Make2D(2.0, 0.0, 0.0, 3.0, 15.0, 27.0)));

    TextStream stream;
    InitTextStream(stream);
    stream.formattingFlags = 0;
    _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op.get(), stream);
    Require(ReadStreamText(stream) == "matrix(2, 0, 0, 3, 10, 20)");
    Require(stream.formattingFlags == 0);
    ReleaseTextStream(stream);

    auto frac = _ZN7WebCore24MatrixTransformOperation6createEdddddd(1.5, 0.25, -0.5, 2.0, 3.75, 4.0);
    InitTextStream(stream);
    _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(frac.get(), stream);
    Require(ReadStreamText(stream) == "matrix(1.50, 0.25, -0.50, 2, 3.75, 4)");
    ReleaseTextStream(stream);
}

void TestMatrix2DBlend() {
    auto from = _ZN7WebCore24MatrixTransformOperation6createEdddddd(1.0, 0.0, 0.0, 1.0, 10.0, 20.0);
    auto to = _ZN7WebCore24MatrixTransformOperation6createEdddddd(3.0, 0.0, 0.0, 5.0, 30.0, 60.0);

    auto mid = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        to.get(), reinterpret_cast<const TransformOperation*>(from.get()), 0.5, false);
    Require(static_cast<bool>(mid));
    auto* midMat = reinterpret_cast<MatrixTransformOperation*>(mid.get());
    Require(Near(midMat->m_a, 2.0) && Near(midMat->m_b, 0.0) && Near(midMat->m_c, 0.0)
        && Near(midMat->m_d, 3.0) && Near(midMat->m_e, 20.0) && Near(midMat->m_f, 40.0));

    auto fromNull = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        to.get(), nullptr, 0.5, false);
    auto* fromNullMat = reinterpret_cast<MatrixTransformOperation*>(fromNull.get());
    Require(Near(fromNullMat->m_a, 2.0) && Near(fromNullMat->m_d, 3.0)
        && Near(fromNullMat->m_e, 15.0) && Near(fromNullMat->m_f, 30.0));

    auto toId = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        to.get(), nullptr, 1.0, true);
    auto* toIdMat = reinterpret_cast<MatrixTransformOperation*>(toId.get());
    Require(Near(toIdMat->m_a, 1.0) && Near(toIdMat->m_b, 0.0) && Near(toIdMat->m_c, 0.0)
        && Near(toIdMat->m_d, 1.0) && Near(toIdMat->m_e, 0.0) && Near(toIdMat->m_f, 0.0));

    TransformationMatrix rot90;
    _ZN7WebCore20TransformationMatrix6rotateEd(&rot90, 90.0);
    auto rotOp = _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(rot90);
    auto rotHalf = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        rotOp.get(), nullptr, 0.5, false);
    TransformationMatrix expected45;
    _ZN7WebCore20TransformationMatrix6rotateEd(&expected45, 45.0);
    Require(MatrixNear(_ZNK7WebCore24MatrixTransformOperation6matrixEv(
        reinterpret_cast<const MatrixTransformOperation*>(rotHalf.get())), expected45, 1e-5));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Translate;
    Require(to->m_refCount == 1);
    {
        auto same = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
            to.get(), &mismatch, 0.5, false);
        Require(same.get() == reinterpret_cast<TransformOperation*>(to.get()));
        Require(to->m_refCount == 2);
    }
    Require(to->m_refCount == 1);

    auto singular = _ZN7WebCore24MatrixTransformOperation6createEdddddd(0.0, 0.0, 0.0, 0.0, 5.0, 6.0);
    auto discLo = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        to.get(), reinterpret_cast<const TransformOperation*>(singular.get()), 0.25, false);
    auto* discLoMat = reinterpret_cast<MatrixTransformOperation*>(discLo.get());
    Require(discLoMat->m_a == 0.0 && discLoMat->m_e == 5.0 && discLoMat->m_f == 6.0);

    auto discHi = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        to.get(), reinterpret_cast<const TransformOperation*>(singular.get()), 0.75, false);
    auto* discHiMat = reinterpret_cast<MatrixTransformOperation*>(discHi.get());
    Require(discHiMat->m_a == 3.0 && discHiMat->m_e == 30.0 && discHiMat->m_f == 60.0);

    auto sheared = _ZN7WebCore24MatrixTransformOperation6createEdddddd(0.0, 1.0, -3.0, 4.0, 12.5, -7.25);
    auto shearedSelf = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        sheared.get(), reinterpret_cast<const TransformOperation*>(sheared.get()), 0.5, false);
    auto* shearedSelfMat = reinterpret_cast<MatrixTransformOperation*>(shearedSelf.get());
    Require(Near(shearedSelfMat->m_a, 0.0) && Near(shearedSelfMat->m_b, 1.0)
        && Near(shearedSelfMat->m_c, -3.0) && Near(shearedSelfMat->m_d, 4.0)
        && Near(shearedSelfMat->m_e, 12.5) && Near(shearedSelfMat->m_f, -7.25));

    auto tinyScale = _ZN7WebCore24MatrixTransformOperation6createEdddddd(1e-13, 0.0, 0.0, 1.0, 0.0, 0.0);
    auto tinyBlend = _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        tinyScale.get(), nullptr, 0.25, false);
    auto* tinyBlendMat = reinterpret_cast<MatrixTransformOperation*>(tinyBlend.get());
    Require(Near(tinyBlendMat->m_a, 0.75) && Near(tinyBlendMat->m_d, 1.0));
}

void TestMatrix3DLifecycleAndQueries() {
    TransformationMatrix idMat;
    auto id = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(idMat);
    Require(static_cast<bool>(id));
    Require(id->m_refCount == 1);
    Require(id->m_type == OpType::Matrix3D);
    Require(id->m_vptr != nullptr);
    Require(_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(id.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(id.get()));
    Require(!_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(id.get()));

    TransformationMatrix affine = Make2D(2.0, 0.0, 0.0, 3.0, 4.0, 5.0);
    auto op2d = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(affine);
    Require(!_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(op2d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(op2d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(op2d.get()));
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(op2d.get()), affine));

    TransformationMatrix mat3d;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&mat3d, 10.0, 20.0, 30.0);
    auto op3d = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(mat3d);
    Require(!_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(op3d.get()));
    Require(!_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(op3d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(op3d.get()));
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(op3d.get()), mat3d));

    Matrix3DTransformOperation stackC1{};
    _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&stackC1, mat3d);
    Matrix3DTransformOperation stackC2{};
    _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(&stackC2, mat3d);
    Require(_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(&stackC1, stackC2));
    _ZN7WebCore26Matrix3DTransformOperationD1Ev(&stackC1);
    _ZN7WebCore26Matrix3DTransformOperationD2Ev(&stackC2);

    auto cloned = _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(op3d.get());
    Require(static_cast<bool>(cloned));
    Require(cloned.get() != op3d.get());
    Require(cloned->m_refCount == 1);
    Require(_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(op3d.get(), *cloned));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Matrix;
    Require(!_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(op3d.get(), mismatch));

    TransformationMatrix target;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&target, 1.0, 2.0, 3.0);
    FloatSize box{50.0f, 60.0f};
    Require(!_ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op3d.get(), target, box));
    TransformationMatrix expectedApplied;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&expectedApplied, 11.0, 22.0, 33.0);
    Require(MatrixNear(target, expectedApplied));

    TextStream stream;
    InitTextStream(stream);
    _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(id.get(), stream);
    const std::string dumped = ReadStreamText(stream);
    Require(dumped.rfind("matrix3d(", 0) == 0);
    Require(dumped.back() == ')');
    Require(dumped.find("[1.00 0.00 0.00 0.00]") != std::string::npos);
    ReleaseTextStream(stream);
}

void TestMatrix3DBlend() {
    TransformationMatrix tFrom;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&tFrom, 10.0, 20.0, 30.0);
    TransformationMatrix tTo;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&tTo, 50.0, 60.0, 70.0);
    auto fromOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(tFrom);
    auto toOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(tTo);

    auto mid = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        toOp.get(), fromOp.get(), 0.5, false);
    TransformationMatrix expectedMid;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&expectedMid, 30.0, 40.0, 50.0);
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
        static_cast<const Matrix3DTransformOperation*>(mid.get())), expectedMid, 1e-5));

    for (int axis = 0; axis < 3; ++axis) {
        TransformationMatrix rot90;
        TransformationMatrix rot45;
        const double rx90 = axis == 0 ? 90.0 : 0.0;
        const double ry90 = axis == 1 ? 90.0 : 0.0;
        const double rz90 = axis == 2 ? 90.0 : 0.0;
        _ZN7WebCore20TransformationMatrix8rotate3dEddd(&rot90, rx90, ry90, rz90);
        _ZN7WebCore20TransformationMatrix8rotate3dEddd(&rot45, rx90 * 0.5, ry90 * 0.5, rz90 * 0.5);
        auto rotOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(rot90);
        auto blended = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
            rotOp.get(), nullptr, 0.5, false);
        Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
            static_cast<const Matrix3DTransformOperation*>(blended.get())), rot45, 1e-5));
    }

    TransformationMatrix persp;
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&persp, 500.0);
    auto perspOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(persp);
    auto perspMid = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        perspOp.get(), nullptr, 0.5, false);
    TransformationMatrix expectedPersp;
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&expectedPersp, 1000.0);
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
        static_cast<const Matrix3DTransformOperation*>(perspMid.get())), expectedPersp, 1e-5));

    auto toId = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        toOp.get(), nullptr, 1.0, true);
    Require(_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(
        static_cast<const Matrix3DTransformOperation*>(toId.get())));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Scale3D;
    Require(toOp->m_refCount == 1);
    {
        auto same = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
            toOp.get(), &mismatch, 0.5, false);
        Require(same.get() == toOp.get());
        Require(toOp->m_refCount == 2);
    }
    Require(toOp->m_refCount == 1);

    TransformationMatrix singular;
    std::memset(&singular, 0, sizeof(singular));
    auto singOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(singular);
    auto discLo = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        toOp.get(), singOp.get(), 0.25, false);
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
        static_cast<const Matrix3DTransformOperation*>(discLo.get())), singular));
    auto discHi = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        toOp.get(), singOp.get(), 0.75, false);
    Require(MatrixNear(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
        static_cast<const Matrix3DTransformOperation*>(discHi.get())), tTo));

    TransformationMatrix tiny3d;
    tiny3d.m_matrix[0][0] = 1e-13;
    tiny3d.m_matrix[3][2] = 20.0;
    auto tiny3dOp = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(tiny3d);
    auto tiny3dBlend = _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        tiny3dOp.get(), nullptr, 0.25, false);
    TransformationMatrix tiny3dOut = _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(
        static_cast<const Matrix3DTransformOperation*>(tiny3dBlend.get()));
    Require(Near(tiny3dOut.m_matrix[0][0], 0.75) && Near(tiny3dOut.m_matrix[3][2], 5.0));
}

void TestSretAbiAndVtables() {
    using Create2DSret = MatrixTransformOperation** (APS5_VABI*)(MatrixTransformOperation**, double, double, double, double, double, double);
    using Clone2DSret = TransformOperation** (APS5_VABI*)(TransformOperation**, const MatrixTransformOperation*);
    using Blend2DSret = TransformOperation** (APS5_VABI*)(TransformOperation**, MatrixTransformOperation*, const TransformOperation*, double, bool);
    using Create3DSret = Matrix3DTransformOperation** (APS5_VABI*)(Matrix3DTransformOperation**, const TransformationMatrix&);

    auto create2d = reinterpret_cast<Create2DSret>(&_ZN7WebCore24MatrixTransformOperation6createEdddddd);
    MatrixTransformOperation* raw2d = nullptr;
    MatrixTransformOperation** ret2d = create2d(&raw2d, 1.0, 0.0, 0.0, 1.0, 7.0, 8.0);
    Require(ret2d == &raw2d && raw2d != nullptr);
    Require(raw2d->m_refCount == 1 && raw2d->m_e == 7.0 && raw2d->m_f == 8.0);

    const auto* vtable2d = static_cast<void* const*>(raw2d->m_vptr);
    auto clone2dSlot = reinterpret_cast<Clone2DSret>(vtable2d[2]);
    TransformOperation* rawClone = nullptr;
    TransformOperation** retClone = clone2dSlot(&rawClone, raw2d);
    Require(retClone == &rawClone && rawClone != nullptr && rawClone != reinterpret_cast<TransformOperation*>(raw2d));

    auto blend2dSlot = reinterpret_cast<Blend2DSret>(vtable2d[6]);
    TransformOperation* rawBlend = nullptr;
    TransformOperation** retBlend = blend2dSlot(&rawBlend, raw2d, nullptr, 0.5, false);
    Require(retBlend == &rawBlend && rawBlend != nullptr);
    Require(Near(reinterpret_cast<MatrixTransformOperation*>(rawBlend)->m_e, 3.5));

    using IsRep2D = bool (APS5_VABI*)(const MatrixTransformOperation*);
    Require(reinterpret_cast<IsRep2D>(vtable2d[8])(raw2d));

    _ZN7WebCore24MatrixTransformOperationD0Ev(reinterpret_cast<MatrixTransformOperation*>(rawBlend));
    _ZN7WebCore24MatrixTransformOperationD0Ev(reinterpret_cast<MatrixTransformOperation*>(rawClone));
    _ZN7WebCore24MatrixTransformOperationD0Ev(raw2d);

    auto create3d = reinterpret_cast<Create3DSret>(&_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE);
    TransformationMatrix m3;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&m3, 1.0, 2.0, 3.0);
    Matrix3DTransformOperation* raw3d = nullptr;
    Matrix3DTransformOperation** ret3d = create3d(&raw3d, m3);
    Require(ret3d == &raw3d && raw3d != nullptr);
    const auto* vtable3d = static_cast<void* const*>(raw3d->m_vptr);
    using IsRep3D = bool (APS5_VABI*)(const Matrix3DTransformOperation*);
    Require(!reinterpret_cast<IsRep3D>(vtable3d[8])(raw3d));
    _ZN7WebCore26Matrix3DTransformOperationD0Ev(raw3d);
}

void TestGuestPointerFaults() {
    TransformationMatrix id;
    FloatSize box{10.0f, 10.0f};
    TextStream stream;
    InitTextStream(stream);

    using Create2DFromPtr = MatrixTransformOperationRef<MatrixTransformOperation> (APS5_VABI*)(const TransformationMatrix*);
    using Create3DFromPtr = MatrixTransformOperationRef<Matrix3DTransformOperation> (APS5_VABI*)(const TransformationMatrix*);
    auto create2DFromPtr = reinterpret_cast<Create2DFromPtr>(&_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE);
    auto create3DFromPtr = reinterpret_cast<Create3DFromPtr>(&_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE);

    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1Edddddd(nullptr, 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { static_cast<void>(create2DFromPtr(nullptr)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5cloneEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));

    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { static_cast<void>(create3DFromPtr(nullptr)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));

#ifndef _WIN32
    const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* noAccess = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(noAccess != MAP_FAILED);
    void* readOnly = mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnly != MAP_FAILED);

    auto op2d = _ZN7WebCore24MatrixTransformOperation6createEdddddd(1, 0, 0, 1, 5, 6);
    auto op3d = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(id);

    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(static_cast<const MatrixTransformOperation*>(noAccess)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1Edddddd(static_cast<MatrixTransformOperation*>(readOnly), 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op2d.get(), *static_cast<TransformationMatrix*>(readOnly), box); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op2d.get(), *static_cast<TextStream*>(readOnly)); }));

    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(static_cast<const Matrix3DTransformOperation*>(noAccess)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(static_cast<Matrix3DTransformOperation*>(readOnly), id); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op3d.get(), *static_cast<TransformationMatrix*>(readOnly), box); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(op3d.get(), *static_cast<TextStream*>(readOnly)); }));

    munmap(readOnly, pageSize);
    munmap(noAccess, pageSize);
#endif

    ReleaseTextStream(stream);
}

}  // namespace

int main() {
    TestMatrix2DLifecycleAndQueries();
    TestMatrix2DApplyAndDump();
    TestMatrix2DBlend();
    TestMatrix3DLifecycleAndQueries();
    TestMatrix3DBlend();
    TestSretAbiAndVtables();
    TestGuestPointerFaults();
    return 0;
}
