#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

struct CairoPath;

enum PathRoundedRectStrategy : int {
    PreferNativeRoundedRect = 0,
    PreferBezierRoundedRect = 1,
};

enum class PathElementType : std::uint8_t {
    MoveToPoint = 0,
    AddLineToPoint = 1,
    AddQuadCurveToPoint = 2,
    AddCurveToPoint = 3,
    CloseSubpath = 4,
};

struct PathElement {
    FloatPoint points[3]{};
    PathElementType type{PathElementType::MoveToPoint};
};

struct PathApplierCallableWrapper;

struct PathApplierCallableWrapperVtable {
    void (APS5_VABI* completeDestructor)(PathApplierCallableWrapper* self);
    void (APS5_VABI* deletingDestructor)(PathApplierCallableWrapper* self);
    void (APS5_VABI* call)(PathApplierCallableWrapper* self, const PathElement& element);
};

struct PathApplierCallableWrapper {
    const PathApplierCallableWrapperVtable* vtable;
};

struct PathApplierFunction {
    PathApplierCallableWrapper* callableWrapper;
};

struct Path {
    CairoPath* m_path{nullptr};
};

static_assert(sizeof(Path) == 8);
static_assert(alignof(Path) == 8);
static_assert(offsetof(Path, m_path) == 0);
static_assert(std::is_standard_layout_v<Path>);
static_assert(sizeof(PathRoundedRectStrategy) == 4);
static_assert(sizeof(PathElementType) == 1);
static_assert(sizeof(PathElement) == 28);
static_assert(alignof(PathElement) == 4);
static_assert(offsetof(PathElement, points) == 0);
static_assert(offsetof(PathElement, type) == 24);
static_assert(sizeof(PathApplierCallableWrapperVtable) == 24);
static_assert(offsetof(PathApplierCallableWrapperVtable, call) == 16);
static_assert(sizeof(PathApplierCallableWrapper) == 8);
static_assert(sizeof(PathApplierFunction) == 8);

}  // namespace WebCore

extern "C" {

void APS5_VABI _ZN7WebCore4PathC1Ev(WebCore::Path* self);
void APS5_VABI _ZN7WebCore4PathC2Ev(WebCore::Path* self);
void APS5_VABI _ZN7WebCore4PathC1ERKS0_(WebCore::Path* self, const WebCore::Path* other);
void APS5_VABI _ZN7WebCore4PathC2ERKS0_(WebCore::Path* self, const WebCore::Path* other);
void APS5_VABI _ZN7WebCore4PathC1EOS0_(WebCore::Path* self, WebCore::Path* other);
void APS5_VABI _ZN7WebCore4PathC2EOS0_(WebCore::Path* self, WebCore::Path* other);
void APS5_VABI _ZN7WebCore4PathD1Ev(WebCore::Path* self);
void APS5_VABI _ZN7WebCore4PathD2Ev(WebCore::Path* self);
WebCore::Path* APS5_VABI _ZN7WebCore4PathaSERKS0_(WebCore::Path* self, const WebCore::Path* other);
WebCore::Path* APS5_VABI _ZN7WebCore4PathaSEOS0_(WebCore::Path* self, WebCore::Path* other);

void APS5_VABI _ZN7WebCore4Path5clearEv(WebCore::Path* self);
void APS5_VABI _ZN7WebCore4Path6moveToERKNS_10FloatPointE(WebCore::Path* self, const WebCore::FloatPoint* point);
void APS5_VABI _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(WebCore::Path* self, const WebCore::FloatPoint* point);
void APS5_VABI _ZN7WebCore4Path14addQuadCurveToERKNS_10FloatPointES3_(WebCore::Path* self, const WebCore::FloatPoint* controlPoint, const WebCore::FloatPoint* endPoint);
void APS5_VABI _ZN7WebCore4Path16addBezierCurveToERKNS_10FloatPointES3_S3_(WebCore::Path* self, const WebCore::FloatPoint* controlPoint1, const WebCore::FloatPoint* controlPoint2, const WebCore::FloatPoint* endPoint);
void APS5_VABI _ZN7WebCore4Path14addRoundedRectERKNS_9FloatRectERKNS_9FloatSizeENS0_19RoundedRectStrategyE(WebCore::Path* self, const WebCore::FloatRect* rect, const WebCore::FloatSize* roundingRadii, WebCore::PathRoundedRectStrategy strategy);
void APS5_VABI _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(WebCore::Path* self, const WebCore::FloatRoundedRect* roundedRect, WebCore::PathRoundedRectStrategy strategy);
void APS5_VABI _ZN7WebCore4Path12closeSubpathEv(WebCore::Path* self);

bool APS5_VABI _ZNK7WebCore4Path6isNullEv(const WebCore::Path* self);
std::size_t APS5_VABI _ZNK7WebCore4Path12elementCountEv(const WebCore::Path* self);
WebCore::FloatRect APS5_VABI _ZNK7WebCore4Path16fastBoundingRectEv(const WebCore::Path* self);
void APS5_VABI _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(const WebCore::Path* self, const WebCore::PathApplierFunction* function);

}
