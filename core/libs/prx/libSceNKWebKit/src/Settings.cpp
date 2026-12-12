#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/SettingsExports.hpp"
#include "prx/libSceNKWebKit/src/SettingsState.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using NKWebKit::StoredUrlState;
using NKWebKit::WebCoreAbi::ForcedAccessibilityValue;
using NKWebKit::WebCoreAbi::FrameFlattening;
using NKWebKit::WebCoreAbi::StorageBlockingPolicy;
using NKWebKit::WebCoreAbi::WtfOptionalBool;
using NKWebKit::WebCoreSettingsState;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::URL;

constexpr std::size_t kMaxSettingStringLength = 1u << 20;

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() noexcept { errno = savedErrno; }
};

bool ValidSpan(const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    if (!source) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(source);
    return bytes - 1 <= std::numeric_limits<std::uintptr_t>::max() - address;
}

bool CopyInBytes(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    if (!ValidSpan(source, bytes)) return false;
    const ErrnoGuard guard;
    GuestArena::GuestArenaPrepareHostRead_nid_no_patch(source, bytes);
    return GuestReadable_nid_no_patch(source, bytes) &&
        GuestCopyIn_nid_no_patch(destination, source, bytes);
}

template<typename T>
bool CopyInValue(const void* source, T& out) {
    return CopyInBytes(&out, source, sizeof(T));
}

void ValidateSettingsSelf(const void* self, const char* function) {
    std::uintptr_t probe = 0;
    if (!CopyInValue(self, probe)) GuestFault_nid_no_patch(function);
}

std::optional<std::u16string> ReadGuestStringImpl(const StringImpl* guestImpl, const char* function) {
    if (!guestImpl) return std::nullopt;
    StringImpl header{};
    if (!CopyInValue(guestImpl, header)) GuestFault_nid_no_patch(function);
    if (header.length == 0) return std::u16string{};
    if (header.length > kMaxSettingStringLength) GuestFault_nid_no_patch(function);
    const bool is8Bit = (header.hashAndFlags & 4u) != 0;
    const std::size_t unitSize = is8Bit ? 1u : sizeof(char16_t);
    if (!header.data || static_cast<std::size_t>(header.length) > std::numeric_limits<std::size_t>::max() / unitSize)
        GuestFault_nid_no_patch(function);
    const std::size_t byteCount = static_cast<std::size_t>(header.length) * unitSize;
    if (!ValidSpan(header.data, byteCount)) GuestFault_nid_no_patch(function);
    {
        const ErrnoGuard guard;
        GuestArena::GuestArenaPrepareHostRead_nid_no_patch(header.data, byteCount);
        if (!GuestReadable_nid_no_patch(header.data, byteCount)) GuestFault_nid_no_patch(function);
    }
    std::u16string result;
    result.resize(header.length);
    if (is8Bit) {
        std::vector<unsigned char> narrow(header.length);
        if (!CopyInBytes(narrow.data(), header.data, byteCount)) GuestFault_nid_no_patch(function);
        for (unsigned i = 0; i < header.length; ++i) result[i] = static_cast<char16_t>(narrow[i]);
    } else {
        if (!CopyInBytes(result.data(), header.data, byteCount)) GuestFault_nid_no_patch(function);
    }
    return result;
}

std::optional<std::u16string> ReadGuestString(const String* source, const char* function) {
    StringImpl* impl = nullptr;
    if (!CopyInValue(source, impl)) GuestFault_nid_no_patch(function);
    return ReadGuestStringImpl(impl, function);
}

StoredUrlState ReadGuestUrl(const URL* source, const char* function) {
    URL copy{};
    if (!CopyInValue(source, copy)) GuestFault_nid_no_patch(function);
    StoredUrlState state;
    state.text = ReadGuestStringImpl(copy.impl, function);
    state.bits = copy.bits;
    state.userStart = copy.userStart;
    state.userEnd = copy.userEnd;
    state.passwordEnd = copy.passwordEnd;
    state.hostEnd = copy.hostEnd;
    state.pathAfterLastSlash = copy.pathAfterLastSlash;
    state.pathEnd = copy.pathEnd;
    state.queryEnd = copy.queryEnd;
    return state;
}

std::optional<bool> DecodeOptionalBool(WtfOptionalBool input) {
    if (!input.engaged) return std::nullopt;
    return input.value;
}

struct SettingsRegistry {
    std::mutex mutex;
    std::unordered_map<const void*, WebCoreSettingsState> states;
};

SettingsRegistry& Registry() {
    static SettingsRegistry registry;
    return registry;
}

template<typename Getter>
bool ReadSetting(const void* self, const char* function, Getter&& getter) {
    ValidateSettingsSelf(self, function);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto it = registry.states.find(self);
    if (it == registry.states.end()) {
        const WebCoreSettingsState defaults{};
        return getter(defaults);
    }
    return getter(it->second);
}

template<typename T>
void WriteSettingField(void* self, const char* function, T WebCoreSettingsState::* field, T value) {
    ValidateSettingsSelf(self, function);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto& state = registry.states[self];
    state.*field = std::move(value);
}

}  // namespace

namespace NKWebKit {

WebCoreSettingsState WebCoreSettingsSnapshot(const void* self) {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto it = registry.states.find(self);
    if (it == registry.states.end()) return WebCoreSettingsState{};
    return it->second;
}

void WebCoreSettingsReset(const void* self) {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.states.erase(self);
}

}  // namespace NKWebKit

extern "C" {

bool APS5_VABI _ZNK7WebCore8Settings15isScriptEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.scriptEnabled;
    });
}

bool APS5_VABI _ZNK7WebCore8Settings16areImagesEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.imagesEnabledInspectorOverride.value_or(state.imagesEnabled);
    });
}

bool APS5_VABI _ZNK7WebCore8Settings16showDebugBordersEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.showDebugBordersInspectorOverride.value_or(state.showDebugBorders);
    });
}

bool APS5_VABI _ZNK7WebCore8Settings18showRepaintCounterEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.showRepaintCounterInspectorOverride.value_or(state.showRepaintCounter);
    });
}

bool APS5_VABI _ZNK7WebCore8Settings18webSecurityEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.webSecurityEnabled;
    });
}

bool APS5_VABI _ZNK7WebCore8Settings23needsSiteSpecificQuirksEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.needsSiteSpecificQuirks;
    });
}

bool APS5_VABI _ZNK7WebCore8Settings23webRTCEncryptionEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.webRTCEncryptionEnabled;
    });
}

bool APS5_VABI _ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.authorAndUserStylesEnabledInspectorOverride.value_or(state.authorAndUserStylesEnabled);
    });
}

bool APS5_VABI _ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(const void* self) {
    return ReadSetting(self, __func__, [](const WebCoreSettingsState& state) {
        return state.iceCandidateFilteringEnabledInspectorOverride.value_or(state.iceCandidateFilteringEnabled);
    });
}

void APS5_VABI _ZN7WebCore8Settings16setImagesEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::imagesEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings17setPluginsEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::pluginsEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings18setDefaultFontSizeEi(void* self, int size) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::defaultFontSize, size);
}

void APS5_VABI _ZN7WebCore8Settings18setFrameFlatteningENS_15FrameFlatteningE(void* self, FrameFlattening flattening) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::frameFlattening, flattening);
}

void APS5_VABI _ZN7WebCore8Settings18setMinimumFontSizeEi(void* self, int size) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::minimumFontSize, size);
}

void APS5_VABI _ZN7WebCore8Settings19setShowDebugBordersEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showDebugBorders, enabled);
}

void APS5_VABI _ZN7WebCore8Settings20setCoreMathMLEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::coreMathMLEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(void* self, const String* mediaTypeOverride) {
    ValidateSettingsSelf(self, __func__);
    auto parsed = ReadGuestString(mediaTypeOverride, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.states[self].mediaTypeOverride = std::move(parsed);
}

void APS5_VABI _ZN7WebCore8Settings21setColorFilterEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::colorFilterEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings21setShowRepaintCounterEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showRepaintCounter, enabled);
}

void APS5_VABI _ZN7WebCore8Settings23setDefaultFixedFontSizeEi(void* self, int size) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::defaultFixedFontSize, size);
}

void APS5_VABI _ZN7WebCore8Settings23setUsesBackForwardCacheEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::usesBackForwardCache, enabled);
}

void APS5_VABI _ZN7WebCore8Settings24setDNSPrefetchingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::dnsPrefetchingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings24setStorageBlockingPolicyENS_14SecurityOrigin21StorageBlockingPolicyE(void* self, StorageBlockingPolicy policy) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::storageBlockingPolicy, policy);
}

void APS5_VABI _ZN7WebCore8Settings24setTextAreasAreResizableEb(void* self, bool resizable) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::textAreasAreResizable, resizable);
}

void APS5_VABI _ZN7WebCore8Settings24setVisualViewportEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::visualViewportEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings25setMinimumLogicalFontSizeEi(void* self, int size) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::minimumLogicalFontSize, size);
}

void APS5_VABI _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(void* self, const URL* location) {
    ValidateSettingsSelf(self, __func__);
    auto parsed = ReadGuestUrl(location, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.states[self].userStyleSheetLocation = std::move(parsed);
}

void APS5_VABI _ZN7WebCore8Settings26setSimpleLineLayoutEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::simpleLineLayoutEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings27setLoadsImagesAutomaticallyEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::loadsImagesAutomatically, enabled);
}

void APS5_VABI _ZN7WebCore8Settings29setAsyncFrameScrollingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::asyncFrameScrollingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::authorAndUserStylesEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings30setResourceUsageOverlayVisibleEb(void* self, bool visible) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::resourceUsageOverlayVisible, visible);
}

void APS5_VABI _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::iceCandidateFilteringEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings32setAcceleratedCompositingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::acceleratedCompositingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings32setAsyncOverflowScrollingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::asyncOverflowScrollingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings32setShouldAllowUserInstalledFontsEb(void* self, bool allow) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::shouldAllowUserInstalledFonts, allow);
}

void APS5_VABI _ZN7WebCore8Settings33setFontFallbackPrefersPictographsEb(void* self, bool prefer) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::fontFallbackPrefersPictographs, prefer);
}

void APS5_VABI _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::imagesEnabledInspectorOverride, DecodeOptionalBool(overrideValue));
}

void APS5_VABI _ZN7WebCore8Settings35setBackgroundShouldExtendBeyondPageEb(void* self, bool extend) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::backgroundShouldExtendBeyondPage, extend);
}

void APS5_VABI _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showDebugBordersInspectorOverride, DecodeOptionalBool(overrideValue));
}

void APS5_VABI _ZN7WebCore8Settings37setPunchOutWhiteBackgroundsInDarkModeEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::punchOutWhiteBackgroundsInDarkMode, enabled);
}

void APS5_VABI _ZN7WebCore8Settings37setScrollingPerformanceLoggingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::scrollingPerformanceLoggingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings38setForcedSupportsHighDynamicRangeValueENS_12SettingsBase24ForcedAccessibilityValueE(void* self, ForcedAccessibilityValue value) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::forcedSupportsHighDynamicRangeValue, value);
}

void APS5_VABI _ZN7WebCore8Settings38setHiddenPageDOMTimerThrottlingEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::hiddenPageDOMTimerThrottlingEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd(void* self, double factor) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::layoutViewportHeightExpansionFactor, factor);
}

void APS5_VABI _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showRepaintCounterInspectorOverride, DecodeOptionalBool(overrideValue));
}

void APS5_VABI _ZN7WebCore8Settings38setSimpleLineLayoutDebugBordersEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::simpleLineLayoutDebugBordersEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings38setSubpixelAntialiasedLayerTextEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::subpixelAntialiasedLayerTextEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings41setAcceleratedCompositedAnimationsEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::acceleratedCompositedAnimationsEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings42setCoreImageAcceleratedFilterRenderEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::coreImageAcceleratedFilterRenderEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings42setHiddenPageCSSAnimationSuspensionEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::hiddenPageCSSAnimationSuspensionEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings44setClientCoordinatesRelativeToLayoutViewportEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::clientCoordinatesRelativeToLayoutViewport, enabled);
}

void APS5_VABI _ZN7WebCore8Settings44setHiddenPageDOMTimerThrottlingAutoIncreasesEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::hiddenPageDOMTimerThrottlingAutoIncreases, enabled);
}

void APS5_VABI _ZN7WebCore8Settings45setMockCaptureDevicesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::mockCaptureDevicesEnabledInspectorOverride, DecodeOptionalBool(overrideValue));
}

void APS5_VABI _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::authorAndUserStylesEnabledInspectorOverride, DecodeOptionalBool(overrideValue));
}

void APS5_VABI _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE(void* self, WtfOptionalBool overrideValue) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::iceCandidateFilteringEnabledInspectorOverride, DecodeOptionalBool(overrideValue));
}

}
