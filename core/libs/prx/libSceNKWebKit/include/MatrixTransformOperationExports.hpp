#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/include/RegionExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

struct alignas(16) Matrix3DTransformOperation : TransformOperation {
    TransformationMatrix m_matrix;
};

static_assert(sizeof(Matrix3DTransformOperation) == 144);
static_assert(alignof(Matrix3DTransformOperation) == 16);
static_assert(std::is_trivially_copyable_v<Matrix3DTransformOperation>);

}  // namespace WebCore

extern "C" {

WebCore::MatrixTransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation6createEdddddd(WebCore::MatrixTransformOperation** result, double a, double b, double c, double d, double e, double f);
WebCore::MatrixTransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(WebCore::MatrixTransformOperation** result, const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1Edddddd(WebCore::MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2Edddddd(WebCore::MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(WebCore::MatrixTransformOperation* self, const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(WebCore::MatrixTransformOperation* self, const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD0Ev(WebCore::MatrixTransformOperation* self);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD1Ev(WebCore::MatrixTransformOperation* self);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD2Ev(WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(const WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(const WebCore::MatrixTransformOperation* self);
WebCore::TransformOperation** APS5_VABI _ZNK7WebCore24MatrixTransformOperation5cloneEv(WebCore::TransformOperation** result, const WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(const WebCore::MatrixTransformOperation* self, const WebCore::TransformOperation& other);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::MatrixTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::TransformOperation** result, WebCore::MatrixTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::MatrixTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);

WebCore::Matrix3DTransformOperation** APS5_VABI _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(WebCore::Matrix3DTransformOperation** result, const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(WebCore::Matrix3DTransformOperation* self, const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(WebCore::Matrix3DTransformOperation* self, const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD0Ev(WebCore::Matrix3DTransformOperation* self);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD1Ev(WebCore::Matrix3DTransformOperation* self);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD2Ev(WebCore::Matrix3DTransformOperation* self);
WebCore::TransformationMatrix* APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(WebCore::TransformationMatrix* result, const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(const WebCore::Matrix3DTransformOperation* self);
WebCore::TransformOperation** APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(WebCore::TransformOperation** result, const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(const WebCore::Matrix3DTransformOperation* self, const WebCore::TransformOperation& other);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::Matrix3DTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::TransformOperation** result, WebCore::Matrix3DTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::Matrix3DTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);

}
