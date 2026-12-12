#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"
#include "prx/libSceNKWebKit/src/SettingsBaseAbi.hpp"
#include "prx/libSceNKWebKit/src/SettingsState.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

using NKWebKit::kMaxTrackedSettingsInstances;
using NKWebKit::WebCoreAbi::WtfOptionalBool;
using NKWebKit::WebCoreSettingsClearAll;
using NKWebKit::WebCoreSettingsReset;
using NKWebKit::WebCoreSettingsTrackedCount;

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "Settings check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

struct FakeSettings {
    std::uintptr_t vptr{0x1000};
    std::uintptr_t page{0};
    std::uint64_t padding[14]{};
};

static_assert(offsetof(FakeSettings, page) == NKWebKit::SettingsBaseAbi::kPageOffset);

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

struct MappedPage {
    unsigned char* base = nullptr;
    std::size_t pageSize = 0;

    MappedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
        void* mapped = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
#endif
    }

    MappedPage(const MappedPage&) = delete;
    MappedPage& operator=(const MappedPage&) = delete;

    void Release() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize);
#endif
        base = nullptr;
    }

    ~MappedPage() { Release(); }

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

template<typename Function>
void RequireNotImplemented(Function&& function, const char* expectedName) {
    const auto before = NotImplementedCalls_nid_no_patch();
    errno = EINVAL;
    bool threw = false;
    try {
        function();
    } catch (const std::runtime_error& error) {
        threw = true;
        Require(std::strstr(error.what(), expectedName) != nullptr);
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == before + 1);
    Require(errno == EINVAL);
}

using BoolGetter = bool (APS5_VABI*)(const void*);
using BoolSetter = void (APS5_VABI*)(void*, bool);
using OverrideSetter = void (APS5_VABI*)(void*, const WtfOptionalBool*);

struct SettingTriple {
    BoolGetter get;
    BoolSetter set;
    OverrideSetter setOverride;
    const char* setName;
    const char* overrideName;
    bool initial;
};

constexpr SettingTriple kTriples[] = {
    {_ZNK7WebCore8Settings16areImagesEnabledEv,
        _ZN7WebCore8Settings16setImagesEnabledEb,
        _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE,
        "_ZN7WebCore8Settings16setImagesEnabledEb",
        "_ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE",
        true},
    {_ZNK7WebCore8Settings16showDebugBordersEv,
        _ZN7WebCore8Settings19setShowDebugBordersEb,
        _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE,
        "_ZN7WebCore8Settings19setShowDebugBordersEb",
        "_ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE",
        false},
    {_ZNK7WebCore8Settings18showRepaintCounterEv,
        _ZN7WebCore8Settings21setShowRepaintCounterEb,
        _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE,
        "_ZN7WebCore8Settings21setShowRepaintCounterEb",
        "_ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE",
        false},
    {_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv,
        _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb,
        _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE,
        "_ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb",
        "_ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE",
        true},
    {_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv,
        _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb,
        _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE,
        "_ZN7WebCore8Settings31setICECandidateFilteringEnabledEb",
        "_ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE",
        true},
};

void TestDefaultsAndGetterOverrides() {
    WebCoreSettingsClearAll();
    FakeSettings settingsA{};
    FakeSettings settingsB{};

    for (const auto& triple : kTriples) {
        Require(triple.get(&settingsA) == triple.initial);
        Require(WebCoreSettingsTrackedCount() == 0);

        triple.set(&settingsA, !triple.initial);
        Require(triple.get(&settingsA) == !triple.initial);
        Require(triple.get(&settingsB) == triple.initial);
        Require(WebCoreSettingsTrackedCount() == 1);

        const WtfOptionalBool forceInitial{true, triple.initial};
        triple.setOverride(&settingsA, &forceInitial);
        Require(triple.get(&settingsA) == triple.initial);

        const WtfOptionalBool forceFlipped{true, !triple.initial};
        triple.setOverride(&settingsA, &forceFlipped);
        Require(triple.get(&settingsA) == !triple.initial);

        triple.set(&settingsA, triple.initial);
        Require(triple.get(&settingsA) == !triple.initial);

        const WtfOptionalBool disengaged{false, true};
        triple.setOverride(&settingsA, &disengaged);
        Require(triple.get(&settingsA) == triple.initial);
        Require(WebCoreSettingsTrackedCount() == 0);
    }

    WebCoreSettingsClearAll();
}

void TestPageGuard() {
    WebCoreSettingsClearAll();
    FakeSettings attached{};
    attached.page = 0xdeadbeefu;

    for (const auto& triple : kTriples) {
        Require(triple.get(&attached) == triple.initial);
        RequireNotImplemented([&] { triple.set(&attached, !triple.initial); }, triple.setName);
        Require(triple.get(&attached) == triple.initial);
        const WtfOptionalBool overrideValue{true, !triple.initial};
        RequireNotImplemented([&] { triple.setOverride(&attached, &overrideValue); }, triple.overrideName);
        Require(triple.get(&attached) == triple.initial);
    }
    Require(WebCoreSettingsTrackedCount() == 0);

    WebCoreSettingsClearAll();
}

void TestAddressReuseRetirement() {
    WebCoreSettingsClearAll();
    FakeSettings reused{};
    reused.vptr = 0x2000;

    _ZN7WebCore8Settings16setImagesEnabledEb(&reused, false);
    Require(!_ZNK7WebCore8Settings16areImagesEnabledEv(&reused));
    Require(WebCoreSettingsTrackedCount() == 1);

    reused.vptr = 0x3000;
    Require(_ZNK7WebCore8Settings16areImagesEnabledEv(&reused));
    Require(WebCoreSettingsTrackedCount() == 0);

    _ZN7WebCore8Settings19setShowDebugBordersEb(&reused, true);
    Require(_ZNK7WebCore8Settings16showDebugBordersEv(&reused));
    reused.vptr = 0x4000;
    _ZN7WebCore8Settings21setShowRepaintCounterEb(&reused, true);
    Require(!_ZNK7WebCore8Settings16showDebugBordersEv(&reused));
    Require(_ZNK7WebCore8Settings18showRepaintCounterEv(&reused));

    WebCoreSettingsClearAll();
}

void TestBoundedRegistryAndPruning() {
    WebCoreSettingsClearAll();
    std::vector<FakeSettings> live(kMaxTrackedSettingsInstances + 1);

    MappedPage ephemeralPage;
    auto* ephemeralSettings = new (ephemeralPage.Address()) FakeSettings{};
    _ZN7WebCore8Settings16setImagesEnabledEb(ephemeralSettings, false);
    Require(WebCoreSettingsTrackedCount() == 1);

    for (std::size_t i = 0; i < kMaxTrackedSettingsInstances - 1; ++i) {
        _ZN7WebCore8Settings16setImagesEnabledEb(&live[i], false);
    }
    Require(WebCoreSettingsTrackedCount() == kMaxTrackedSettingsInstances);

    ephemeralPage.Release();
    _ZN7WebCore8Settings16setImagesEnabledEb(&live[kMaxTrackedSettingsInstances - 1], false);
    Require(!_ZNK7WebCore8Settings16areImagesEnabledEv(&live[kMaxTrackedSettingsInstances - 1]));
    Require(WebCoreSettingsTrackedCount() == kMaxTrackedSettingsInstances);

    RequireNotImplemented(
        [&] { _ZN7WebCore8Settings16setImagesEnabledEb(&live[kMaxTrackedSettingsInstances], false); },
        "_ZN7WebCore8Settings16setImagesEnabledEb");
    Require(_ZNK7WebCore8Settings16areImagesEnabledEv(&live[kMaxTrackedSettingsInstances]));
    Require(WebCoreSettingsTrackedCount() == kMaxTrackedSettingsInstances);

    const WtfOptionalBool overrideValue{true, false};
    RequireNotImplemented(
        [&] { _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(&live[kMaxTrackedSettingsInstances], &overrideValue); },
        "_ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE");
    Require(WebCoreSettingsTrackedCount() == kMaxTrackedSettingsInstances);

    WebCoreSettingsReset(&live[0]);
    Require(WebCoreSettingsTrackedCount() == kMaxTrackedSettingsInstances - 1);
    WebCoreSettingsClearAll();
    Require(WebCoreSettingsTrackedCount() == 0);
}

void TestGuestPointerFaults() {
    WebCoreSettingsClearAll();
    GuardedPage guard;
    FakeSettings settings{};
    const WtfOptionalBool validOverride{true, false};

    RequireGuestFault([] { _ZNK7WebCore8Settings16areImagesEnabledEv(nullptr); }, "_ZNK7WebCore8Settings16areImagesEnabledEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings16showDebugBordersEv(guard.Address()); }, "_ZNK7WebCore8Settings16showDebugBordersEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings18showRepaintCounterEv(nullptr); }, "_ZNK7WebCore8Settings18showRepaintCounterEv");
    RequireGuestFault([] { _ZNK7WebCore8Settings26authorAndUserStylesEnabledEv(nullptr); }, "_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv");
    RequireGuestFault([&] { _ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv(guard.Address()); }, "_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv");

    RequireGuestFault([] { _ZN7WebCore8Settings16setImagesEnabledEb(nullptr, false); }, "_ZN7WebCore8Settings16setImagesEnabledEb");
    RequireGuestFault([&] { _ZN7WebCore8Settings16setImagesEnabledEb(guard.Address(), false); }, "_ZN7WebCore8Settings16setImagesEnabledEb");

    for (const auto& triple : kTriples) {
        RequireGuestFault([&] { triple.setOverride(nullptr, &validOverride); }, triple.overrideName);
        RequireGuestFault([&] { triple.setOverride(guard.Address(), &validOverride); }, triple.overrideName);
        RequireGuestFault([&] { triple.setOverride(&settings, nullptr); }, triple.overrideName);
        RequireGuestFault([&] { triple.setOverride(&settings, reinterpret_cast<const WtfOptionalBool*>(guard.Address())); }, triple.overrideName);
    }

    Require(WebCoreSettingsTrackedCount() == 0);
    WebCoreSettingsClearAll();
}

}  // namespace

int main() {
    TestDefaultsAndGetterOverrides();
    TestPageGuard();
    TestAddressReuseRetirement();
    TestBoundedRegistryAndPruning();
    TestGuestPointerFaults();
    std::puts("WebCore::Settings tests passed");
    return 0;
}
