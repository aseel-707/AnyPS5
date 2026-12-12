#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"
#include "prx/libSceNKWebKit/src/SettingsState.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

using NKWebKit::WebCoreAbi::ForcedAccessibilityValue;
using NKWebKit::WebCoreAbi::FrameFlattening;
using NKWebKit::WebCoreAbi::StorageBlockingPolicy;
using NKWebKit::WebCoreAbi::WtfOptionalBool;
using NKWebKit::WebCoreSettingsReset;
using NKWebKit::WebCoreSettingsSnapshot;
using NKWebKit::WebCoreSettingsState;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::URL;

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "Settings check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

struct GuardedPage {
    unsigned char* base = nullptr;
    std::size_t pageSize = 0;

    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS));
        Require(base != nullptr);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
        void* mapped = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
#endif
    }

    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;

    ~GuardedPage() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize);
#endif
    }

    unsigned char* Address() const { return base; }
};

template<typename Function>
void RequireGuestFault(Function&& function, const char* expectedName) {
    const auto before = NotImplementedCalls_nid_no_patch();
    errno = EINVAL;
    bool threw = false;
    try {
        function();
    } catch (const std::runtime_error& error) {
        threw = true;
        Require(std::strstr(error.what(), expectedName) != nullptr);
        Require(std::strstr(error.what(), "faults on") != nullptr);
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == before);
    Require(errno == EINVAL);
}

using BoolGetter = bool (APS5_VABI*)(const void*);
using BoolSetter = void (APS5_VABI*)(void*, bool);
using OverrideSetter = void (APS5_VABI*)(void*, WtfOptionalBool);
using IntSetter = void (APS5_VABI*)(void*, int);

void TestDefaultsAndGetterOverrides() {
    alignas(8) unsigned char settingsA[128]{};
    alignas(8) unsigned char settingsB[128]{};
    WebCoreSettingsReset(settingsA);
    WebCoreSettingsReset(settingsB);

    Require(!_ZNK7WebCore8Settings15isScriptEnabledEv(settingsA));
    Require(_ZNK7WebCore8Settings16areImagesEnabledEv(settingsA));
    Require(!_ZNK7WebCore8Settings16showDebugBordersEv(settingsA));
    Require(!_ZNK7WebCore8Settings18showRepaintCounterEv(settingsA));
    Require(_ZNK7WebCore8Settings18webSecurityEnabledEv(settingsA));
    Require(!_ZNK7WebCore8Settings23needsSiteSpecificQuirksEv(settingsA));
    Require(_ZNK7WebCore8Settings23webRTCEncryptionEnabledEv(settingsA));
    Require(_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(settingsA));
    Require(_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(settingsA));

    struct OverridePair {
        BoolGetter get;
        BoolSetter set;
        OverrideSetter setOverride;
        bool initial;
    };

    const OverridePair pairs[] = {
        {_ZNK7WebCore8Settings16areImagesEnabledEv,
            _ZN7WebCore8Settings16setImagesEnabledEb,
            _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE,
            true},
        {_ZNK7WebCore8Settings16showDebugBordersEv,
            _ZN7WebCore8Settings19setShowDebugBordersEb,
            _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE,
            false},
        {_ZNK7WebCore8Settings18showRepaintCounterEv,
            _ZN7WebCore8Settings21setShowRepaintCounterEb,
            _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE,
            false},
        {_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv,
            _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb,
            _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE,
            true},
        {_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv,
            _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb,
            _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE,
            true},
    };

    for (const auto& pair : pairs) {
        Require(pair.get(settingsA) == pair.initial);
        pair.set(settingsA, !pair.initial);
        Require(pair.get(settingsA) == !pair.initial);
        Require(pair.get(settingsB) == pair.initial);

        pair.setOverride(settingsA, WtfOptionalBool{true, pair.initial});
        Require(pair.get(settingsA) == pair.initial);
        pair.setOverride(settingsA, WtfOptionalBool{true, !pair.initial});
        Require(pair.get(settingsA) == !pair.initial);

        pair.set(settingsA, pair.initial);
        Require(pair.get(settingsA) == !pair.initial);

        pair.setOverride(settingsA, WtfOptionalBool{false, true});
        Require(pair.get(settingsA) == pair.initial);
    }

    _ZN7WebCore8Settings45setMockCaptureDevicesEnabledInspectorOverrideEN3WTF8OptionalIbEE(settingsA, WtfOptionalBool{true, true});
    Require(WebCoreSettingsSnapshot(settingsA).mockCaptureDevicesEnabledInspectorOverride == std::optional<bool>{true});
    _ZN7WebCore8Settings45setMockCaptureDevicesEnabledInspectorOverrideEN3WTF8OptionalIbEE(settingsA, WtfOptionalBool{true, false});
    Require(WebCoreSettingsSnapshot(settingsA).mockCaptureDevicesEnabledInspectorOverride == std::optional<bool>{false});
    _ZN7WebCore8Settings45setMockCaptureDevicesEnabledInspectorOverrideEN3WTF8OptionalIbEE(settingsA, WtfOptionalBool{false, true});
    Require(!WebCoreSettingsSnapshot(settingsA).mockCaptureDevicesEnabledInspectorOverride.has_value());

    WebCoreSettingsReset(settingsA);
    WebCoreSettingsReset(settingsB);
}

void TestAllBoolIntDoubleEnumSetters() {
    alignas(8) unsigned char settingsA[128]{};
    alignas(8) unsigned char settingsB[128]{};
    WebCoreSettingsReset(settingsA);
    WebCoreSettingsReset(settingsB);

    struct BoolFieldCase {
        BoolSetter set;
        bool WebCoreSettingsState::* field;
        bool initial;
    };

    const BoolFieldCase boolCases[] = {
        {_ZN7WebCore8Settings16setImagesEnabledEb, &WebCoreSettingsState::imagesEnabled, true},
        {_ZN7WebCore8Settings17setPluginsEnabledEb, &WebCoreSettingsState::pluginsEnabled, false},
        {_ZN7WebCore8Settings19setShowDebugBordersEb, &WebCoreSettingsState::showDebugBorders, false},
        {_ZN7WebCore8Settings20setCoreMathMLEnabledEb, &WebCoreSettingsState::coreMathMLEnabled, false},
        {_ZN7WebCore8Settings21setColorFilterEnabledEb, &WebCoreSettingsState::colorFilterEnabled, false},
        {_ZN7WebCore8Settings21setShowRepaintCounterEb, &WebCoreSettingsState::showRepaintCounter, false},
        {_ZN7WebCore8Settings23setUsesBackForwardCacheEb, &WebCoreSettingsState::usesBackForwardCache, false},
        {_ZN7WebCore8Settings24setDNSPrefetchingEnabledEb, &WebCoreSettingsState::dnsPrefetchingEnabled, false},
        {_ZN7WebCore8Settings24setTextAreasAreResizableEb, &WebCoreSettingsState::textAreasAreResizable, false},
        {_ZN7WebCore8Settings24setVisualViewportEnabledEb, &WebCoreSettingsState::visualViewportEnabled, false},
        {_ZN7WebCore8Settings26setSimpleLineLayoutEnabledEb, &WebCoreSettingsState::simpleLineLayoutEnabled, true},
        {_ZN7WebCore8Settings27setLoadsImagesAutomaticallyEb, &WebCoreSettingsState::loadsImagesAutomatically, false},
        {_ZN7WebCore8Settings29setAsyncFrameScrollingEnabledEb, &WebCoreSettingsState::asyncFrameScrollingEnabled, false},
        {_ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb, &WebCoreSettingsState::authorAndUserStylesEnabled, true},
        {_ZN7WebCore8Settings30setResourceUsageOverlayVisibleEb, &WebCoreSettingsState::resourceUsageOverlayVisible, false},
        {_ZN7WebCore8Settings31setICECandidateFilteringEnabledEb, &WebCoreSettingsState::iceCandidateFilteringEnabled, true},
        {_ZN7WebCore8Settings32setAcceleratedCompositingEnabledEb, &WebCoreSettingsState::acceleratedCompositingEnabled, true},
        {_ZN7WebCore8Settings32setAsyncOverflowScrollingEnabledEb, &WebCoreSettingsState::asyncOverflowScrollingEnabled, false},
        {_ZN7WebCore8Settings32setShouldAllowUserInstalledFontsEb, &WebCoreSettingsState::shouldAllowUserInstalledFonts, true},
        {_ZN7WebCore8Settings33setFontFallbackPrefersPictographsEb, &WebCoreSettingsState::fontFallbackPrefersPictographs, false},
        {_ZN7WebCore8Settings35setBackgroundShouldExtendBeyondPageEb, &WebCoreSettingsState::backgroundShouldExtendBeyondPage, false},
        {_ZN7WebCore8Settings37setPunchOutWhiteBackgroundsInDarkModeEb, &WebCoreSettingsState::punchOutWhiteBackgroundsInDarkMode, false},
        {_ZN7WebCore8Settings37setScrollingPerformanceLoggingEnabledEb, &WebCoreSettingsState::scrollingPerformanceLoggingEnabled, false},
        {_ZN7WebCore8Settings38setHiddenPageDOMTimerThrottlingEnabledEb, &WebCoreSettingsState::hiddenPageDOMTimerThrottlingEnabled, false},
        {_ZN7WebCore8Settings38setSimpleLineLayoutDebugBordersEnabledEb, &WebCoreSettingsState::simpleLineLayoutDebugBordersEnabled, false},
        {_ZN7WebCore8Settings38setSubpixelAntialiasedLayerTextEnabledEb, &WebCoreSettingsState::subpixelAntialiasedLayerTextEnabled, false},
        {_ZN7WebCore8Settings41setAcceleratedCompositedAnimationsEnabledEb, &WebCoreSettingsState::acceleratedCompositedAnimationsEnabled, true},
        {_ZN7WebCore8Settings42setCoreImageAcceleratedFilterRenderEnabledEb, &WebCoreSettingsState::coreImageAcceleratedFilterRenderEnabled, false},
        {_ZN7WebCore8Settings42setHiddenPageCSSAnimationSuspensionEnabledEb, &WebCoreSettingsState::hiddenPageCSSAnimationSuspensionEnabled, false},
        {_ZN7WebCore8Settings44setClientCoordinatesRelativeToLayoutViewportEb, &WebCoreSettingsState::clientCoordinatesRelativeToLayoutViewport, false},
        {_ZN7WebCore8Settings44setHiddenPageDOMTimerThrottlingAutoIncreasesEb, &WebCoreSettingsState::hiddenPageDOMTimerThrottlingAutoIncreases, false},
    };

    for (const auto& entry : boolCases) {
        Require(WebCoreSettingsSnapshot(settingsA).*entry.field == entry.initial);
        entry.set(settingsA, !entry.initial);
        Require(WebCoreSettingsSnapshot(settingsA).*entry.field == !entry.initial);
        Require(WebCoreSettingsSnapshot(settingsB).*entry.field == entry.initial);
        entry.set(settingsA, entry.initial);
        Require(WebCoreSettingsSnapshot(settingsA).*entry.field == entry.initial);
    }

    struct IntFieldCase {
        IntSetter set;
        int WebCoreSettingsState::* field;
        int value;
    };

    const IntFieldCase intCases[] = {
        {_ZN7WebCore8Settings18setDefaultFontSizeEi, &WebCoreSettingsState::defaultFontSize, 16},
        {_ZN7WebCore8Settings18setMinimumFontSizeEi, &WebCoreSettingsState::minimumFontSize, 9},
        {_ZN7WebCore8Settings23setDefaultFixedFontSizeEi, &WebCoreSettingsState::defaultFixedFontSize, 13},
        {_ZN7WebCore8Settings25setMinimumLogicalFontSizeEi, &WebCoreSettingsState::minimumLogicalFontSize, 10},
    };

    for (const auto& entry : intCases) {
        Require(WebCoreSettingsSnapshot(settingsA).*entry.field == 0);
        entry.set(settingsA, entry.value);
        Require(WebCoreSettingsSnapshot(settingsA).*entry.field == entry.value);
        Require(WebCoreSettingsSnapshot(settingsB).*entry.field == 0);
    }

    _ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd(settingsA, 1.75);
    Require(WebCoreSettingsSnapshot(settingsA).layoutViewportHeightExpansionFactor == 1.75);
    Require(WebCoreSettingsSnapshot(settingsB).layoutViewportHeightExpansionFactor == 0.0);

    _ZN7WebCore8Settings18setFrameFlatteningENS_15FrameFlatteningE(settingsA, FrameFlattening::FullyEnabled);
    Require(WebCoreSettingsSnapshot(settingsA).frameFlattening == FrameFlattening::FullyEnabled);
    Require(WebCoreSettingsSnapshot(settingsB).frameFlattening == FrameFlattening::Disabled);

    _ZN7WebCore8Settings24setStorageBlockingPolicyENS_14SecurityOrigin21StorageBlockingPolicyE(settingsA, StorageBlockingPolicy::BlockThirdPartyStorage);
    Require(WebCoreSettingsSnapshot(settingsA).storageBlockingPolicy == StorageBlockingPolicy::BlockThirdPartyStorage);
    Require(WebCoreSettingsSnapshot(settingsB).storageBlockingPolicy == StorageBlockingPolicy::AllowAllStorage);

    _ZN7WebCore8Settings38setForcedSupportsHighDynamicRangeValueENS_12SettingsBase24ForcedAccessibilityValueE(settingsA, ForcedAccessibilityValue::On);
    Require(WebCoreSettingsSnapshot(settingsA).forcedSupportsHighDynamicRangeValue == ForcedAccessibilityValue::On);
    Require(WebCoreSettingsSnapshot(settingsB).forcedSupportsHighDynamicRangeValue == ForcedAccessibilityValue::System);

    WebCoreSettingsReset(settingsA);
    WebCoreSettingsReset(settingsB);
}

void TestStringAndUrlSetters() {
    alignas(8) unsigned char settings[128]{};
    WebCoreSettingsReset(settings);

    {
        const unsigned char latin1[] = "print";
        StringImpl impl{2, 5, latin1, 4};
        String mediaType;
        mediaType.impl = &impl;
        _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &mediaType);
        mediaType.impl = nullptr;
        Require(WebCoreSettingsSnapshot(settings).mediaTypeOverride == std::optional<std::u16string>{u"print"});
    }

    {
        const char16_t wide[] = u"screen\u00e9";
        StringImpl impl{2, 7, wide, 0};
        String mediaType;
        mediaType.impl = &impl;
        _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &mediaType);
        mediaType.impl = nullptr;
        Require(WebCoreSettingsSnapshot(settings).mediaTypeOverride == std::optional<std::u16string>{u"screen\u00e9"});
    }

    {
        String nullMediaType;
        _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &nullMediaType);
        Require(!WebCoreSettingsSnapshot(settings).mediaTypeOverride.has_value());
    }

    {
        const unsigned char urlChars[] = "https://example.com/user.css";
        StringImpl impl{2, 28, urlChars, 4};
        URL url{};
        url.impl = &impl;
        url.bits = 1;
        url.userStart = 8;
        url.userEnd = 8;
        url.passwordEnd = 8;
        url.hostEnd = 19;
        url.pathAfterLastSlash = 20;
        url.pathEnd = 28;
        url.queryEnd = 28;
        _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(settings, &url);
        const auto snapshot = WebCoreSettingsSnapshot(settings);
        Require(snapshot.userStyleSheetLocation.text == std::optional<std::u16string>{u"https://example.com/user.css"});
        Require(snapshot.userStyleSheetLocation.bits == 1);
        Require(snapshot.userStyleSheetLocation.hostEnd == 19);
        Require(snapshot.userStyleSheetLocation.pathEnd == 28);
    }

    {
        URL emptyUrl{};
        _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(settings, &emptyUrl);
        const auto snapshot = WebCoreSettingsSnapshot(settings);
        Require(!snapshot.userStyleSheetLocation.text.has_value());
        Require(snapshot.userStyleSheetLocation.bits == 0);
    }

    WebCoreSettingsReset(settings);
}

void TestGuestPointerFaults() {
    GuardedPage guard;
    alignas(8) unsigned char settings[128]{};
    WebCoreSettingsReset(settings);

    RequireGuestFault([] { _ZNK7WebCore8Settings15isScriptEnabledEv(nullptr); }, "_ZNK7WebCore8Settings15isScriptEnabledEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings15isScriptEnabledEv(guard.Address()); }, "_ZNK7WebCore8Settings15isScriptEnabledEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings16areImagesEnabledEv(nullptr); }, "_ZNK7WebCore8Settings16areImagesEnabledEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings16showDebugBordersEv(guard.Address()); }, "_ZNK7WebCore8Settings16showDebugBordersEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings18showRepaintCounterEv(nullptr); }, "_ZNK7WebCore8Settings18showRepaintCounterEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings18webSecurityEnabledEv(guard.Address()); }, "_ZNK7WebCore8Settings18webSecurityEnabledEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings23needsSiteSpecificQuirksEv(nullptr); }, "_ZNK7WebCore8Settings23needsSiteSpecificQuirksEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings23webRTCEncryptionEnabledEv(guard.Address()); }, "_ZNK7WebCore8Settings23webRTCEncryptionEnabledEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(nullptr); }, "_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(guard.Address()); }, "_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv");

    RequireGuestFault([] { _ZN7WebCore8Settings16setImagesEnabledEb(nullptr, false); }, "_ZN7WebCore8Settings16setImagesEnabledEb");
    RequireGuestFault([&] { _ZN7WebCore8Settings16setImagesEnabledEb(guard.Address(), false); }, "_ZN7WebCore8Settings16setImagesEnabledEb");
    RequireGuestFault([] { _ZN7WebCore8Settings18setDefaultFontSizeEi(nullptr, 18); }, "_ZN7WebCore8Settings18setDefaultFontSizeEi");
    RequireGuestFault([&] { _ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd(guard.Address(), 2.0); }, "_ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd");
    RequireGuestFault([] { _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(nullptr, WtfOptionalBool{true, false}); }, "_ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE");

    const unsigned char initialChars[] = "tv";
    StringImpl initialImpl{2, 2, initialChars, 4};
    String initialMedia;
    initialMedia.impl = &initialImpl;
    _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &initialMedia);
    initialMedia.impl = nullptr;

    RequireGuestFault([&] {
        _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, nullptr);
    }, "_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE");
    RequireGuestFault([&] {
        _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, reinterpret_cast<const String*>(guard.Address()));
    }, "_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE");
    {
        String badImpl;
        badImpl.impl = reinterpret_cast<StringImpl*>(guard.Address());
        RequireGuestFault([&] {
            _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &badImpl);
        }, "_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE");
        badImpl.impl = nullptr;
    }
    {
        StringImpl badDataImpl{2, 8, guard.Address(), 4};
        String badData;
        badData.impl = &badDataImpl;
        RequireGuestFault([&] {
            _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &badData);
        }, "_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE");
        badData.impl = nullptr;
    }
    {
        StringImpl oversizedImpl{2, 0x200000u, initialChars, 4};
        String oversized;
        oversized.impl = &oversizedImpl;
        RequireGuestFault([&] {
            _ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE(settings, &oversized);
        }, "_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE");
        oversized.impl = nullptr;
    }
    Require(WebCoreSettingsSnapshot(settings).mediaTypeOverride == std::optional<std::u16string>{u"tv"});

    RequireGuestFault([&] {
        _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(settings, nullptr);
    }, "_ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE");
    RequireGuestFault([&] {
        _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(settings, reinterpret_cast<const URL*>(guard.Address()));
    }, "_ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE");
    {
        URL badUrl{};
        badUrl.impl = reinterpret_cast<StringImpl*>(guard.Address());
        RequireGuestFault([&] {
            _ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE(settings, &badUrl);
        }, "_ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE");
    }

    WebCoreSettingsReset(settings);
}

}  // namespace

int main() {
    TestDefaultsAndGetterOverrides();
    TestAllBoolIntDoubleEnumSetters();
    TestStringAndUrlSetters();
    TestGuestPointerFaults();
    std::puts("WebCore::Settings tests passed");
    return 0;
}
