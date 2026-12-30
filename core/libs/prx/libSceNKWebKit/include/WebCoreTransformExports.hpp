#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/include/RegionExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"
#include <cstddef>
#include <cstdint>

extern "C" {

WebCore::TransformOperation** APS5_VABI _ZN7WebCore27TranslateTransformOperation6createERKNS_6LengthES3_NS_18TransformOperation13OperationTypeE(WebCore::TransformOperation** result, const WebCore::Length& tx, const WebCore::Length& ty, WebCore::TransformOperation::Type type);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore27TranslateTransformOperation6createERKNS_6LengthES3_S3_NS_18TransformOperation13OperationTypeE(WebCore::TransformOperation** result, const WebCore::Length& tx, const WebCore::Length& ty, const WebCore::Length& tz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore27TranslateTransformOperationC1ERKNS_6LengthES3_S3_NS_18TransformOperation13OperationTypeE(WebCore::TranslateTransformOperation* self, const WebCore::Length& tx, const WebCore::Length& ty, const WebCore::Length& tz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore27TranslateTransformOperationC2ERKNS_6LengthES3_S3_NS_18TransformOperation13OperationTypeE(WebCore::TranslateTransformOperation* self, const WebCore::Length& tx, const WebCore::Length& ty, const WebCore::Length& tz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore27TranslateTransformOperationD0Ev(WebCore::TranslateTransformOperation* self);
void APS5_VABI _ZN7WebCore27TranslateTransformOperationD1Ev(WebCore::TranslateTransformOperation* self);
void APS5_VABI _ZN7WebCore27TranslateTransformOperationD2Ev(WebCore::TranslateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore27TranslateTransformOperation10isIdentityEv(const WebCore::TranslateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore27TranslateTransformOperation19isRepresentableIn2DEv(const WebCore::TranslateTransformOperation* self);
double APS5_VABI _ZNK7WebCore27TranslateTransformOperation1xERKNS_9FloatSizeE(const WebCore::TranslateTransformOperation* self, const WebCore::FloatSize& borderBoxSize);
WebCore::Length* APS5_VABI _ZNK7WebCore27TranslateTransformOperation1xEv(WebCore::Length* result, const WebCore::TranslateTransformOperation* self);
double APS5_VABI _ZNK7WebCore27TranslateTransformOperation1yERKNS_9FloatSizeE(const WebCore::TranslateTransformOperation* self, const WebCore::FloatSize& borderBoxSize);
WebCore::Length* APS5_VABI _ZNK7WebCore27TranslateTransformOperation1yEv(WebCore::Length* result, const WebCore::TranslateTransformOperation* self);
double APS5_VABI _ZNK7WebCore27TranslateTransformOperation1zERKNS_9FloatSizeE(const WebCore::TranslateTransformOperation* self, const WebCore::FloatSize& borderBoxSize);
WebCore::Length* APS5_VABI _ZNK7WebCore27TranslateTransformOperation1zEv(WebCore::Length* result, const WebCore::TranslateTransformOperation* self);
void APS5_VABI _ZNK7WebCore27TranslateTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::TranslateTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);
bool APS5_VABI _ZNK7WebCore27TranslateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::TranslateTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperation** APS5_VABI _ZNK7WebCore27TranslateTransformOperation5cloneEv(WebCore::TransformOperation** result, const WebCore::TranslateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore27TranslateTransformOperationeqERKNS_18TransformOperationE(const WebCore::TranslateTransformOperation* self, const WebCore::TransformOperation& other);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore27TranslateTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::TransformOperation** result, WebCore::TranslateTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);

WebCore::ScaleTransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation6createEddNS_18TransformOperation13OperationTypeE(WebCore::ScaleTransformOperation** result, double sx, double sy, WebCore::TransformOperation::Type type);
WebCore::ScaleTransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation6createEdddNS_18TransformOperation13OperationTypeE(WebCore::ScaleTransformOperation** result, double sx, double sy, double sz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore23ScaleTransformOperationC1EdddNS_18TransformOperation13OperationTypeE(WebCore::ScaleTransformOperation* self, double sx, double sy, double sz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore23ScaleTransformOperationC2EdddNS_18TransformOperation13OperationTypeE(WebCore::ScaleTransformOperation* self, double sx, double sy, double sz, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore23ScaleTransformOperationD0Ev(WebCore::ScaleTransformOperation* self);
void APS5_VABI _ZN7WebCore23ScaleTransformOperationD1Ev(WebCore::ScaleTransformOperation* self);
void APS5_VABI _ZN7WebCore23ScaleTransformOperationD2Ev(WebCore::ScaleTransformOperation* self);
double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1xEv(const WebCore::ScaleTransformOperation* self);
double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1yEv(const WebCore::ScaleTransformOperation* self);
double APS5_VABI _ZNK7WebCore23ScaleTransformOperation1zEv(const WebCore::ScaleTransformOperation* self);
bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation10isIdentityEv(const WebCore::ScaleTransformOperation* self);
bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation27isAffectedByTransformOriginEv(const WebCore::ScaleTransformOperation* self);
bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation19isRepresentableIn2DEv(const WebCore::ScaleTransformOperation* self);
void APS5_VABI _ZNK7WebCore23ScaleTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::ScaleTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);
bool APS5_VABI _ZNK7WebCore23ScaleTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::ScaleTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperation** APS5_VABI _ZNK7WebCore23ScaleTransformOperation5cloneEv(WebCore::TransformOperation** result, const WebCore::ScaleTransformOperation* self);
bool APS5_VABI _ZNK7WebCore23ScaleTransformOperationeqERKNS_18TransformOperationE(const WebCore::ScaleTransformOperation* self, const WebCore::TransformOperation& other);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore23ScaleTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::TransformOperation** result, WebCore::ScaleTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);

WebCore::RotateTransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation6createEdNS_18TransformOperation13OperationTypeE(WebCore::RotateTransformOperation** result, double angle, WebCore::TransformOperation::Type type);
WebCore::RotateTransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation6createEddddNS_18TransformOperation13OperationTypeE(WebCore::RotateTransformOperation** result, double x, double y, double z, double angle, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore24RotateTransformOperationC1EddddNS_18TransformOperation13OperationTypeE(WebCore::RotateTransformOperation* self, double x, double y, double z, double angle, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore24RotateTransformOperationC2EddddNS_18TransformOperation13OperationTypeE(WebCore::RotateTransformOperation* self, double x, double y, double z, double angle, WebCore::TransformOperation::Type type);
void APS5_VABI _ZN7WebCore24RotateTransformOperationD0Ev(WebCore::RotateTransformOperation* self);
void APS5_VABI _ZN7WebCore24RotateTransformOperationD1Ev(WebCore::RotateTransformOperation* self);
void APS5_VABI _ZN7WebCore24RotateTransformOperationD2Ev(WebCore::RotateTransformOperation* self);
double APS5_VABI _ZNK7WebCore24RotateTransformOperation1xEv(const WebCore::RotateTransformOperation* self);
double APS5_VABI _ZNK7WebCore24RotateTransformOperation1yEv(const WebCore::RotateTransformOperation* self);
double APS5_VABI _ZNK7WebCore24RotateTransformOperation1zEv(const WebCore::RotateTransformOperation* self);
double APS5_VABI _ZNK7WebCore24RotateTransformOperation5angleEv(const WebCore::RotateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24RotateTransformOperation10isIdentityEv(const WebCore::RotateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24RotateTransformOperation27isAffectedByTransformOriginEv(const WebCore::RotateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24RotateTransformOperation19isRepresentableIn2DEv(const WebCore::RotateTransformOperation* self);
void APS5_VABI _ZNK7WebCore24RotateTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::RotateTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);
bool APS5_VABI _ZNK7WebCore24RotateTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::RotateTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperation** APS5_VABI _ZNK7WebCore24RotateTransformOperation5cloneEv(WebCore::TransformOperation** result, const WebCore::RotateTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24RotateTransformOperationeqERKNS_18TransformOperationE(const WebCore::RotateTransformOperation* self, const WebCore::TransformOperation& other);
WebCore::TransformOperation** APS5_VABI _ZN7WebCore24RotateTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::TransformOperation** result, WebCore::RotateTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);

}
