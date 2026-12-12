#pragma once

#include <cstddef>
#include <optional>

namespace NKWebKit {

inline constexpr std::size_t kMaxTrackedSettingsInstances = 4096;

struct WebCoreSettingsState {
    bool imagesEnabled{true};
    bool showDebugBorders{false};
    bool showRepaintCounter{false};
    bool authorAndUserStylesEnabled{true};
    bool iceCandidateFilteringEnabled{true};

    std::optional<bool> imagesEnabledInspectorOverride;
    std::optional<bool> showDebugBordersInspectorOverride;
    std::optional<bool> showRepaintCounterInspectorOverride;
    std::optional<bool> authorAndUserStylesEnabledInspectorOverride;
    std::optional<bool> iceCandidateFilteringEnabledInspectorOverride;

    bool operator==(const WebCoreSettingsState&) const = default;
};

WebCoreSettingsState WebCoreSettingsSnapshot(const void* self);
void WebCoreSettingsReset(const void* self);
void WebCoreSettingsClearAll();
std::size_t WebCoreSettingsTrackedCount();

}  // namespace NKWebKit
