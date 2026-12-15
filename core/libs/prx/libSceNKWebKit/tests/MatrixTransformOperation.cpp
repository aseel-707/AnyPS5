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
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::TextStream;
using OpType = WebCore::TransformOperation::Type;
using WebCore::FloatSize;
using WebCore::Matrix3DTransformOperation;
using WebCore::MatrixTransformOperation;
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

bool MatrixAllFinite(const TransformationMatrix& m) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(m.m_matrix[r][c]))
                return false;
        }
    }
    return true;
}

template<typename Function>
bool ThrowsFault(Function function) {
    try {
        function();
    } catch (const std::runtime_error& error) {
        return std::string(error.what()).find("called with an input the console module faults on") != std::string::npos;
    }
    return false;
}

template<typename T>
struct OwnedOp {
    T* ptr{nullptr};

    OwnedOp() = default;
    explicit OwnedOp(T* p) : ptr(p) {}
    OwnedOp(const OwnedOp&) = delete;
    OwnedOp& operator=(const OwnedOp&) = delete;
    OwnedOp(OwnedOp&& other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
    OwnedOp& operator=(OwnedOp&& other) noexcept {
        if (this != &other) {
            reset();
            ptr = other.ptr;
            other.ptr = nullptr;
        }
        return *this;
    }
    ~OwnedOp() { reset(); }

    T* get() const { return ptr; }
    T* operator->() const { return ptr; }
    T& operator*() const { return *ptr; }
    explicit operator bool() const { return ptr != nullptr; }

    void reset() {
        T* p = ptr;
        ptr = nullptr;
        if (!p)
            return;
        reinterpret_cast<const TransformOperation*>(p)->deref();
    }
};

OwnedOp<MatrixTransformOperation> Create2D(double a, double b, double c, double d, double e, double f) {
    MatrixTransformOperation* out = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation6createEdddddd(&out, a, b, c, d, e, f) == &out);
    return OwnedOp<MatrixTransformOperation>{out};
}

OwnedOp<MatrixTransformOperation> Create2DFromMatrix(const TransformationMatrix& t) {
    MatrixTransformOperation* out = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(&out, t) == &out);
    return OwnedOp<MatrixTransformOperation>{out};
}

OwnedOp<TransformOperation> Clone2D(const MatrixTransformOperation* self) {
    TransformOperation* out = nullptr;
    Require(_ZNK7WebCore24MatrixTransformOperation5cloneEv(&out, self) == &out);
    return OwnedOp<TransformOperation>{out};
}

OwnedOp<TransformOperation> Blend2D(MatrixTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    TransformOperation* out = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(&out, self, from, progress, blendToIdentity) == &out);
    return OwnedOp<TransformOperation>{out};
}

OwnedOp<Matrix3DTransformOperation> Create3D(const TransformationMatrix& mat) {
    Matrix3DTransformOperation* out = nullptr;
    Require(_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(&out, mat) == &out);
    return OwnedOp<Matrix3DTransformOperation>{out};
}

TransformationMatrix GetMatrix3D(const Matrix3DTransformOperation* self) {
    TransformationMatrix out;
    Require(_ZNK7WebCore26Matrix3DTransformOperation6matrixEv(&out, self) == &out);
    return out;
}

OwnedOp<TransformOperation> Clone3D(const Matrix3DTransformOperation* self) {
    TransformOperation* out = nullptr;
    Require(_ZNK7WebCore26Matrix3DTransformOperation5cloneEv(&out, self) == &out);
    return OwnedOp<TransformOperation>{out};
}

OwnedOp<TransformOperation> Blend3D(Matrix3DTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    TransformOperation* out = nullptr;
    Require(_ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(&out, self, from, progress, blendToIdentity) == &out);
    return OwnedOp<TransformOperation>{out};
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
        NKWebKit::WtfAbi::Release(stream.text.string.impl);
        stream.text.string.impl = nullptr;
    }
    stream.text.characters8 = nullptr;
    stream.text.length = 0;
}

void TestMatrix2DLifecycleAndQueries() {
    auto id = Create2D(1.0, 0.0, 0.0, 1.0, 0.0, 0.0);
    Require(static_cast<bool>(id));
    Require(id->m_refCount == 1);
    Require(id->m_type == static_cast<std::uint8_t>(OpType::Matrix));
    Require(id->m_vptr != nullptr);
    Require(_ZNK7WebCore24MatrixTransformOperation10isIdentityEv(id.get()));
    Require(!_ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(id.get()));

    TransformationMatrix src = Make2D(2.0, 0.5, -0.5, 3.0, 10.0, -20.0);
    src.m_matrix[2][3] = 0.25;
    auto fromMat = Create2DFromMatrix(src);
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

    MatrixTransformOperation stackC2{};
    _ZN7WebCore24MatrixTransformOperationC2Edddddd(&stackC2, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackC1, *reinterpret_cast<const TransformOperation*>(&stackC2)));
    _ZN7WebCore24MatrixTransformOperationD1Ev(&stackC1);
    _ZN7WebCore24MatrixTransformOperationD2Ev(&stackC2);

    MatrixTransformOperation stackMatC1{};
    _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(&stackMatC1, src);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackMatC1, *reinterpret_cast<const TransformOperation*>(fromMat.get())));

    MatrixTransformOperation stackMatC2{};
    _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(&stackMatC2, src);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        &stackMatC1, *reinterpret_cast<const TransformOperation*>(&stackMatC2)));
    _ZN7WebCore24MatrixTransformOperationD1Ev(&stackMatC1);
    _ZN7WebCore24MatrixTransformOperationD2Ev(&stackMatC2);

    auto cloned = Clone2D(fromMat.get());
    Require(static_cast<bool>(cloned));
    Require(cloned.get() != reinterpret_cast<TransformOperation*>(fromMat.get()));
    Require(cloned->m_refCount == 1);
    Require(_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(fromMat.get(), *cloned));

    TransformOperation otherType{};
    otherType.m_type = OpType::Matrix3D;
    Require(!_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(fromMat.get(), otherType));

    auto nanOp = Create2D(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0, 1.0, 0.0, 0.0);
    Require(!_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
        nanOp.get(), *reinterpret_cast<const TransformOperation*>(nanOp.get())));
}

void TestMatrix2DApplyAndDump() {
    auto op = Create2D(2.0, 0.0, 0.0, 3.0, 10.0, 20.0);
    TransformationMatrix target = Make2D(1.0, 0.0, 0.0, 1.0, 5.0, 7.0);
    FloatSize box{100.0f, 200.0f};
    Require(!_ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op.get(), target, box));
    Require(MatrixNear(target, Make2D(2.0, 0.0, 0.0, 3.0, 15.0, 27.0)));

    TextStream stream;
    InitTextStream(stream);
    stream.formattingFlags = 0;
    _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op.get(), stream);
    Require(ReadStreamText(stream) == "(2, 0, 0, 3, 10, 20)");
    Require(stream.formattingFlags == 0);
    ReleaseTextStream(stream);

    auto frac = Create2D(1.5, 0.25, -0.5, 2.0, 3.75, 4.0);
    InitTextStream(stream);
    _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(frac.get(), stream);
    Require(ReadStreamText(stream) == "(1.50, 0.25, -0.50, 2, 3.75, 4)");
    ReleaseTextStream(stream);

    InitTextStream(stream);
    _ZN3WTF10TextStreamlsEPKc(&stream, "prefix:");
    String materialized = NKWebKit::WtfAbi::ToString(stream.text);
    Require(materialized.impl != nullptr);
    Require(stream.text.string.impl == materialized.impl);
    const std::uint32_t refsBeforeDump = materialized.impl->refCount;
    Require(refsBeforeDump >= 4);
    _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op.get(), stream);
    Require(ReadStreamText(stream) == "prefix:(2, 0, 0, 3, 10, 20)");
    Require(materialized.impl->refCount >= 2);
    ReleaseTextStream(stream);
}

void TestMatrix2DBlend() {
    auto from = Create2D(1.0, 0.0, 0.0, 1.0, 10.0, 20.0);
    auto to = Create2D(3.0, 0.0, 0.0, 5.0, 30.0, 60.0);

    auto mid = Blend2D(to.get(), reinterpret_cast<const TransformOperation*>(from.get()), 0.5, false);
    Require(static_cast<bool>(mid));
    auto* midMat = reinterpret_cast<MatrixTransformOperation*>(mid.get());
    Require(Near(midMat->m_a, 2.0) && Near(midMat->m_b, 0.0) && Near(midMat->m_c, 0.0)
        && Near(midMat->m_d, 3.0) && Near(midMat->m_e, 20.0) && Near(midMat->m_f, 40.0));
    Require(midMat->m_b == 0.0 && midMat->m_c == 0.0);

    auto fromNull = Blend2D(to.get(), nullptr, 0.5, false);
    auto* fromNullMat = reinterpret_cast<MatrixTransformOperation*>(fromNull.get());
    Require(Near(fromNullMat->m_a, 2.0) && Near(fromNullMat->m_d, 3.0)
        && Near(fromNullMat->m_e, 15.0) && Near(fromNullMat->m_f, 30.0));

    auto toId = Blend2D(to.get(), nullptr, 1.0, true);
    auto* toIdMat = reinterpret_cast<MatrixTransformOperation*>(toId.get());
    Require(Near(toIdMat->m_a, 1.0) && Near(toIdMat->m_b, 0.0) && Near(toIdMat->m_c, 0.0)
        && Near(toIdMat->m_d, 1.0) && Near(toIdMat->m_e, 0.0) && Near(toIdMat->m_f, 0.0));

    TransformationMatrix rot90;
    _ZN7WebCore20TransformationMatrix6rotateEd(&rot90, 90.0);
    auto rotOp = Create2DFromMatrix(rot90);
    auto rotHalf = Blend2D(rotOp.get(), nullptr, 0.5, false);
    TransformationMatrix expected45;
    _ZN7WebCore20TransformationMatrix6rotateEd(&expected45, 45.0);
    Require(MatrixNear(_ZNK7WebCore24MatrixTransformOperation6matrixEv(
        reinterpret_cast<const MatrixTransformOperation*>(rotHalf.get())), expected45, 1e-5));

    auto halfTurn = Create2D(-1.0, 0.0, 0.0, -1.0, 0.0, 0.0);
    auto halfTurnMid = Blend2D(halfTurn.get(), nullptr, 0.5, false);
    auto* halfTurnMat = reinterpret_cast<MatrixTransformOperation*>(halfTurnMid.get());
    Require(Near(halfTurnMat->m_a, 0.0, 1e-5) && Near(halfTurnMat->m_b, -1.0, 1e-5)
        && Near(halfTurnMat->m_c, 1.0, 1e-5) && Near(halfTurnMat->m_d, 0.0, 1e-5));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Translate;
    Require(to->m_refCount == 1);
    {
        auto same = Blend2D(to.get(), &mismatch, 0.5, false);
        Require(same.get() == reinterpret_cast<TransformOperation*>(to.get()));
        Require(to->m_refCount == 2);
    }
    Require(to->m_refCount == 1);

    auto singular = Create2D(0.0, 0.0, 0.0, 0.0, 5.0, 6.0);
    auto discLo = Blend2D(to.get(), reinterpret_cast<const TransformOperation*>(singular.get()), 0.25, false);
    auto* discLoMat = reinterpret_cast<MatrixTransformOperation*>(discLo.get());
    Require(discLoMat->m_a == 0.0 && discLoMat->m_e == 5.0 && discLoMat->m_f == 6.0);

    auto discHi = Blend2D(to.get(), reinterpret_cast<const TransformOperation*>(singular.get()), 0.75, false);
    auto* discHiMat = reinterpret_cast<MatrixTransformOperation*>(discHi.get());
    Require(discHiMat->m_a == 3.0 && discHiMat->m_e == 30.0 && discHiMat->m_f == 60.0);

    auto sheared = Create2D(0.0, 1.0, -3.0, 4.0, 12.5, -7.25);
    auto shearedSelf = Blend2D(sheared.get(), reinterpret_cast<const TransformOperation*>(sheared.get()), 0.5, false);
    auto* shearedSelfMat = reinterpret_cast<MatrixTransformOperation*>(shearedSelf.get());
    Require(Near(shearedSelfMat->m_a, 0.0) && Near(shearedSelfMat->m_b, 1.0)
        && Near(shearedSelfMat->m_c, -3.0) && Near(shearedSelfMat->m_d, 4.0)
        && Near(shearedSelfMat->m_e, 12.5) && Near(shearedSelfMat->m_f, -7.25));

    auto tinyScale = Create2D(1e-13, 0.0, 0.0, 1.0, 0.0, 0.0);
    auto tinyBlend = Blend2D(tinyScale.get(), nullptr, 0.25, false);
    auto* tinyBlendMat = reinterpret_cast<MatrixTransformOperation*>(tinyBlend.get());
    Require(Near(tinyBlendMat->m_a, 0.75) && Near(tinyBlendMat->m_d, 1.0));

    auto hugeScale = Create2D(1e155, 0.0, 0.0, 1e-150, 0.0, 0.0);
    auto hugeBlend = Blend2D(hugeScale.get(), nullptr, 0.25, false);
    auto* hugeBlendMat = reinterpret_cast<MatrixTransformOperation*>(hugeBlend.get());
    Require(std::isfinite(hugeBlendMat->m_a) && std::isfinite(hugeBlendMat->m_d));
    Require(std::fabs(hugeBlendMat->m_a - 2.5e154) <= 1e148);
    Require(Near(hugeBlendMat->m_d, 0.75));

    auto negTrans = Create2D(1.0, 0.0, 0.0, 1.0, -1e308, -1e308);
    auto posTrans = Create2D(1.0, 0.0, 0.0, 1.0, 1e308, 1e308);
    auto midTrans = Blend2D(posTrans.get(), reinterpret_cast<const TransformOperation*>(negTrans.get()), 0.5, false);
    auto* midTransMat = reinterpret_cast<MatrixTransformOperation*>(midTrans.get());
    Require(std::isfinite(midTransMat->m_e) && std::isfinite(midTransMat->m_f));
    Require(Near(midTransMat->m_e, 0.0) && Near(midTransMat->m_f, 0.0));

    auto negScale2d = Create2D(-1e308, 0.0, 0.0, 1e-307, 0.0, 0.0);
    auto posScale2d = Create2D(1e308, 0.0, 0.0, 1e-307, 0.0, 0.0);
    auto midScale2d = Blend2D(posScale2d.get(), reinterpret_cast<const TransformOperation*>(negScale2d.get()), 0.5, false);
    auto* midScale2dMat = reinterpret_cast<MatrixTransformOperation*>(midScale2d.get());
    Require(std::isfinite(midScale2dMat->m_a) && std::isfinite(midScale2dMat->m_b)
        && std::isfinite(midScale2dMat->m_c) && std::isfinite(midScale2dMat->m_d));
    Require(Near(midScale2dMat->m_a, 0.0) && Near(midScale2dMat->m_d, 1e-307));
}

void TestMatrix3DLifecycleAndQueries() {
    TransformationMatrix idMat;
    auto id = Create3D(idMat);
    Require(static_cast<bool>(id));
    Require(id->m_refCount == 1);
    Require(id->m_type == OpType::Matrix3D);
    Require(id->m_vptr != nullptr);
    Require(_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(id.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(id.get()));
    Require(!_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(id.get()));

    TransformationMatrix affine = Make2D(2.0, 0.0, 0.0, 3.0, 4.0, 5.0);
    auto op2d = Create3D(affine);
    Require(!_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(op2d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(op2d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(op2d.get()));
    Require(MatrixNear(GetMatrix3D(op2d.get()), affine));

    TransformationMatrix mat3d;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&mat3d, 10.0, 20.0, 30.0);
    auto op3d = Create3D(mat3d);
    Require(!_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(op3d.get()));
    Require(!_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(op3d.get()));
    Require(_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(op3d.get()));
    Require(MatrixNear(GetMatrix3D(op3d.get()), mat3d));

    Matrix3DTransformOperation stackC1{};
    _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&stackC1, mat3d);
    Matrix3DTransformOperation stackC2{};
    _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(&stackC2, mat3d);
    Require(_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(&stackC1, stackC2));
    _ZN7WebCore26Matrix3DTransformOperationD1Ev(&stackC1);
    _ZN7WebCore26Matrix3DTransformOperationD2Ev(&stackC2);

    auto cloned = Clone3D(op3d.get());
    Require(static_cast<bool>(cloned));
    Require(cloned.get() != op3d.get());
    Require(cloned->m_refCount == 1);
    Require(_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(op3d.get(), *cloned));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Matrix;
    Require(!_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(op3d.get(), mismatch));

    WebCore::LegacyLength fixedLen{};
    fixedLen.m_intValue = 500;
    fixedLen.m_type = WebCore::LegacyLengthType::Fixed;
    WebCore::PerspectiveTransformOperation* perspRaw = nullptr;
    Require(_ZN7WebCore29PerspectiveTransformOperation6createERKNS_6LengthE(&perspRaw, &fixedLen) == &perspRaw);
    OwnedOp<WebCore::PerspectiveTransformOperation> perspOp{perspRaw};
    Require(perspOp->m_base.m_type != static_cast<std::uint32_t>(OpType::Matrix3D));
    const auto* perspAsBase = reinterpret_cast<const TransformOperation*>(perspOp.get());
    Require(!_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(op3d.get(), *perspAsBase));
    Require(op3d->m_refCount == 1);
    {
        auto retained = Blend3D(op3d.get(), perspAsBase, 0.5, false);
        Require(retained.get() == op3d.get());
        Require(op3d->m_refCount == 2);
    }
    Require(op3d->m_refCount == 1);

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

    InitTextStream(stream);
    _ZN3WTF10TextStreamlsEPKc(&stream, "3d:");
    String materialized = NKWebKit::WtfAbi::ToString(stream.text);
    Require(materialized.impl != nullptr);
    _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(id.get(), stream);
    const std::string prefixed = ReadStreamText(stream);
    Require(prefixed.rfind("3d:matrix3d(", 0) == 0);
    Require(materialized.impl->refCount >= 2);
    ReleaseTextStream(stream);
}

void TestMatrix3DBlend() {
    TransformationMatrix tFrom;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&tFrom, 10.0, 20.0, 30.0);
    TransformationMatrix tTo;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&tTo, 50.0, 60.0, 70.0);
    auto fromOp = Create3D(tFrom);
    auto toOp = Create3D(tTo);

    auto mid = Blend3D(toOp.get(), fromOp.get(), 0.5, false);
    TransformationMatrix expectedMid;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&expectedMid, 30.0, 40.0, 50.0);
    Require(MatrixNear(GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(mid.get())), expectedMid, 1e-5));

    for (int axis = 0; axis < 3; ++axis) {
        TransformationMatrix rot90;
        TransformationMatrix rot45;
        const double rx90 = axis == 0 ? 90.0 : 0.0;
        const double ry90 = axis == 1 ? 90.0 : 0.0;
        const double rz90 = axis == 2 ? 90.0 : 0.0;
        _ZN7WebCore20TransformationMatrix8rotate3dEddd(&rot90, rx90, ry90, rz90);
        _ZN7WebCore20TransformationMatrix8rotate3dEddd(&rot45, rx90 * 0.5, ry90 * 0.5, rz90 * 0.5);
        auto rotOp = Create3D(rot90);
        auto blended = Blend3D(rotOp.get(), nullptr, 0.5, false);
        Require(MatrixNear(GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(blended.get())), rot45, 1e-5));
    }

    TransformationMatrix persp;
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&persp, 500.0);
    auto perspOp = Create3D(persp);
    auto perspMid = Blend3D(perspOp.get(), nullptr, 0.5, false);
    TransformationMatrix expectedPersp;
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&expectedPersp, 1000.0);
    Require(MatrixNear(GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(perspMid.get())), expectedPersp, 1e-5));

    auto toId = Blend3D(toOp.get(), nullptr, 1.0, true);
    Require(_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(
        static_cast<const Matrix3DTransformOperation*>(toId.get())));

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Scale3D;
    Require(toOp->m_refCount == 1);
    {
        auto same = Blend3D(toOp.get(), &mismatch, 0.5, false);
        Require(same.get() == toOp.get());
        Require(toOp->m_refCount == 2);
    }
    Require(toOp->m_refCount == 1);

    TransformationMatrix singular;
    std::memset(&singular, 0, sizeof(singular));
    auto singOp = Create3D(singular);
    auto discLo = Blend3D(toOp.get(), singOp.get(), 0.25, false);
    Require(MatrixNear(GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(discLo.get())), singular));
    auto discHi = Blend3D(toOp.get(), singOp.get(), 0.75, false);
    Require(MatrixNear(GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(discHi.get())), tTo));

    TransformationMatrix tiny3d;
    tiny3d.m_matrix[0][0] = 1e-13;
    tiny3d.m_matrix[3][2] = 20.0;
    auto tiny3dOp = Create3D(tiny3d);
    auto tiny3dBlend = Blend3D(tiny3dOp.get(), nullptr, 0.25, false);
    TransformationMatrix tiny3dOut = GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(tiny3dBlend.get()));
    Require(Near(tiny3dOut.m_matrix[0][0], 0.75) && Near(tiny3dOut.m_matrix[3][2], 5.0));

    TransformationMatrix huge3d;
    huge3d.m_matrix[0][0] = 1e155;
    huge3d.m_matrix[1][1] = 1e-100;
    huge3d.m_matrix[2][2] = 1e-68;
    huge3d.m_matrix[3][2] = 20.0;
    auto huge3dOp = Create3D(huge3d);
    auto huge3dBlend = Blend3D(huge3dOp.get(), nullptr, 0.25, false);
    TransformationMatrix huge3dOut = GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(huge3dBlend.get()));
    Require(MatrixAllFinite(huge3dOut));
    Require(std::fabs(huge3dOut.m_matrix[0][0] - 2.5e154) <= 1e148);
    Require(Near(huge3dOut.m_matrix[3][2], 5.0));

    TransformationMatrix neg3d;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&neg3d, -1e308, -1e308, -1e308);
    TransformationMatrix pos3d;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&pos3d, 1e308, 1e308, 1e308);
    auto neg3dOp = Create3D(neg3d);
    auto pos3dOp = Create3D(pos3d);
    auto mid3dTrans = Blend3D(pos3dOp.get(), neg3dOp.get(), 0.5, false);
    TransformationMatrix mid3dOut = GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(mid3dTrans.get()));
    Require(MatrixAllFinite(mid3dOut));
    Require(Near(mid3dOut.m_matrix[3][0], 0.0) && Near(mid3dOut.m_matrix[3][1], 0.0) && Near(mid3dOut.m_matrix[3][2], 0.0));

    TransformationMatrix negScale3d;
    negScale3d.m_matrix[0][0] = -1e308;
    negScale3d.m_matrix[1][1] = 1e-307;
    negScale3d.m_matrix[2][2] = 2.0;
    TransformationMatrix posScale3d;
    posScale3d.m_matrix[0][0] = 1e308;
    posScale3d.m_matrix[1][1] = 1e-307;
    posScale3d.m_matrix[2][2] = 2.0;
    auto negScale3dOp = Create3D(negScale3d);
    auto posScale3dOp = Create3D(posScale3d);
    auto mid3dScale = Blend3D(posScale3dOp.get(), negScale3dOp.get(), 0.5, false);
    TransformationMatrix mid3dScaleOut = GetMatrix3D(static_cast<const Matrix3DTransformOperation*>(mid3dScale.get()));
    Require(MatrixAllFinite(mid3dScaleOut));
    Require(Near(mid3dScaleOut.m_matrix[0][0], 0.0));
}

void TestSretAbiAndVtables() {
    using Clone2DSret = TransformOperation** (APS5_VABI*)(TransformOperation**, const MatrixTransformOperation*);
    using Blend2DSret = TransformOperation** (APS5_VABI*)(TransformOperation**, MatrixTransformOperation*, const TransformOperation*, double, bool);

    MatrixTransformOperation* raw2d = nullptr;
    MatrixTransformOperation** ret2d = _ZN7WebCore24MatrixTransformOperation6createEdddddd(&raw2d, 1.0, 0.0, 0.0, 1.0, 7.0, 8.0);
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

    TransformationMatrix m3;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&m3, 1.0, 2.0, 3.0);
    Matrix3DTransformOperation* raw3d = nullptr;
    Matrix3DTransformOperation** ret3d = _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(&raw3d, m3);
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

    using Create2DFromPtr = MatrixTransformOperation** (APS5_VABI*)(MatrixTransformOperation**, const TransformationMatrix*);
    using Create3DFromPtr = Matrix3DTransformOperation** (APS5_VABI*)(Matrix3DTransformOperation**, const TransformationMatrix*);
    auto create2DFromPtr = reinterpret_cast<Create2DFromPtr>(&_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE);
    auto create3DFromPtr = reinterpret_cast<Create3DFromPtr>(&_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE);

    MatrixTransformOperation* out2d = nullptr;
    Matrix3DTransformOperation* out3d = nullptr;
    TransformOperation* outBase = nullptr;
    TransformationMatrix outMat;

    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation6createEdddddd(nullptr, 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1Edddddd(nullptr, 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { static_cast<void>(create2DFromPtr(&out2d, nullptr)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5cloneEv(&outBase, nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));

    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(nullptr, id); }));
    Require(ThrowsFault([&] { static_cast<void>(create3DFromPtr(&out3d, nullptr)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(&outMat, nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(nullptr, nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(&outBase, nullptr); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(nullptr, stream); }));

    {
        TransformOperation mismatch{};
        mismatch.m_type = OpType::Translate;
        auto* const sentinel = reinterpret_cast<TransformOperation*>(std::uintptr_t{0x1234});

        alignas(16) unsigned char fake2dBuf[sizeof(MatrixTransformOperation)];
        std::memset(fake2dBuf, 0x5A, sizeof(fake2dBuf));
        unsigned char expected2dBuf[sizeof(MatrixTransformOperation)];
        std::memcpy(expected2dBuf, fake2dBuf, sizeof(fake2dBuf));
        TransformOperation* outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, reinterpret_cast<MatrixTransformOperation*>(fake2dBuf), &mismatch, 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(std::memcmp(fake2dBuf, expected2dBuf, sizeof(fake2dBuf)) == 0);

        alignas(16) unsigned char fake3dBuf[sizeof(Matrix3DTransformOperation)];
        std::memset(fake3dBuf, 0xA5, sizeof(fake3dBuf));
        unsigned char expected3dBuf[sizeof(Matrix3DTransformOperation)];
        std::memcpy(expected3dBuf, fake3dBuf, sizeof(fake3dBuf));
        TransformOperation* outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, reinterpret_cast<Matrix3DTransformOperation*>(fake3dBuf), &mismatch, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(std::memcmp(fake3dBuf, expected3dBuf, sizeof(fake3dBuf)) == 0);

        MatrixTransformOperation dead2d{};
        _ZN7WebCore24MatrixTransformOperationC1Edddddd(&dead2d, 1.0, 0.0, 0.0, 1.0, 2.0, 3.0);
        _ZN7WebCore24MatrixTransformOperationD1Ev(&dead2d);
        const std::uint32_t dead2dRefBefore = dead2d.m_refCount;
        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, &dead2d, &mismatch, 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(dead2d.m_refCount == dead2dRefBefore);

        Matrix3DTransformOperation dead3d{};
        _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&dead3d, id);
        _ZN7WebCore26Matrix3DTransformOperationD1Ev(&dead3d);
        const std::uint32_t dead3dRefBefore = dead3d.m_refCount;
        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, &dead3d, &mismatch, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(dead3d.m_refCount == dead3dRefBefore);

        auto live2d = Create2D(1.0, 0.0, 0.0, 1.0, 4.0, 5.0);
        auto live3d = Create3D(id);
        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, reinterpret_cast<MatrixTransformOperation*>(live3d.get()), &mismatch, 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(live3d->m_refCount == 1);

        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, reinterpret_cast<Matrix3DTransformOperation*>(live2d.get()), &mismatch, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(live2d->m_refCount == 1);

        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation5cloneEv(
                &outRet2d, reinterpret_cast<const MatrixTransformOperation*>(fake2dBuf));
        }));
        Require(outRet2d == sentinel);

        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(
                &outRet3d, reinterpret_cast<const Matrix3DTransformOperation*>(fake3dBuf));
        }));
        Require(outRet3d == sentinel);

        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation5cloneEv(&outRet2d, &dead2d);
        }));
        Require(outRet2d == sentinel);

        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(&outRet3d, &dead3d);
        }));
        Require(outRet3d == sentinel);

        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation5cloneEv(
                &outRet2d, reinterpret_cast<const MatrixTransformOperation*>(live3d.get()));
        }));
        Require(outRet2d == sentinel);

        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(
                &outRet3d, reinterpret_cast<const Matrix3DTransformOperation*>(live2d.get()));
        }));
        Require(outRet3d == sentinel);

        live2d->m_refCount = 0;
        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation5cloneEv(&outRet2d, live2d.get());
        }));
        Require(outRet2d == sentinel);
        live2d->m_refCount = 1;

        live3d->m_refCount = 0;
        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(&outRet3d, live3d.get());
        }));
        Require(outRet3d == sentinel);
        live3d->m_refCount = 1;

        _ZN7WebCore24MatrixTransformOperationD1Ev(live2d.get());
        _ZN7WebCore24MatrixTransformOperationD2Ev(live2d.get());
        {
            auto stillLive2d = Blend2D(live2d.get(), &mismatch, 0.5, false);
            Require(stillLive2d.get() == reinterpret_cast<TransformOperation*>(live2d.get()));
            Require(live2d->m_refCount == 2);
            auto cloned2d = Clone2D(live2d.get());
            Require(static_cast<bool>(cloned2d));
        }
        Require(live2d->m_refCount == 1);

        _ZN7WebCore26Matrix3DTransformOperationD1Ev(live3d.get());
        _ZN7WebCore26Matrix3DTransformOperationD2Ev(live3d.get());
        {
            auto stillLive3d = Blend3D(live3d.get(), &mismatch, 0.5, false);
            Require(stillLive3d.get() == live3d.get());
            Require(live3d->m_refCount == 2);
            auto cloned3d = Clone3D(live3d.get());
            Require(static_cast<bool>(cloned3d));
        }
        Require(live3d->m_refCount == 1);

        MatrixTransformOperation stackRetained2d{};
        _ZN7WebCore24MatrixTransformOperationC1Edddddd(&stackRetained2d, 1.0, 0.0, 0.0, 1.0, 2.0, 3.0);
        {
            auto held2d = Blend2D(&stackRetained2d, &mismatch, 0.5, false);
            Require(held2d.get() == reinterpret_cast<TransformOperation*>(&stackRetained2d));
            Require(stackRetained2d.m_refCount == 2);
            _ZN7WebCore24MatrixTransformOperationD1Ev(&stackRetained2d);
            _ZN7WebCore24MatrixTransformOperationD2Ev(&stackRetained2d);
            auto clonedHeld2d = Clone2D(&stackRetained2d);
            Require(static_cast<bool>(clonedHeld2d));
        }
        Require(stackRetained2d.m_refCount == 1);
        _ZN7WebCore24MatrixTransformOperationD1Ev(&stackRetained2d);

        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD0Ev(reinterpret_cast<MatrixTransformOperation*>(fake2dBuf));
        }));
        Require(std::memcmp(fake2dBuf, expected2dBuf, sizeof(fake2dBuf)) == 0);
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD0Ev(reinterpret_cast<Matrix3DTransformOperation*>(fake3dBuf));
        }));
        Require(std::memcmp(fake3dBuf, expected3dBuf, sizeof(fake3dBuf)) == 0);

        MatrixTransformOperation stackD02d{};
        _ZN7WebCore24MatrixTransformOperationC1Edddddd(&stackD02d, 1.0, 0.0, 0.0, 1.0, 7.0, 8.0);
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(&stackD02d); }));
        Require(stackD02d.m_vptr != nullptr);
        Require(static_cast<bool>(Clone2D(&stackD02d)));
        _ZN7WebCore24MatrixTransformOperationD1Ev(&stackD02d);

        Matrix3DTransformOperation stackD03d{};
        _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&stackD03d, id);
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(&stackD03d); }));
        Require(stackD03d.m_vptr != nullptr);
        Require(static_cast<bool>(Clone3D(&stackD03d)));
        _ZN7WebCore26Matrix3DTransformOperationD1Ev(&stackD03d);

        void* rawHeap2d = std::malloc(sizeof(MatrixTransformOperation));
        Require(rawHeap2d != nullptr);
        std::memset(rawHeap2d, 0x33, sizeof(MatrixTransformOperation));
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD0Ev(static_cast<MatrixTransformOperation*>(rawHeap2d));
        }));
        std::free(rawHeap2d);

        void* rawHeap3d = std::malloc(sizeof(Matrix3DTransformOperation));
        Require(rawHeap3d != nullptr);
        std::memset(rawHeap3d, 0x44, sizeof(Matrix3DTransformOperation));
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD0Ev(static_cast<Matrix3DTransformOperation*>(rawHeap3d));
        }));
        std::free(rawHeap3d);

        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD0Ev(reinterpret_cast<MatrixTransformOperation*>(live3d.get()));
        }));
        Require(static_cast<bool>(Clone3D(live3d.get())));
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD0Ev(reinterpret_cast<Matrix3DTransformOperation*>(live2d.get()));
        }));
        Require(static_cast<bool>(Clone2D(live2d.get())));

        MatrixTransformOperation forgedSameType2d{};
        std::memcpy(&forgedSameType2d, live2d.get(), sizeof(MatrixTransformOperation));
        Matrix3DTransformOperation forgedSameType3d{};
        std::memcpy(&forgedSameType3d, live3d.get(), sizeof(Matrix3DTransformOperation));

        outRet2d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, &forgedSameType2d, nullptr, 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, &dead2d, nullptr, 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, live2d.get(), reinterpret_cast<const TransformOperation*>(&forgedSameType2d), 0.5, false);
        }));
        Require(outRet2d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet2d, live2d.get(), reinterpret_cast<const TransformOperation*>(&dead2d), 0.5, false);
        }));
        Require(outRet2d == sentinel);

        outRet3d = sentinel;
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, &forgedSameType3d, nullptr, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, &dead3d, nullptr, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, live3d.get(), &forgedSameType3d, 0.5, false);
        }));
        Require(outRet3d == sentinel);
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
                &outRet3d, live3d.get(), &dead3d, 0.5, false);
        }));
        Require(outRet3d == sentinel);

        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(&forgedSameType2d); }));
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD2Ev(&forgedSameType2d); }));
        Require(forgedSameType2d.m_vptr == live2d->m_vptr);
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(&dead2d); }));
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD2Ev(&dead2d); }));
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD1Ev(reinterpret_cast<MatrixTransformOperation*>(live3d.get()));
        }));
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD2Ev(reinterpret_cast<MatrixTransformOperation*>(live3d.get()));
        }));
        Require(static_cast<bool>(Blend3D(live3d.get(), nullptr, 0.5, false)));

        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(&forgedSameType3d); }));
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD2Ev(&forgedSameType3d); }));
        Require(forgedSameType3d.m_vptr == live3d->m_vptr);
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(&dead3d); }));
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD2Ev(&dead3d); }));
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD1Ev(reinterpret_cast<Matrix3DTransformOperation*>(live2d.get()));
        }));
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD2Ev(reinterpret_cast<Matrix3DTransformOperation*>(live2d.get()));
        }));
        Require(static_cast<bool>(Blend2D(live2d.get(), nullptr, 0.5, false)));

        MatrixTransformOperation placement2d{};
        _ZN7WebCore24MatrixTransformOperationC1Edddddd(&placement2d, 1.0, 0.0, 0.0, 1.0, 3.0, 4.0);
        void* const placement2dVptr = placement2d.m_vptr;
        placement2d.m_refCount = 0;
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(&placement2d); }));
        Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD2Ev(&placement2d); }));
        Require(placement2d.m_vptr == placement2dVptr);
        placement2d.m_refCount = 1;
        Require(static_cast<bool>(Blend2D(&placement2d, nullptr, 0.5, false)));
        _ZN7WebCore24MatrixTransformOperationD1Ev(&placement2d);

        Matrix3DTransformOperation placement3d{};
        _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&placement3d, id);
        const void* const placement3dVptr = placement3d.m_vptr;
        placement3d.m_refCount = 0;
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(&placement3d); }));
        Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD2Ev(&placement3d); }));
        Require(placement3d.m_vptr == placement3dVptr);
        placement3d.m_refCount = 1;
        {
            auto held3d = Blend3D(&placement3d, &mismatch, 0.5, false);
            Require(held3d.get() == &placement3d);
            Require(placement3d.m_refCount == 2);
            _ZN7WebCore26Matrix3DTransformOperationD1Ev(&placement3d);
            _ZN7WebCore26Matrix3DTransformOperationD2Ev(&placement3d);
            Require(placement3d.m_vptr == placement3dVptr);
            Require(static_cast<bool>(Blend3D(&placement3d, nullptr, 0.5, false)));
        }
        Require(placement3d.m_refCount == 1);
        _ZN7WebCore26Matrix3DTransformOperationD1Ev(&placement3d);

        void* rawWtf2d = _ZN3WTF10fastMallocEm(sizeof(MatrixTransformOperation));
        Require(rawWtf2d != nullptr);
        std::memcpy(rawWtf2d, live2d.get(), sizeof(MatrixTransformOperation));
        Require(ThrowsFault([&] {
            _ZN7WebCore24MatrixTransformOperationD0Ev(static_cast<MatrixTransformOperation*>(rawWtf2d));
        }));
        _ZN3WTF8fastFreeEPv(rawWtf2d);

        void* rawWtf3d = _ZN3WTF10fastMallocEm(sizeof(Matrix3DTransformOperation));
        Require(rawWtf3d != nullptr);
        std::memcpy(rawWtf3d, live3d.get(), sizeof(Matrix3DTransformOperation));
        Require(ThrowsFault([&] {
            _ZN7WebCore26Matrix3DTransformOperationD0Ev(static_cast<Matrix3DTransformOperation*>(rawWtf3d));
        }));
        _ZN3WTF8fastFreeEPv(rawWtf3d);

        {
            auto retained2d = Blend2D(live2d.get(), &mismatch, 0.5, false);
            Require(live2d->m_refCount == 2);
            Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(live2d.get()); }));
            Require(live2d->m_vptr != nullptr);
            auto retained3d = Blend3D(live3d.get(), &mismatch, 0.5, false);
            Require(live3d->m_refCount == 2);
            Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(live3d.get()); }));
            Require(live3d->m_vptr != nullptr);
        }
        Require(live2d->m_refCount == 1);
        Require(live3d->m_refCount == 1);

        TransformationMatrix applyTarget;
        Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(&forgedSameType2d); }));
        Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(&forgedSameType2d); }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
                &forgedSameType2d, *reinterpret_cast<const TransformOperation*>(live2d.get()));
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(
                live2d.get(), *reinterpret_cast<const TransformOperation*>(&forgedSameType2d));
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
                &forgedSameType2d, applyTarget, box);
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(&forgedSameType2d, stream);
        }));
        using IsRep2DSlot = bool (APS5_VABI*)(const MatrixTransformOperation*);
        const auto* live2dVtable = static_cast<void* const*>(live2d->m_vptr);
        Require(ThrowsFault([&] { reinterpret_cast<IsRep2DSlot>(live2dVtable[8])(&forgedSameType2d); }));

        Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(&outMat, &forgedSameType3d); }));
        Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(&forgedSameType3d); }));
        Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(&forgedSameType3d); }));
        Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(&forgedSameType3d); }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(&forgedSameType3d, *live3d);
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(live3d.get(), forgedSameType3d);
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
                &forgedSameType3d, applyTarget, box);
        }));
        Require(ThrowsFault([&] {
            _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(&forgedSameType3d, stream);
        }));
    }

#ifndef _WIN32
    const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* noAccess = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(noAccess != MAP_FAILED);
    void* readOnly = mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnly != MAP_FAILED);

    auto op2d = Create2D(1, 0, 0, 1, 5, 6);
    auto op3d = Create3D(id);

    TransformOperation mismatch{};
    mismatch.m_type = OpType::Translate;

    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation6createEdddddd(static_cast<MatrixTransformOperation**>(readOnly), 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(static_cast<MatrixTransformOperation**>(readOnly), id); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5cloneEv(static_cast<TransformOperation**>(readOnly), op2d.get()); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(static_cast<TransformOperation**>(readOnly), op2d.get(), nullptr, 0.5, false); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(static_cast<TransformOperation**>(readOnly), op2d.get(), &mismatch, 0.5, false); }));
    Require(op2d->m_refCount == 1);
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(static_cast<const MatrixTransformOperation*>(noAccess)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationC1Edddddd(static_cast<MatrixTransformOperation*>(readOnly), 1, 0, 0, 1, 0, 0); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(static_cast<MatrixTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD2Ev(static_cast<MatrixTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(static_cast<MatrixTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op2d.get(), *static_cast<TransformationMatrix*>(readOnly), box); }));
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op2d.get(), *static_cast<TextStream*>(readOnly)); }));

    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(static_cast<Matrix3DTransformOperation**>(readOnly), id); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(static_cast<TransformationMatrix*>(readOnly), op3d.get()); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(static_cast<TransformOperation**>(readOnly), op3d.get()); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(static_cast<TransformOperation**>(readOnly), op3d.get(), nullptr, 0.5, false); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(static_cast<TransformOperation**>(readOnly), op3d.get(), &mismatch, 0.5, false); }));
    Require(op3d->m_refCount == 1);
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(static_cast<const Matrix3DTransformOperation*>(noAccess)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(static_cast<Matrix3DTransformOperation*>(readOnly), id); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD1Ev(static_cast<Matrix3DTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD2Ev(static_cast<Matrix3DTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(static_cast<Matrix3DTransformOperation*>(readOnly)); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(op3d.get(), *static_cast<TransformationMatrix*>(readOnly), box); }));
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(op3d.get(), *static_cast<TextStream*>(readOnly)); }));

    StringImpl roBufImpl{};
    roBufImpl.refCount = 2;
    roBufImpl.length = 256;
    roBufImpl.data = readOnly;
    roBufImpl.hashAndFlags = 1u << 2;
    TextStream roBackingStream;
    InitTextStream(roBackingStream);
    roBackingStream.text.buffer = &roBufImpl;
    roBackingStream.text.characters8 = static_cast<unsigned char*>(readOnly);
    roBackingStream.text.length = 0;
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(op2d.get(), roBackingStream); }));
    Require(roBackingStream.text.length == 0);
    Require(ThrowsFault([&] { _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(op3d.get(), roBackingStream); }));
    Require(roBackingStream.text.length == 0);

    munmap(readOnly, pageSize);
    munmap(noAccess, pageSize);

    void* togglePage = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(togglePage != MAP_FAILED);
    auto* retryOp = static_cast<MatrixTransformOperation*>(togglePage);
    _ZN7WebCore24MatrixTransformOperationC1Edddddd(retryOp, 1.0, 0.0, 0.0, 1.0, 9.0, 10.0);
    Require(mprotect(togglePage, pageSize, PROT_READ) == 0);
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD1Ev(retryOp); }));
    Require(retryOp->m_vptr != nullptr);
    Require(mprotect(togglePage, pageSize, PROT_READ | PROT_WRITE) == 0);
    _ZN7WebCore24MatrixTransformOperationD1Ev(retryOp);
    Require(retryOp->m_vptr == nullptr);
    Require(ThrowsFault([&] { _ZNK7WebCore24MatrixTransformOperation5cloneEv(&outBase, retryOp); }));
    munmap(togglePage, pageSize);
#endif

    ReleaseTextStream(stream);
}

void TestDerefRelease() {
    MatrixTransformOperation* op2d = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation6createEdddddd(&op2d, 2.0, 0.0, 0.0, 3.0, 4.0, 5.0) == &op2d);
    Require(op2d != nullptr && op2d->m_refCount == 1);
    reinterpret_cast<const TransformOperation*>(op2d)->deref();

    TransformationMatrix mat = Make2D(1.0, 0.5, -0.5, 2.0, 7.0, 8.0);
    MatrixTransformOperation* op2dFromMat = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(&op2dFromMat, mat) == &op2dFromMat);
    Require(op2dFromMat != nullptr && op2dFromMat->m_refCount == 1);
    TransformOperation mismatch{};
    mismatch.m_type = OpType::Translate;
    TransformOperation* retained2d = nullptr;
    Require(_ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(
        &retained2d, op2dFromMat, &mismatch, 0.5, false) == &retained2d);
    Require(retained2d == reinterpret_cast<TransformOperation*>(op2dFromMat));
    Require(op2dFromMat->m_refCount == 2);
    retained2d->deref();
    Require(op2dFromMat->m_refCount == 1);
    Require(!_ZNK7WebCore24MatrixTransformOperation10isIdentityEv(op2dFromMat));
    reinterpret_cast<const TransformOperation*>(op2dFromMat)->deref();

    TransformationMatrix mat3d;
    _ZN7WebCore20TransformationMatrix11translate3dEddd(&mat3d, 3.0, 6.0, 9.0);
    Matrix3DTransformOperation* op3d = nullptr;
    Require(_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(&op3d, mat3d) == &op3d);
    Require(op3d != nullptr && op3d->m_refCount == 1);
    TransformOperation* retained3d = nullptr;
    Require(_ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(
        &retained3d, op3d, &mismatch, 0.5, false) == &retained3d);
    Require(retained3d == op3d);
    Require(op3d->m_refCount == 2);
    retained3d->deref();
    Require(op3d->m_refCount == 1);
    Require(!_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(op3d));
    op3d->deref();

    MatrixTransformOperation stack2d{};
    _ZN7WebCore24MatrixTransformOperationC1Edddddd(&stack2d, 1.0, 0.0, 0.0, 1.0, 1.0, 2.0);
    stack2d.m_refCount = 0;
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(&stack2d); }));
    stack2d.m_refCount = 1;
    _ZN7WebCore24MatrixTransformOperationD1Ev(&stack2d);

    Matrix3DTransformOperation stack3d{};
    _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(&stack3d, mat3d);
    stack3d.m_refCount = 0;
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(&stack3d); }));
    stack3d.m_refCount = 1;
    _ZN7WebCore26Matrix3DTransformOperationD1Ev(&stack3d);

    auto live2d = Create2D(1.0, 0.0, 0.0, 1.0, 11.0, 12.0);
    auto live3d = Create3D(mat3d);

    void* rawWtf2d = _ZN3WTF10fastMallocEm(sizeof(MatrixTransformOperation));
    Require(rawWtf2d != nullptr);
    std::memcpy(rawWtf2d, live2d.get(), sizeof(MatrixTransformOperation));
    static_cast<MatrixTransformOperation*>(rawWtf2d)->m_refCount = 0;
    Require(ThrowsFault([&] {
        _ZN7WebCore24MatrixTransformOperationD0Ev(static_cast<MatrixTransformOperation*>(rawWtf2d));
    }));
    _ZN3WTF8fastFreeEPv(rawWtf2d);

    void* rawWtf3d = _ZN3WTF10fastMallocEm(sizeof(Matrix3DTransformOperation));
    Require(rawWtf3d != nullptr);
    std::memcpy(rawWtf3d, live3d.get(), sizeof(Matrix3DTransformOperation));
    static_cast<Matrix3DTransformOperation*>(rawWtf3d)->m_refCount = 0;
    Require(ThrowsFault([&] {
        _ZN7WebCore26Matrix3DTransformOperationD0Ev(static_cast<Matrix3DTransformOperation*>(rawWtf3d));
    }));
    _ZN3WTF8fastFreeEPv(rawWtf3d);

    live2d->m_refCount = 0;
    Require(ThrowsFault([&] {
        _ZN7WebCore26Matrix3DTransformOperationD0Ev(reinterpret_cast<Matrix3DTransformOperation*>(live2d.get()));
    }));
    void* const savedVptr2d = live2d->m_vptr;
    live2d->m_vptr = nullptr;
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(live2d.get()); }));
    live2d->m_vptr = savedVptr2d;
    live2d->m_type = static_cast<std::uint8_t>(OpType::Translate);
    Require(ThrowsFault([&] { _ZN7WebCore24MatrixTransformOperationD0Ev(live2d.get()); }));
    live2d->m_type = static_cast<std::uint8_t>(OpType::Matrix);
    live2d->m_refCount = 1;

    live3d->m_refCount = 0;
    Require(ThrowsFault([&] {
        _ZN7WebCore24MatrixTransformOperationD0Ev(reinterpret_cast<MatrixTransformOperation*>(live3d.get()));
    }));
    const void* const savedVptr3d = live3d->m_vptr;
    live3d->m_vptr = nullptr;
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(live3d.get()); }));
    live3d->m_vptr = savedVptr3d;
    live3d->m_type = OpType::Translate;
    Require(ThrowsFault([&] { _ZN7WebCore26Matrix3DTransformOperationD0Ev(live3d.get()); }));
    live3d->m_type = OpType::Matrix3D;
    live3d->m_refCount = 1;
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
    TestDerefRelease();
    return 0;
}
