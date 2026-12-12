#pragma once

#include "SceTypes.hpp"

#include <cstddef>
#include <type_traits>

namespace NKWebKit::WebCoreAbi {

struct WtfOptionalBool {
    bool engaged{false};
    bool value{false};
};

static_assert(sizeof(WtfOptionalBool) == 2);
static_assert(alignof(WtfOptionalBool) == 1);
static_assert(offsetof(WtfOptionalBool, engaged) == 0);
static_assert(offsetof(WtfOptionalBool, value) == 1);
static_assert(std::is_trivially_copyable_v<WtfOptionalBool>);

}  // namespace NKWebKit::WebCoreAbi

extern "C" {

bool APS5_VABI _ZNK7WebCore8Settings16areImagesEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings16showDebugBordersEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings18showRepaintCounterEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(const void* self);

void APS5_VABI _ZN7WebCore8Settings16setImagesEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings19setShowDebugBordersEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings21setShowRepaintCounterEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb(void* self, bool enabled);

void APS5_VABI _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const NKWebKit::WebCoreAbi::WtfOptionalBool* overrideValue);
void APS5_VABI _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const NKWebKit::WebCoreAbi::WtfOptionalBool* overrideValue);
void APS5_VABI _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const NKWebKit::WebCoreAbi::WtfOptionalBool* overrideValue);
void APS5_VABI _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const NKWebKit::WebCoreAbi::WtfOptionalBool* overrideValue);
void APS5_VABI _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const NKWebKit::WebCoreAbi::WtfOptionalBool* overrideValue);

}
