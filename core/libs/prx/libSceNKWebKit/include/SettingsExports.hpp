#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace NKWebKit::WebCoreAbi {

struct WtfOptionalBool {
    bool engaged{false};
    bool value{false};
};

enum class FrameFlattening : std::uint8_t {
    Disabled = 0,
    EnabledForNonFullScreenIFrames = 1,
    FullyEnabled = 2,
};

enum class StorageBlockingPolicy : int {
    AllowAllStorage = 0,
    BlockThirdPartyStorage = 1,
    BlockAllStorage = 2,
};

enum class ForcedAccessibilityValue : std::uint8_t {
    System = 0,
    On = 1,
    Off = 2,
};

static_assert(sizeof(WtfOptionalBool) == 2);
static_assert(alignof(WtfOptionalBool) == 1);
static_assert(offsetof(WtfOptionalBool, engaged) == 0);
static_assert(offsetof(WtfOptionalBool, value) == 1);
static_assert(std::is_trivially_copyable_v<WtfOptionalBool>);
static_assert(sizeof(FrameFlattening) == 1);
static_assert(sizeof(StorageBlockingPolicy) == 4);
static_assert(sizeof(ForcedAccessibilityValue) == 1);

}  // namespace NKWebKit::WebCoreAbi

extern "C" {

bool APS5_VABI _ZNK7WebCore8Settings15isScriptEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings16areImagesEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings16showDebugBordersEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings18showRepaintCounterEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings18webSecurityEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings23needsSiteSpecificQuirksEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings23webRTCEncryptionEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(const void* self);
bool APS5_VABI _ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(const void* self);

void APS5_VABI _ZN7WebCore8Settings16setImagesEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings17setPluginsEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings18setDefaultFontSizeEi(void* self, int size);
void APS5_VABI _ZN7WebCore8Settings18setFrameFlatteningENS_15FrameFlatteningE(void* self, NKWebKit::WebCoreAbi::FrameFlattening flattening);
void APS5_VABI _ZN7WebCore8Settings18setMinimumFontSizeEi(void* self, int size);
void APS5_VABI _ZN7WebCore8Settings19setShowDebugBordersEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings20setCoreMathMLEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(void* self, const NKWebKit::WtfAbi::String* mediaTypeOverride);
void APS5_VABI _ZN7WebCore8Settings21setColorFilterEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings21setShowRepaintCounterEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings23setDefaultFixedFontSizeEi(void* self, int size);
void APS5_VABI _ZN7WebCore8Settings23setUsesBackForwardCacheEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings24setDNSPrefetchingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings24setStorageBlockingPolicyENS_14SecurityOrigin21StorageBlockingPolicyE(void* self, NKWebKit::WebCoreAbi::StorageBlockingPolicy policy);
void APS5_VABI _ZN7WebCore8Settings24setTextAreasAreResizableEb(void* self, bool resizable);
void APS5_VABI _ZN7WebCore8Settings24setVisualViewportEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings25setMinimumLogicalFontSizeEi(void* self, int size);
void APS5_VABI _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(void* self, const NKWebKit::WtfAbi::URL* location);
void APS5_VABI _ZN7WebCore8Settings26setSimpleLineLayoutEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings27setLoadsImagesAutomaticallyEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings29setAsyncFrameScrollingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings30setResourceUsageOverlayVisibleEb(void* self, bool visible);
void APS5_VABI _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings32setAcceleratedCompositingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings32setAsyncOverflowScrollingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings32setShouldAllowUserInstalledFontsEb(void* self, bool allow);
void APS5_VABI _ZN7WebCore8Settings33setFontFallbackPrefersPictographsEb(void* self, bool prefer);
void APS5_VABI _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);
void APS5_VABI _ZN7WebCore8Settings35setBackgroundShouldExtendBeyondPageEb(void* self, bool extend);
void APS5_VABI _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);
void APS5_VABI _ZN7WebCore8Settings37setPunchOutWhiteBackgroundsInDarkModeEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings37setScrollingPerformanceLoggingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings38setForcedSupportsHighDynamicRangeValueENS_12SettingsBase24ForcedAccessibilityValueE(void* self, NKWebKit::WebCoreAbi::ForcedAccessibilityValue value);
void APS5_VABI _ZN7WebCore8Settings38setHiddenPageDOMTimerThrottlingEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd(void* self, double factor);
void APS5_VABI _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);
void APS5_VABI _ZN7WebCore8Settings38setSimpleLineLayoutDebugBordersEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings38setSubpixelAntialiasedLayerTextEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings41setAcceleratedCompositedAnimationsEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings42setCoreImageAcceleratedFilterRenderEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings42setHiddenPageCSSAnimationSuspensionEnabledEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings44setClientCoordinatesRelativeToLayoutViewportEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings44setHiddenPageDOMTimerThrottlingAutoIncreasesEb(void* self, bool enabled);
void APS5_VABI _ZN7WebCore8Settings45setMockCaptureDevicesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);
void APS5_VABI _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);
void APS5_VABI _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, NKWebKit::WebCoreAbi::WtfOptionalBool overrideValue);

}
