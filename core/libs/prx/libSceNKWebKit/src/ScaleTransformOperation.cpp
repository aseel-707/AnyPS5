#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreTransformExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/TransformOperationAbi.hpp"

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

bool IsScaleType(WebCore::TransformOperation::Type type) {
    return type == WebCore::TransformOperation::Type::ScaleX
        || type == WebCore::TransformOperation::Type::ScaleY
        || type == WebCore::TransformOperation::Type::ScaleZ
        || type == WebCore::TransformOperation::Type::Scale
        || type == WebCore::TransformOperation::Type::Scale3D;
}

WebCore::TransformOperation::Type PrimitiveTypeOf(const WebCore::ScaleTransformOperation& self) {
    return self.m_z == 1.0
        ? WebCore::TransformOperation::Type::Scale
        : WebCore::TransformOperation::Type::Scale3D;
}

WebCore::TransformOperation::Type APS5_VABI ScalePrimitiveType(const WebCore::ScaleTransformOperation* self) {
    return _ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(self)
        ? WebCore::TransformOperation::Type::Scale
        : WebCore::TransformOperation::Type::Scale3D;
}

WebCore::TransformOperation** APS5_VABI SelfOrCopyWithResolvedCalculatedValues(
    WebCore::TransformOperation** result, WebCore::ScaleTransformOperation* self, const WebCore::FloatSize&) {
    RequireWritableGuestValue(result, __func__);
    static_cast<void>(ReadGuestValue(self, __func__));
    IncrementGuestRefCount(self, __func__);
    return PublishGuestResultPtr<WebCore::TransformOperation>(result, self, __func__);
}

std::optional<WebCore::TransformOperation::Type> SharedPrimitiveType(
    const WebCore::ScaleTransformOperation& self,
    const WebCore::TransformOperation* otherBase,
    const WebCore::ScaleTransformOperation* otherScale) {
    if (!otherBase) return self.m_type;
    if (otherBase->m_type == self.m_type) return self.m_type;
    if (!otherScale) return std::nullopt;
    return SharedPrimitiveTypeOfTypes(PrimitiveTypeOf(self), PrimitiveTypeOf(*otherScale));
}

WebCore::ScaleTransformOperation* Create(double sx, double sy, double sz, WebCore::TransformOperation::Type type) {
    if (!IsScaleType(type)) throw std::invalid_argument("WebCore::ScaleTransformOperation: non-scale operation type");
    void* mem = _ZN3WTF10fastMallocEm(sizeof(WebCore::ScaleTransformOperation));
    FastMallocGuard alloc{mem};
    auto* object = static_cast<WebCore::ScaleTransformOperation*>(mem);
    _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(object, sx, sy, sz, type);
    alloc.ptr = nullptr;
    return object;
}

struct ScaleVtable {
    void (APS5_VABI* completeDestructor)(WebCore::ScaleTransformOperation*);
    void (APS5_VABI* deletingDestructor)(WebCore::ScaleTransformOperation*);
    WebCore::TransformOperation** (APS5_VABI* clone)(WebCore::TransformOperation**, const WebCore::ScaleTransformOperation*);
    WebCore::TransformOperation** (APS5_VABI* selfOrCopyWithResolvedCalculatedValues)(WebCore::TransformOperation**, WebCore::ScaleTransformOperation*, const WebCore::FloatSize&);
    bool (APS5_VABI* equal)(const WebCore::ScaleTransformOperation*, const WebCore::TransformOperation&);
    bool (APS5_VABI* isIdentity)(const WebCore::ScaleTransformOperation*);
    bool (APS5_VABI* apply)(const WebCore::ScaleTransformOperation*, WebCore::TransformationMatrix&, const WebCore::FloatSize&);
    WebCore::TransformOperation** (APS5_VABI* blend)(WebCore::TransformOperation**, WebCore::ScaleTransformOperation*, const WebCore::TransformOperation*, double, bool);
    WebCore::TransformOperation::Type (APS5_VABI* primitiveType)(const WebCore::ScaleTransformOperation*);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const WebCore::ScaleTransformOperation*);
    bool (APS5_VABI* isRepresentableIn2D)(const WebCore::ScaleTransformOperation*);
    void (APS5_VABI* dump)(const WebCore::ScaleTransformOperation*, TextStream&);
};

struct ScaleVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    ScaleVtable dispatch;
};

const ScaleVtableStorage ScaleVtableInstance = {
    0,
    nullptr,
    {
        &_ZN7WebCore23ScaleTransformOperationD1Ev,
        &_ZN7WebCore23ScaleTransformOperationD0Ev,
        &_ZNK7WebCore23ScaleTransformOperation5cloneEv,
        &SelfOrCopyWithResolvedCalculatedValues,
        &_ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore23ScaleTransformOperation10isIdentityEv,
        &_ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb,
        &ScalePrimitiveType,
        &_ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv,
        &_ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv,
        &_ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

}  // namespace

extern "C" {

WebCore::ScaleTransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(
    WebCore::ScaleTransformOperation** result, double sx, double sy, WebCore::TransformOperation::Type type) {
    RequireWritableGuestValue(result, __func__);
    return PublishOwnedGuestResult(result, Create(sx, sy, 1.0, type), __func__);
}

WebCore::ScaleTransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(
    WebCore::ScaleTransformOperation** result, double sx, double sy, double sz, WebCore::TransformOperation::Type type) {
    RequireWritableGuestValue(result, __func__);
    return PublishOwnedGuestResult(result, Create(sx, sy, sz, type), __func__);
}

void APS5_VABI _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(
    WebCore::ScaleTransformOperation* self, double sx, double sy, double sz, WebCore::TransformOperation::Type type) {
    if (!IsScaleType(type)) throw std::invalid_argument("WebCore::ScaleTransformOperation: non-scale operation type");
    const auto previous = ReadGuestValue(self, __func__);
    RequireWritableGuestValue(self, __func__);
    WebCore::ScaleTransformOperation constructed{};
    constructed.m_vptr = &ScaleVtableInstance.dispatch;
    constructed.m_refCount = 1;
    constructed.m_type = type;
    constructed.m_x = sx;
    constructed.m_y = sy;
    constructed.m_z = sz;
    if (!TryPublishGuestValue(self, constructed, previous))
        GuestFaultAt_nid_no_patch(__func__, __FILE__, __LINE__);
}

void APS5_VABI _ZN7WebCore23ScaleTransformOperationC2EdddNS_18TransformOperation13OperationTypeE(
    WebCore::ScaleTransformOperation* self, double sx, double sy, double sz, WebCore::TransformOperation::Type type) {
    _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(self, sx, sy, sz, type);
}

void APS5_VABI _ZN7WebCore23ScaleTransformOperationD2Ev(WebCore::ScaleTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore23ScaleTransformOperationD1Ev(WebCore::ScaleTransformOperation* self) {
    _ZN7WebCore23ScaleTransformOperationD2Ev(self);
}

void APS5_VABI _ZN7WebCore23ScaleTransformOperationD0Ev(WebCore::ScaleTransformOperation* self) {
    _ZN7WebCore23ScaleTransformOperationD1Ev(self);
    _ZN3WTF8fastFreeEPv(self);
}

double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1xEv(const WebCore::ScaleTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_x;
}

double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1yEv(const WebCore::ScaleTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_y;
}

double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1zEv(const WebCore::ScaleTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_z;
}

bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation10isIdentityEv(const WebCore::ScaleTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return local.m_x == 1.0 && local.m_y == 1.0 && local.m_z == 1.0;
}

bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv(const WebCore::ScaleTransformOperation* self) {
    return !_ZNK7WebCore23ScaleTransformOperation10isIdentityEv(self);
}

bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(const WebCore::ScaleTransformOperation* self) {
    return ReadGuestValue(self, __func__).m_z == 1.0;
}

void APS5_VABI _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(
    const WebCore::ScaleTransformOperation* self, TextStream& stream) {
    const auto local = ReadGuestValue(self, __func__);
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    DumpType(stream, local.m_type);
    Text(stream, "(");
    RespectingIntegers(stream, local.m_x, __func__);
    Text(stream, ", ");
    RespectingIntegers(stream, local.m_y, __func__);
    Text(stream, ", ");
    RespectingIntegers(stream, local.m_z, __func__);
    Text(stream, ")");
}

bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
    const WebCore::ScaleTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize&) {
    const auto local = ReadGuestValue(self, __func__);
    WebCore::TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    const WebCore::TransformationMatrix previousTransform = localTransform;
    RequireWritableGuestValue(&transform, __func__);
    _ZN7WebCore20TransformationMatrix7scale3dEddd(&localTransform, local.m_x, local.m_y, local.m_z);
    if (!TryPublishGuestValue(&transform, localTransform, previousTransform))
        GuestFaultAt_nid_no_patch(__func__, __FILE__, __LINE__);
    return false;
}

WebCore::TransformOperation** APS5_VABI _ZNK7WebCore23ScaleTransformOperation5cloneEv(
    WebCore::TransformOperation** result, const WebCore::ScaleTransformOperation* self) {
    RequireWritableGuestValue(result, __func__);
    const auto local = ReadGuestValue(self, __func__);
    return PublishOwnedGuestResult(result, Create(local.m_x, local.m_y, local.m_z, local.m_type), __func__);
}

bool APS5_VABI _ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(
    const WebCore::ScaleTransformOperation* self, const WebCore::TransformOperation& other) {
    const auto local = ReadGuestValue(self, __func__);
    const auto otherBase = ReadGuestValue(&other, __func__);
    if (local.m_type != otherBase.m_type) return false;
    const auto otherScale = ReadGuestValue(static_cast<const WebCore::ScaleTransformOperation*>(&other), __func__);
    return local.m_x == otherScale.m_x && local.m_y == otherScale.m_y && local.m_z == otherScale.m_z;
}

WebCore::TransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(
    WebCore::TransformOperation** result, WebCore::ScaleTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity) {
    RequireWritableGuestValue(result, __func__);
    const auto local = ReadGuestValue(self, __func__);
    if (blendToIdentity) {
        return PublishOwnedGuestResult(
            result,
            Create(
                BlendDouble(local.m_x, 1.0, progress),
                BlendDouble(local.m_y, 1.0, progress),
                BlendDouble(local.m_z, 1.0, progress),
                local.m_type),
            __func__);
    }
    std::optional<WebCore::TransformOperation> fromBase;
    std::optional<WebCore::ScaleTransformOperation> fromScale;
    if (from) {
        fromBase = ReadGuestValue(from, __func__);
        if (IsScaleType(fromBase->m_type)) {
            fromScale = ReadGuestValue(static_cast<const WebCore::ScaleTransformOperation*>(from), __func__);
        }
    }
    const auto outputType = SharedPrimitiveType(local, fromBase ? &*fromBase : nullptr, fromScale ? &*fromScale : nullptr);
    if (!outputType) {
        IncrementGuestRefCount(self, __func__);
        return PublishGuestResultPtr<WebCore::TransformOperation>(result, self, __func__);
    }
    const double fromX = fromScale ? fromScale->m_x : 1.0;
    const double fromY = fromScale ? fromScale->m_y : 1.0;
    const double fromZ = fromScale ? fromScale->m_z : 1.0;
    return PublishOwnedGuestResult(
        result,
        Create(
            BlendDouble(fromX, local.m_x, progress),
            BlendDouble(fromY, local.m_y, progress),
            BlendDouble(fromZ, local.m_z, progress),
            *outputType),
        __func__);
}

}
