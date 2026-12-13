#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreTransformExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/TransformOperationAbi.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>

namespace {

using NKWebKit::TransformOpAbi::BlendDouble;
using NKWebKit::TransformOpAbi::DumpType;
using NKWebKit::TransformOpAbi::FastMallocGuard;
using NKWebKit::TransformOpAbi::IncrementGuestRefCount;
using NKWebKit::TransformOpAbi::PublishGuestResultPtr;
using NKWebKit::TransformOpAbi::PublishOwnedGuestResult;
using NKWebKit::TransformOpAbi::ReadGuestValue;
using NKWebKit::TransformOpAbi::RequireWritableGuestBytes;
using NKWebKit::TransformOpAbi::RequireWritableGuestValue;
using NKWebKit::TransformOpAbi::RespectingIntegers;
using NKWebKit::TransformOpAbi::SharedPrimitiveTypeOfTypes;
using NKWebKit::TransformOpAbi::Text;
using NKWebKit::TransformOpAbi::TextStream;
using NKWebKit::TransformOpAbi::TryPublishGuestValue;

constexpr double kPi = 3.14159265358979323846;

struct Axis {
    double x;
    double y;
    double z;
};

std::optional<Axis> NormalizeAxis(double x, double y, double z) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
        return std::nullopt;
    }
    const double maxAbs = std::max({std::abs(x), std::abs(y), std::abs(z)});
    if (!(maxAbs > 0.0)) {
        return std::nullopt;
    }
    const double sx = x / maxAbs;
    const double sy = y / maxAbs;
    const double sz = z / maxAbs;
    const double len = std::hypot(sx, sy, sz);
    if (!(len > 0.0) || !std::isfinite(len)) {
        return std::nullopt;
    }
    return Axis{sx / len, sy / len, sz / len};
}

double SignedZAngle(const WebCore::RotateTransformOperation& op) {
    if (!std::isfinite(op.m_z)) return 0.0;
    if (op.m_z < 0.0) return -op.m_angle;
    if (op.m_z > 0.0) return op.m_angle;
    return 0.0;
}

double Deg2Rad(double degrees) {
    return degrees * (kPi / 180.0);
}

double Rad2Deg(double radians) {
    return radians * (180.0 / kPi);
}

bool IsRotateType(WebCore::TransformOperation::Type type) {
    return type == WebCore::TransformOperation::Type::RotateX
        || type == WebCore::TransformOperation::Type::RotateY
        || type == WebCore::TransformOperation::Type::RotateZ
        || type == WebCore::TransformOperation::Type::Rotate
        || type == WebCore::TransformOperation::Type::Rotate3D;
}

WebCore::TransformOperation::Type PrimitiveTypeOf(const WebCore::RotateTransformOperation& self) {
    return (!self.m_x && !self.m_y)
        ? WebCore::TransformOperation::Type::Rotate
        : WebCore::TransformOperation::Type::Rotate3D;
}

WebCore::TransformOperation::Type APS5_VABI RotatePrimitiveType(const WebCore::RotateTransformOperation* self) {
    return _ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(self)
        ? WebCore::TransformOperation::Type::Rotate
        : WebCore::TransformOperation::Type::Rotate3D;
}

WebCore::TransformOperation** APS5_VABI SelfOrCopyWithResolvedCalculatedValues(
    WebCore::TransformOperation** result, WebCore::RotateTransformOperation* self, const WebCore::FloatSize&) {
    RequireWritableGuestValue(result, __func__);
    static_cast<void>(ReadGuestValue(self, __func__));
    IncrementGuestRefCount(self, __func__);
    return PublishGuestResultPtr<WebCore::TransformOperation>(result, self, __func__);
}

std::optional<WebCore::TransformOperation::Type> SharedPrimitiveType(
    const WebCore::RotateTransformOperation& self,
    const WebCore::TransformOperation* otherBase,
    const WebCore::RotateTransformOperation* otherRotate) {
    if (!otherBase) return self.m_type;
    if (otherBase->m_type == self.m_type) return self.m_type;
    if (!otherRotate) return std::nullopt;
    return SharedPrimitiveTypeOfTypes(PrimitiveTypeOf(self), PrimitiveTypeOf(*otherRotate));
}

WebCore::RotateTransformOperation* Create(
    double x, double y, double z, double angle, WebCore::TransformOperation::Type type) {
    if (!IsRotateType(type)) throw std::invalid_argument("WebCore::RotateTransformOperation: non-rotate operation type");
    void* mem = _ZN3WTF10fastMallocEm(sizeof(WebCore::RotateTransformOperation));
    FastMallocGuard alloc{mem};
    auto* object = static_cast<WebCore::RotateTransformOperation*>(mem);
    _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(object, x, y, z, angle, type);
    alloc.ptr = nullptr;
    return object;
}

struct Quaternion {
    double x;
    double y;
    double z;
    double w;
};

Quaternion AxisAngleToQuaternion(double ax, double ay, double az, double angleDeg) {
    const double half = Deg2Rad(angleDeg) * 0.5;
    const double s = std::sin(half);
    return Quaternion{ax * s, ay * s, az * s, std::cos(half)};
}

WebCore::RotateTransformOperation* BlendDifferentAxes(
    double fx, double fy, double fz, double fromAngle,
    double tx, double ty, double tz, double toAngle,
    double progress, WebCore::TransformOperation::Type outputType) {
    Quaternion qFrom = AxisAngleToQuaternion(fx, fy, fz, fromAngle);
    Quaternion qTo = AxisAngleToQuaternion(tx, ty, tz, toAngle);
    double dot = qFrom.x * qTo.x + qFrom.y * qTo.y + qFrom.z * qTo.z + qFrom.w * qTo.w;
    if (dot < 0.0) {
        qTo = Quaternion{-qTo.x, -qTo.y, -qTo.z, -qTo.w};
        dot = -dot;
    }
    dot = std::clamp(dot, -1.0, 1.0);
    Quaternion blended{};
    if (dot > 0.999999) {
        blended = Quaternion{
            BlendDouble(qFrom.x, qTo.x, progress),
            BlendDouble(qFrom.y, qTo.y, progress),
            BlendDouble(qFrom.z, qTo.z, progress),
            BlendDouble(qFrom.w, qTo.w, progress),
        };
    } else {
        const double theta = std::acos(dot);
        const double sinTheta = std::sin(theta);
        const double wFrom = std::sin((1.0 - progress) * theta) / sinTheta;
        const double wTo = std::sin(progress * theta) / sinTheta;
        blended = Quaternion{
            wFrom * qFrom.x + wTo * qTo.x,
            wFrom * qFrom.y + wTo * qTo.y,
            wFrom * qFrom.z + wTo * qTo.z,
            wFrom * qFrom.w + wTo * qTo.w,
        };
    }
    const double qLen = std::sqrt(
        blended.x * blended.x + blended.y * blended.y + blended.z * blended.z + blended.w * blended.w);
    if (qLen > 0.0) {
        blended.x /= qLen;
        blended.y /= qLen;
        blended.z /= qLen;
        blended.w /= qLen;
    }
    if (blended.w < 0.0) {
        blended = Quaternion{-blended.x, -blended.y, -blended.z, -blended.w};
    }
    const double sinHalf = std::hypot(blended.x, blended.y, blended.z);
    if (sinHalf < 1.0e-12) {
        return Create(0.0, 0.0, 1.0, 0.0, outputType);
    }
    const double angle = Rad2Deg(2.0 * std::atan2(sinHalf, blended.w));
    return Create(blended.x / sinHalf, blended.y / sinHalf, blended.z / sinHalf, angle, outputType);
}

struct RotateVtable {
    void (APS5_VABI* completeDestructor)(WebCore::RotateTransformOperation*);
    void (APS5_VABI* deletingDestructor)(WebCore::RotateTransformOperation*);
    WebCore::TransformOperation** (APS5_VABI* clone)(WebCore::TransformOperation**, const WebCore::RotateTransformOperation*);
    WebCore::TransformOperation** (APS5_VABI* selfOrCopyWithResolvedCalculatedValues)(WebCore::TransformOperation**, WebCore::RotateTransformOperation*, const WebCore::FloatSize&);
    bool (APS5_VABI* equal)(const WebCore::RotateTransformOperation*, const WebCore::TransformOperation&);
    bool (APS5_VABI* isIdentity)(const WebCore::RotateTransformOperation*);
    bool (APS5_VABI* apply)(const WebCore::RotateTransformOperation*, WebCore::TransformationMatrix&, const WebCore::FloatSize&);
    WebCore::TransformOperation** (APS5_VABI* blend)(WebCore::TransformOperation**, WebCore::RotateTransformOperation*, const WebCore::TransformOperation*, double, bool);
    WebCore::TransformOperation::Type (APS5_VABI* primitiveType)(const WebCore::RotateTransformOperation*);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const WebCore::RotateTransformOperation*);
    bool (APS5_VABI* isRepresentableIn2D)(const WebCore::RotateTransformOperation*);
    void (APS5_VABI* dump)(const WebCore::RotateTransformOperation*, TextStream&);
};

struct RotateVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    RotateVtable dispatch;
};

const RotateVtableStorage RotateVtableInstance = {
    0,
    nullptr,
    {
        &_ZN7WebCore24RotateTransformOperationD1Ev,
        &_ZN7WebCore24RotateTransformOperationD0Ev,
        &_ZNK7WebCore24RotateTransformOperation5cloneEv,
        &SelfOrCopyWithResolvedCalculatedValues,
        &_ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore24RotateTransformOperation10isIdentityEv,
        &_ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb,
        &RotatePrimitiveType,
        &_ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv,
        &_ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv,
        &_ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

}  // namespace

extern "C" {

WebCore::RotateTransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(
    WebCore::RotateTransformOperation** result, double angle, WebCore::TransformOperation::Type type) {
    RequireWritableGuestValue(result, __func__);
    return PublishOwnedGuestResult(result, Create(0.0, 0.0, 1.0, angle, type), __func__);
}

WebCore::RotateTransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(
    WebCore::RotateTransformOperation** result, double x, double y, double z, double angle, WebCore::TransformOperation::Type type) {
    RequireWritableGuestValue(result, __func__);
    return PublishOwnedGuestResult(result, Create(x, y, z, angle, type), __func__);
}

void APS5_VABI _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(
    WebCore::RotateTransformOperation* self, double x, double y, double z, double angle, WebCore::TransformOperation::Type type) {
    if (!IsRotateType(type)) throw std::invalid_argument("WebCore::RotateTransformOperation: non-rotate operation type");
    const auto previous = ReadGuestValue(self, __func__);
    RequireWritableGuestValue(self, __func__);
    WebCore::RotateTransformOperation constructed{};
    constructed.m_vptr = &RotateVtableInstance.dispatch;
    constructed.m_refCount = 1;
    constructed.m_type = type;
    constructed.m_x = x;
    constructed.m_y = y;
    constructed.m_z = z;
    constructed.m_angle = angle;
    if (!TryPublishGuestValue(self, constructed, previous))
        GuestFaultAt_nid_no_patch(__func__, __FILE__, __LINE__);
}

void APS5_VABI _ZN7WebCore24RotateTransformOperationC2EddddNS_18TransformOperation13OperationTypeE(
    WebCore::RotateTransformOperation* self, double x, double y, double z, double angle, WebCore::TransformOperation::Type type) {
    _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(self, x, y, z, angle, type);
}

void APS5_VABI _ZN7WebCore24RotateTransformOperationD2Ev(WebCore::RotateTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore24RotateTransformOperationD1Ev(WebCore::RotateTransformOperation* self) {
    _ZN7WebCore24RotateTransformOperationD2Ev(self);
}

void APS5_VABI _ZN7WebCore24RotateTransformOperationD0Ev(WebCore::RotateTransformOperation* self) {
    _ZN7WebCore24RotateTransformOperationD1Ev(self);
    _ZN3WTF8fastFreeEPv(self);
}

double APS5_VABI _ZNK7WebCore24RotateTransformOperation1xEv(const WebCore::RotateTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_x;
}

double APS5_VABI _ZNK7WebCore24RotateTransformOperation1yEv(const WebCore::RotateTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_y;
}

double APS5_VABI _ZNK7WebCore24RotateTransformOperation1zEv(const WebCore::RotateTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_z;
}

double APS5_VABI _ZNK7WebCore24RotateTransformOperation5angleEv(const WebCore::RotateTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_angle;
}

bool APS5_VABI _ZNK7WebCore24RotateTransformOperation10isIdentityEv(const WebCore::RotateTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_angle == 0.0;
}

bool APS5_VABI _ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv(const WebCore::RotateTransformOperation* self) {
    return !_ZNK7WebCore24RotateTransformOperation10isIdentityEv(self);
}

bool APS5_VABI _ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(const WebCore::RotateTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return !local.m_x && !local.m_y;
}

void APS5_VABI _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(
    const WebCore::RotateTransformOperation* self, TextStream& stream) {
    const auto local = ReadGuestValue(self, __func__);
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    DumpType(stream, local.m_type);
    Text(stream, "(");
    RespectingIntegers(stream, local.m_x, __func__);
    Text(stream, ", ");
    RespectingIntegers(stream, local.m_y, __func__);
    Text(stream, ", ");
    RespectingIntegers(stream, local.m_z, __func__);
    Text(stream, ", ");
    RespectingIntegers(stream, local.m_angle, __func__);
    Text(stream, "deg)");
}

bool APS5_VABI _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
    const WebCore::RotateTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize&) {
    const auto local = ReadGuestValue(self, __func__);
    WebCore::TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    const WebCore::TransformationMatrix previousTransform = localTransform;
    RequireWritableGuestValue(&transform, __func__);
    _ZN7WebCore20TransformationMatrix8rotate3dEdddd(&localTransform, local.m_x, local.m_y, local.m_z, local.m_angle);
    if (!TryPublishGuestValue(&transform, localTransform, previousTransform))
        GuestFaultAt_nid_no_patch(__func__, __FILE__, __LINE__);
    return false;
}

WebCore::TransformOperation** APS5_VABI _ZNK7WebCore24RotateTransformOperation5cloneEv(
    WebCore::TransformOperation** result, const WebCore::RotateTransformOperation* self) {
    RequireWritableGuestValue(result, __func__);
    const auto local = ReadGuestValue(self, __func__);
    return PublishOwnedGuestResult(result, Create(local.m_x, local.m_y, local.m_z, local.m_angle, local.m_type), __func__);
}

bool APS5_VABI _ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(
    const WebCore::RotateTransformOperation* self, const WebCore::TransformOperation& other) {
    const auto local = ReadGuestValue(self, __func__);
    const auto otherBase = ReadGuestValue(&other, __func__);
    if (local.m_type != otherBase.m_type) return false;
    const auto otherRotate = ReadGuestValue(static_cast<const WebCore::RotateTransformOperation*>(&other), __func__);
    return local.m_x == otherRotate.m_x
        && local.m_y == otherRotate.m_y
        && local.m_z == otherRotate.m_z
        && local.m_angle == otherRotate.m_angle;
}

WebCore::TransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(
    WebCore::TransformOperation** result, WebCore::RotateTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity) {
    RequireWritableGuestValue(result, __func__);
    const auto local = ReadGuestValue(self, __func__);
    if (blendToIdentity) {
        return PublishOwnedGuestResult(
            result,
            Create(local.m_x, local.m_y, local.m_z, local.m_angle - local.m_angle * progress, local.m_type),
            __func__);
    }
    std::optional<WebCore::TransformOperation> fromBase;
    std::optional<WebCore::RotateTransformOperation> fromRotate;
    if (from) {
        fromBase = ReadGuestValue(from, __func__);
        if (IsRotateType(fromBase->m_type)) {
            fromRotate = ReadGuestValue(static_cast<const WebCore::RotateTransformOperation*>(from), __func__);
        }
    }
    const auto outputType = SharedPrimitiveType(local, fromBase ? &*fromBase : nullptr, fromRotate ? &*fromRotate : nullptr);
    if (!outputType) {
        IncrementGuestRefCount(self, __func__);
        return PublishGuestResultPtr<WebCore::TransformOperation>(result, self, __func__);
    }
    if (!fromRotate) {
        return PublishOwnedGuestResult(
            result,
            Create(local.m_x, local.m_y, local.m_z, local.m_angle * progress, *outputType),
            __func__);
    }
    if (*outputType == WebCore::TransformOperation::Type::Rotate) {
        const double fromAngle = SignedZAngle(*fromRotate);
        const double toAngle = SignedZAngle(local);
        return PublishOwnedGuestResult(
            result,
            Create(0.0, 0.0, 1.0, BlendDouble(fromAngle, toAngle, progress), *outputType),
            __func__);
    }
    const auto fromAxis = NormalizeAxis(fromRotate->m_x, fromRotate->m_y, fromRotate->m_z);
    const auto toAxis = NormalizeAxis(local.m_x, local.m_y, local.m_z);
    if (!fromAxis && !toAxis) {
        return PublishOwnedGuestResult(result, Create(0.0, 0.0, 1.0, 0.0, *outputType), __func__);
    }
    if (!fromAxis) {
        return PublishOwnedGuestResult(
            result,
            Create(local.m_x, local.m_y, local.m_z, BlendDouble(0.0, local.m_angle, progress), *outputType),
            __func__);
    }
    if (!toAxis) {
        return PublishOwnedGuestResult(
            result,
            Create(fromRotate->m_x, fromRotate->m_y, fromRotate->m_z, BlendDouble(fromRotate->m_angle, 0.0, progress), *outputType),
            __func__);
    }
    const double cx = fromAxis->y * toAxis->z - fromAxis->z * toAxis->y;
    const double cy = fromAxis->z * toAxis->x - fromAxis->x * toAxis->z;
    const double cz = fromAxis->x * toAxis->y - fromAxis->y * toAxis->x;
    if (cx == 0.0 && cy == 0.0 && cz == 0.0) {
        const double dot = fromAxis->x * toAxis->x + fromAxis->y * toAxis->y + fromAxis->z * toAxis->z;
        const double fromAngle = dot < 0.0 ? -fromRotate->m_angle : fromRotate->m_angle;
        return PublishOwnedGuestResult(
            result,
            Create(local.m_x, local.m_y, local.m_z, BlendDouble(fromAngle, local.m_angle, progress), *outputType),
            __func__);
    }
    return PublishOwnedGuestResult(
        result,
        BlendDifferentAxes(
            fromAxis->x, fromAxis->y, fromAxis->z, fromRotate->m_angle,
            toAxis->x, toAxis->y, toAxis->z, local.m_angle,
            progress, *outputType),
        __func__);
}

}
