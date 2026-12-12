#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/SettingsExports.hpp"
#include "prx/libSceNKWebKit/src/SettingsBaseAbi.hpp"
#include "prx/libSceNKWebKit/src/SettingsState.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>

namespace {

using NKWebKit::kMaxTrackedSettingsInstances;
using NKWebKit::WebCoreAbi::WtfOptionalBool;
using NKWebKit::WebCoreSettingsState;

struct SettingsHeader {
    std::uintptr_t vptr{0};
    std::uintptr_t page{0};

    bool operator==(const SettingsHeader&) const = default;
};

static_assert(offsetof(SettingsHeader, page) == NKWebKit::SettingsBaseAbi::kPageOffset);
static_assert(sizeof(SettingsHeader) == 16);

struct SettingsRegistryEntry {
    SettingsHeader header{};
    WebCoreSettingsState state{};
};

static_assert(sizeof(SettingsRegistryEntry) <= 48);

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

SettingsHeader ReadSettingsHeader(const void* self, const char* function) {
    SettingsHeader header{};
    if (!CopyInValue(self, header)) GuestFault_nid_no_patch(function);
    return header;
}

std::optional<bool> ReadOptionalBool(const WtfOptionalBool* source, const char* function) {
    WtfOptionalBool raw{};
    if (!CopyInValue(source, raw)) GuestFault_nid_no_patch(function);
    if (!raw.engaged) return std::nullopt;
    return raw.value;
}

struct SettingsRegistry {
    std::mutex mutex;
    std::unordered_map<const void*, SettingsRegistryEntry> states;
};

SettingsRegistry& Registry() {
    static SettingsRegistry registry;
    return registry;
}

void PruneStaleEntriesLocked(SettingsRegistry& registry) {
    for (auto it = registry.states.begin(); it != registry.states.end();) {
        SettingsHeader probe{};
        if (!CopyInValue(it->first, probe) || probe != it->second.header) {
            it = registry.states.erase(it);
        } else {
            ++it;
        }
    }
}

template<typename Getter>
bool ReadSetting(const void* self, const char* function, Getter&& getter) {
    const SettingsHeader header = ReadSettingsHeader(self, function);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto it = registry.states.find(self);
    if (it == registry.states.end()) {
        const WebCoreSettingsState defaults{};
        return getter(defaults);
    }
    if (it->second.header != header) {
        registry.states.erase(it);
        const WebCoreSettingsState defaults{};
        return getter(defaults);
    }
    return getter(it->second.state);
}

template<typename T>
void WriteSettingField(void* self, const char* function, T WebCoreSettingsState::* field, T value) {
    const SettingsHeader header = ReadSettingsHeader(self, function);
    if (header.page != 0) NotImplemented_nid_no_patch(function);
    auto& registry = Registry();
    std::unique_lock<std::mutex> lock(registry.mutex);
    auto it = registry.states.find(self);
    WebCoreSettingsState nextState{};
    if (it != registry.states.end() && it->second.header == header) {
        nextState = it->second.state;
    }
    nextState.*field = std::move(value);
    if (nextState == WebCoreSettingsState{}) {
        if (it != registry.states.end()) registry.states.erase(it);
        return;
    }
    if (it != registry.states.end()) {
        it->second.header = header;
        it->second.state = nextState;
        return;
    }
    if (registry.states.size() >= kMaxTrackedSettingsInstances) {
        PruneStaleEntriesLocked(registry);
        if (registry.states.size() >= kMaxTrackedSettingsInstances) {
            lock.unlock();
            NotImplemented_nid_no_patch(function);
        }
    }
    registry.states.emplace(self, SettingsRegistryEntry{header, nextState});
}

void WriteInspectorOverride(
    void* self, const WtfOptionalBool* overrideValue, const char* function,
    std::optional<bool> WebCoreSettingsState::* field) {
    const SettingsHeader header = ReadSettingsHeader(self, function);
    const std::optional<bool> decoded = ReadOptionalBool(overrideValue, function);
    if (header.page != 0) NotImplemented_nid_no_patch(function);
    auto& registry = Registry();
    std::unique_lock<std::mutex> lock(registry.mutex);
    auto it = registry.states.find(self);
    WebCoreSettingsState nextState{};
    if (it != registry.states.end() && it->second.header == header) {
        nextState = it->second.state;
    }
    nextState.*field = decoded;
    if (nextState == WebCoreSettingsState{}) {
        if (it != registry.states.end()) registry.states.erase(it);
        return;
    }
    if (it != registry.states.end()) {
        it->second.header = header;
        it->second.state = nextState;
        return;
    }
    if (registry.states.size() >= kMaxTrackedSettingsInstances) {
        PruneStaleEntriesLocked(registry);
        if (registry.states.size() >= kMaxTrackedSettingsInstances) {
            lock.unlock();
            NotImplemented_nid_no_patch(function);
        }
    }
    registry.states.emplace(self, SettingsRegistryEntry{header, nextState});
}

}  // namespace

namespace NKWebKit {

WebCoreSettingsState WebCoreSettingsSnapshot(const void* self) {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto it = registry.states.find(self);
    if (it == registry.states.end()) return WebCoreSettingsState{};
    return it->second.state;
}

void WebCoreSettingsReset(const void* self) {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.states.erase(self);
}

void WebCoreSettingsClearAll() {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.states.clear();
}

std::size_t WebCoreSettingsTrackedCount() {
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    return registry.states.size();
}

}  // namespace NKWebKit

extern "C" {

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

void APS5_VABI _ZN7WebCore8Settings19setShowDebugBordersEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showDebugBorders, enabled);
}

void APS5_VABI _ZN7WebCore8Settings21setShowRepaintCounterEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::showRepaintCounter, enabled);
}

void APS5_VABI _ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::authorAndUserStylesEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings31setICECandidateFilteringEnabledEb(void* self, bool enabled) {
    WriteSettingField(self, __func__, &WebCoreSettingsState::iceCandidateFilteringEnabled, enabled);
}

void APS5_VABI _ZN7WebCore8Settings33setImagesEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const WtfOptionalBool* overrideValue) {
    WriteInspectorOverride(self, overrideValue, __func__, &WebCoreSettingsState::imagesEnabledInspectorOverride);
}

void APS5_VABI _ZN7WebCore8Settings36setShowDebugBordersInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const WtfOptionalBool* overrideValue) {
    WriteInspectorOverride(self, overrideValue, __func__, &WebCoreSettingsState::showDebugBordersInspectorOverride);
}

void APS5_VABI _ZN7WebCore8Settings38setShowRepaintCounterInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const WtfOptionalBool* overrideValue) {
    WriteInspectorOverride(self, overrideValue, __func__, &WebCoreSettingsState::showRepaintCounterInspectorOverride);
}

void APS5_VABI _ZN7WebCore8Settings46setAuthorAndUserStylesEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const WtfOptionalBool* overrideValue) {
    WriteInspectorOverride(self, overrideValue, __func__, &WebCoreSettingsState::authorAndUserStylesEnabledInspectorOverride);
}

void APS5_VABI _ZN7WebCore8Settings48setICECandidateFilteringEnabledInspectorOverrideEN3WTF8OptionalIbEE(
    void* self, const WtfOptionalBool* overrideValue) {
    WriteInspectorOverride(self, overrideValue, __func__, &WebCoreSettingsState::iceCandidateFilteringEnabledInspectorOverride);
}

}
