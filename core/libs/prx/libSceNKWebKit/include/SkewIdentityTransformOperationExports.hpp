#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/PerspectiveTransformOperationExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

struct SkewTransformOperation {
    LegacyTransformOperation m_base;
    double m_angleX;
    double m_angleY;
};

struct IdentityTransformOperation {
    LegacyTransformOperation m_base;
};

static_assert(sizeof(SkewTransformOperation) == 32);
static_assert(offsetof(SkewTransformOperation, m_base) == 0);
static_assert(offsetof(SkewTransformOperation, m_angleX) == 16);
static_assert(offsetof(SkewTransformOperation, m_angleY) == 24);
static_assert(std::is_standard_layout_v<SkewTransformOperation>);
static_assert(std::is_trivially_copyable_v<SkewTransformOperation>);
static_assert(sizeof(IdentityTransformOperation) == 16);
static_assert(offsetof(IdentityTransformOperation, m_base) == 0);
static_assert(std::is_standard_layout_v<IdentityTransformOperation>);
static_assert(std::is_trivially_copyable_v<IdentityTransformOperation>);

} // namespace WebCore

extern "C" {

WebCore::SkewTransformOperation** APS5_VABI _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(WebCore::SkewTransformOperation** result, double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(WebCore::SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE(WebCore::SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD0Ev(WebCore::SkewTransformOperation* self);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD1Ev(WebCore::SkewTransformOperation* self);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD2Ev(WebCore::SkewTransformOperation* self);
double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleXEv(const WebCore::SkewTransformOperation* self);
double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleYEv(const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation10isIdentityEv(const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(const WebCore::SkewTransformOperation* self);
WebCore::LegacyTransformOperation** APS5_VABI _ZNK7WebCore22SkewTransformOperation5cloneEv(WebCore::LegacyTransformOperation** result, const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(const WebCore::SkewTransformOperation* self, const WebCore::LegacyTransformOperation& other);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::SkewTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::LegacyTransformOperation** APS5_VABI _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::LegacyTransformOperation** result, WebCore::SkewTransformOperation* self, const WebCore::LegacyTransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::SkewTransformOperation* self, NKWebKit::WtfAbi::TextStream& ts);

WebCore::IdentityTransformOperation** APS5_VABI _ZN7WebCore26IdentityTransformOperation6createEv(WebCore::IdentityTransformOperation** result);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationC1Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationC2Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD0Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD1Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD2Ev(WebCore::IdentityTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation10isIdentityEv(const WebCore::IdentityTransformOperation* self);
WebCore::LegacyTransformOperation** APS5_VABI _ZNK7WebCore26IdentityTransformOperation5cloneEv(WebCore::LegacyTransformOperation** result, const WebCore::IdentityTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(const WebCore::IdentityTransformOperation* self, const WebCore::LegacyTransformOperation& other);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::IdentityTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::LegacyTransformOperation** APS5_VABI _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::LegacyTransformOperation** result, WebCore::IdentityTransformOperation* self, const WebCore::LegacyTransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::IdentityTransformOperation* self, NKWebKit::WtfAbi::TextStream& ts);

}
