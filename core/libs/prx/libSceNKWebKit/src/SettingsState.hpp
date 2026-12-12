#pragma once

#include "prx/libSceNKWebKit/include/SettingsExports.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace NKWebKit {

struct StoredUrlState {
    std::optional<std::u16string> text;
    unsigned bits{0};
    unsigned userStart{0};
    unsigned userEnd{0};
    unsigned passwordEnd{0};
    unsigned hostEnd{0};
    unsigned pathAfterLastSlash{0};
    unsigned pathEnd{0};
    unsigned queryEnd{0};

    bool operator==(const StoredUrlState&) const = default;
};

struct WebCoreSettingsState {
    bool scriptEnabled{false};
    bool imagesEnabled{true};
    bool pluginsEnabled{false};
    bool showDebugBorders{false};
    bool coreMathMLEnabled{false};
    bool colorFilterEnabled{false};
    bool showRepaintCounter{false};
    bool webSecurityEnabled{true};
    bool needsSiteSpecificQuirks{false};
    bool webRTCEncryptionEnabled{true};
    bool usesBackForwardCache{false};
    bool dnsPrefetchingEnabled{false};
    bool textAreasAreResizable{false};
    bool visualViewportEnabled{false};
    bool simpleLineLayoutEnabled{true};
    bool loadsImagesAutomatically{false};
    bool asyncFrameScrollingEnabled{false};
    bool authorAndUserStylesEnabled{true};
    bool resourceUsageOverlayVisible{false};
    bool iceCandidateFilteringEnabled{true};
    bool acceleratedCompositingEnabled{true};
    bool asyncOverflowScrollingEnabled{false};
    bool shouldAllowUserInstalledFonts{true};
    bool fontFallbackPrefersPictographs{false};
    bool backgroundShouldExtendBeyondPage{false};
    bool punchOutWhiteBackgroundsInDarkMode{false};
    bool scrollingPerformanceLoggingEnabled{false};
    bool hiddenPageDOMTimerThrottlingEnabled{false};
    bool simpleLineLayoutDebugBordersEnabled{false};
    bool subpixelAntialiasedLayerTextEnabled{false};
    bool acceleratedCompositedAnimationsEnabled{true};
    bool coreImageAcceleratedFilterRenderEnabled{false};
    bool hiddenPageCSSAnimationSuspensionEnabled{false};
    bool clientCoordinatesRelativeToLayoutViewport{false};
    bool hiddenPageDOMTimerThrottlingAutoIncreases{false};

    int defaultFontSize{0};
    int minimumFontSize{0};
    int defaultFixedFontSize{0};
    int minimumLogicalFontSize{0};

    double layoutViewportHeightExpansionFactor{0.0};

    WebCoreAbi::FrameFlattening frameFlattening{WebCoreAbi::FrameFlattening::Disabled};
    WebCoreAbi::StorageBlockingPolicy storageBlockingPolicy{WebCoreAbi::StorageBlockingPolicy::AllowAllStorage};
    WebCoreAbi::ForcedAccessibilityValue forcedSupportsHighDynamicRangeValue{WebCoreAbi::ForcedAccessibilityValue::System};

    std::optional<std::u16string> mediaTypeOverride;
    StoredUrlState userStyleSheetLocation;

    std::optional<bool> imagesEnabledInspectorOverride;
    std::optional<bool> showDebugBordersInspectorOverride;
    std::optional<bool> showRepaintCounterInspectorOverride;
    std::optional<bool> mockCaptureDevicesEnabledInspectorOverride;
    std::optional<bool> authorAndUserStylesEnabledInspectorOverride;
    std::optional<bool> iceCandidateFilteringEnabledInspectorOverride;
};

WebCoreSettingsState WebCoreSettingsSnapshot(const void* self);
void WebCoreSettingsReset(const void* self);

}  // namespace NKWebKit
