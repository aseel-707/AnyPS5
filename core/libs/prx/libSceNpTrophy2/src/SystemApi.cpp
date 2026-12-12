#include "prx/libSceNpTrophy2/include/Api.hpp"
#include "prx/libSceNpTrophy2/include/NpTrophy2.hpp"
#include "prx/libSceNpTrophy2/include/TitleTrophies.hpp"
#include "prx/libSceNpTrophy2/include/TrophyStore.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/AppMetadata/include/AppMetadata.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ErrnoGuard() = default;
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
    ~ErrnoGuard() { errno = saved; }
};

struct TitleUpdateEvent {
    std::int32_t userId = 0;
    std::string titleId;
    std::uint32_t serviceLabel = 0;
};

struct TitleUpdateRegistration {
    int id = 0;
    NpTrophy2SystemTitleUpdateCallback callback = nullptr;
    void* userdata = nullptr;
};

struct TitleSyncedRegistration {
    int id = 0;
    NpTrophy2SystemTitleSyncedCallback callback = nullptr;
    void* userdata = nullptr;
};

struct SystemContext {
    std::uint64_t options = 0;
    int nextCallbackId = 1;
    std::vector<TitleUpdateRegistration> updateCallbacks;
    std::vector<TitleSyncedRegistration> syncedCallbacks;
    std::vector<TitleUpdateEvent> pendingUpdates;
};

struct SystemHandle {
    bool aborted = false;
};

struct SystemRegistry {
    std::mutex mutex;
    std::map<int, SystemContext> contexts;
    std::map<int, SystemHandle> handles;
    int nextContextId = 1;
    int nextHandleId = 1;
    std::uint64_t unlockListenerId = 0;
};

void enqueueUpdateLocked(SystemRegistry& registry, std::int32_t userId, const std::string& titleId, std::uint32_t serviceLabel) {
    for (auto& [id, ctx] : registry.contexts) {
        (void)id;
        if (!ctx.updateCallbacks.empty()) {
            ctx.pendingUpdates.push_back({userId, titleId, serviceLabel});
        }
    }
}

void onGlobalUnlock(void* context, const NpTrophy2Unlock& unlock) {
    auto* registry = static_cast<SystemRegistry*>(context);
    std::lock_guard lock(registry->mutex);
    enqueueUpdateLocked(*registry, unlock.userId, unlock.titleId, unlock.serviceLabel);
}

SystemRegistry& systemRegistry() {
    static SystemRegistry registry;
    static std::once_flag once;
    std::call_once(once, [] {
        registry.unlockListenerId = NpTrophy2AddUnlockListener_nid_no_patch(onGlobalUnlock, &registry);
    });
    return registry;
}

void enqueueUpdate(std::int32_t userId, const std::string& titleId, std::uint32_t serviceLabel) {
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    enqueueUpdateLocked(registry, userId, titleId, serviceLabel);
}

std::string currentTitleId() {
    const auto title = GetAppTitleId_nid_postfix();
    const auto len = static_cast<std::size_t>(std::find(std::begin(title.value), std::end(title.value), '\0') - std::begin(title.value));
    return std::string(title.value, len);
}

int validateContext(int context) {
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    if (!registry.contexts.contains(context)) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    return SCE_NP_TROPHY2_OK;
}

int validateContextAndHandle(int context, int handle) {
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    if (!registry.contexts.contains(context)) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    const auto found = registry.handles.find(handle);
    if (found == registry.handles.end()) return SCE_NP_TROPHY2_ERROR_INVALID_HANDLE;
    if (found->second.aborted) return SCE_NP_TROPHY2_ERROR_ABORT;
    return SCE_NP_TROPHY2_OK;
}

int readGuestTitleId(const char* npTitleId, std::string& out) {
    if (npTitleId == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    if (CopyGuestString_nid_no_patch(npTitleId, NP_TROPHY2_SYSTEM_TITLE_ID_SIZE, out) != 0) {
        APS5_INVALID_ARG_EX;
    }
    if (out.empty()) return SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT;
    return SCE_NP_TROPHY2_OK;
}

int checkMatchingTitleId(const char* npTitleId, std::string& out) {
    const int status = readGuestTitleId(npTitleId, out);
    if (status != SCE_NP_TROPHY2_OK) return status;
    if (out != currentTitleId()) return SCE_NP_TROPHY2_ERROR_TITLE_NOT_FOUND;
    return SCE_NP_TROPHY2_OK;
}

std::string formatNumberedPng(const char* prefix, int index) {
    char name[32];
    std::snprintf(name, sizeof(name), "%s%03d.PNG", prefix, index);
    return name;
}

int buildIconUri(int context, const char* npTitleId, std::uint32_t serviceLabel, std::string_view entryName, char* uriBuffer, std::size_t bufferSize, std::size_t* requiredSize) {
    if (const int status = validateContext(context); status != SCE_NP_TROPHY2_OK) return status;
    if (uriBuffer == nullptr && requiredSize == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = readGuestTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    const std::string uri = "trophy2://" + titleId + "/" + std::to_string(serviceLabel) + "/" + std::string(entryName);
    const std::size_t needed = uri.size() + 1;
    if (requiredSize != nullptr && !GuestCopyOut_nid_no_patch(requiredSize, &needed, sizeof(needed))) {
        APS5_INVALID_ARG_EX;
    }
    if (uriBuffer == nullptr) return SCE_NP_TROPHY2_OK;
    if (bufferSize < needed) return SCE_NP_TROPHY2_ERROR_INSUFFICIENT_BUFFER;
    if (!GuestCopyOut_nid_no_patch(uriBuffer, uri.c_str(), needed)) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

bool parseIconUri(std::string_view uri, std::string& titleId, std::uint32_t& serviceLabel, std::string& entryName) {
    constexpr std::string_view prefix = "trophy2://";
    if (!uri.starts_with(prefix)) return false;
    const auto rest = uri.substr(prefix.size());
    const auto slash1 = rest.find('/');
    if (slash1 == std::string_view::npos || slash1 == 0) return false;
    const auto slash2 = rest.find('/', slash1 + 1);
    if (slash2 == std::string_view::npos || slash2 <= slash1 + 1 || slash2 + 1 >= rest.size()) return false;
    const auto titlePart = rest.substr(0, slash1);
    const auto labelPart = rest.substr(slash1 + 1, slash2 - slash1 - 1);
    const auto entryPart = rest.substr(slash2 + 1);
    if (entryPart.find('/') != std::string_view::npos || entryPart.find('\\') != std::string_view::npos || entryPart == "." || entryPart == "..") return false;
    std::uint32_t parsedLabel = 0;
    const auto [stop, err] = std::from_chars(labelPart.data(), labelPart.data() + labelPart.size(), parsedLabel);
    if (err != std::errc{} || stop != labelPart.data() + labelPart.size()) return false;
    titleId = std::string(titlePart);
    serviceLabel = parsedLabel;
    entryName = std::string(entryPart);
    return true;
}

void fillTrophyDetailsFromPackage(const NpTrophy2::TrophyDefinition& trophy, NpTrophy2Details& details) {
    std::memset(&details, 0, sizeof(details));
    details.trophy_id = trophy.id;
    details.trophy_grade = trophy.grade;
    details.group_id = trophy.groupId;
    details.hidden = trophy.hidden;
    details.has_reward = trophy.hasReward;
    if (const auto target = NpTrophy2::ProgressTarget(trophy)) {
        details.target.type = NP_TROPHY2_PROGRESS_TYPE_VALUE;
        details.target.value = *target;
    }
    NpTrophy2::CopyText(details.name, sizeof(details.name), trophy.name);
    NpTrophy2::CopyText(details.description, sizeof(details.description), trophy.detail);
    NpTrophy2::CopyText(details.reward, sizeof(details.reward), trophy.reward);
}

void fillTrophyPlaceholderDetails(std::int32_t trophyId, NpTrophy2Details& details) {
    std::memset(&details, 0, sizeof(details));
    details.trophy_id = trophyId;
    details.trophy_grade = NP_TROPHY2_TROPHY_GRADE_BRONZE;
    details.group_id = NP_TROPHY2_GROUP_ID_BASE;
    details.target.type = NP_TROPHY2_PROGRESS_TYPE_NONE;
    details.target.value = NP_TROPHY2_PROGRESS_VALUE_NONE;
    NpTrophy2::CopyText(details.name, sizeof(details.name), NP_TROPHY2_TROPHY_NAME);
    NpTrophy2::CopyText(details.description, sizeof(details.description), NP_TROPHY2_TROPHY_DESCRIPTION);
    NpTrophy2::CopyText(details.reward, sizeof(details.reward), NP_TROPHY2_TROPHY_REWARD);
}

void fillTrophyDataFromPackage(std::int32_t userId, std::uint32_t serviceLabel, const NpTrophy2::TrophyDefinition& trophy, NpTrophy2Data& data) {
    std::memset(&data, 0, sizeof(data));
    const auto tick = NpTrophy2::TitleStore().UnlockTick(userId, serviceLabel, trophy.id);
    data.trophy_id = trophy.id;
    data.unlocked = tick.has_value();
    data.timestamp_tick = tick.value_or(0);
    if (!NpTrophy2::ProgressTarget(trophy)) return;
    const auto stat = trophy.statId ? NpTrophy2::TitleStats().Value(userId, serviceLabel, *trophy.statId) : std::nullopt;
    data.progress.type = NP_TROPHY2_PROGRESS_TYPE_VALUE;
    data.progress.value = NpTrophy2::TrophyProgress(trophy, stat, data.unlocked);
}

void fillTrophyPlaceholderData(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId, NpTrophy2Data& data) {
    std::memset(&data, 0, sizeof(data));
    const auto tick = trophyId >= 0 ? NpTrophy2::TitleStore().UnlockTick(userId, serviceLabel, trophyId) : std::nullopt;
    data.trophy_id = trophyId;
    data.unlocked = tick.has_value();
    data.progress.type = NP_TROPHY2_PROGRESS_TYPE_NONE;
    data.progress.value = NP_TROPHY2_PROGRESS_VALUE_NONE;
    data.timestamp_tick = tick.value_or(0);
}

std::vector<std::int32_t> packageFreeTrophyIds(std::uint32_t serviceLabel) {
    auto ids = NpTrophy2::TitleStore().RecordedTrophyIds(serviceLabel);
    if (ids.empty()) ids.push_back(NP_TROPHY2_TROPHY_ID_DEFAULT);
    return ids;
}

NpTrophy2SystemTitleInfo buildTitleInfo(const std::string& titleId, std::uint32_t serviceLabel, std::optional<std::int32_t> userId) {
    NpTrophy2SystemTitleInfo info{};
    NpTrophy2::CopyText(info.np_title_id, sizeof(info.np_title_id), titleId);
    info.service_label = serviceLabel;
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        const auto unlocked = userId ? static_cast<std::uint32_t>(NpTrophy2::TitleStore().UnlockCount(*userId, serviceLabel)) : 0u;
        info.num_trophies = total;
        info.unlocked_trophies = unlocked;
        info.progress_percentage = total == 0 ? 0u : unlocked * 100u / total;
        NpTrophy2::CopyText(info.title, sizeof(info.title), NP_TROPHY2_GAME_TITLE);
        return info;
    }
    const NpTrophy2::UnlockedQuery unlocked = userId ? NpTrophy2::UnlockedBy(*userId, serviceLabel) : NpTrophy2::UnlockedQuery([](std::int32_t) { return false; });
    const auto counts = NpTrophy2::CountTrophies(*package, std::nullopt, unlocked);
    info.num_trophies = counts.trophies;
    info.unlocked_trophies = counts.unlocked;
    info.progress_percentage = counts.Percentage();
    NpTrophy2::CopyText(info.title, sizeof(info.title), package->title);
    return info;
}

int writeTitleList(const std::vector<std::uint32_t>& labels, const std::string& titleId, std::optional<std::int32_t> userId, std::uint32_t offset, std::uint32_t limit,
                   NpTrophy2SystemTitleInfo* titles, std::uint32_t* count) {
    if (count == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    const std::uint32_t cappedLimit = std::min(limit, NP_TROPHY2_SYSTEM_MAX_LIST_LIMIT);
    std::uint32_t written = 0;
    const std::size_t start = std::min<std::size_t>(offset, labels.size());
    for (std::size_t i = start; i < labels.size() && written < cappedLimit; ++i, ++written) {
        if (titles != nullptr) {
            const auto info = buildTitleInfo(titleId, labels[i], userId);
            if (!GuestCopyOut_nid_no_patch(&titles[written], &info, sizeof(info))) {
                APS5_INVALID_ARG_EX;
            }
        }
    }
    if (!GuestCopyOut_nid_no_patch(count, &written, sizeof(written))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

}

extern "C" {

int APS5_VABI sceNpTrophy2SystemCreateContext(int* context, uint64_t options) {
    ErrnoGuard errnoGuard;
    if (context == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const int id = registry.nextContextId;
    if (!GuestCopyOut_nid_no_patch(context, &id, sizeof(id))) {
        APS5_INVALID_ARG_EX;
    }
    ++registry.nextContextId;
    registry.contexts.emplace(id, SystemContext{options, 1, {}, {}, {}});
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemDestroyContext(int context) {
    ErrnoGuard errnoGuard;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    if (registry.contexts.erase(context) == 0) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemCreateHandle(int* handle) {
    ErrnoGuard errnoGuard;
    if (handle == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const int id = registry.nextHandleId;
    if (!GuestCopyOut_nid_no_patch(handle, &id, sizeof(id))) {
        APS5_INVALID_ARG_EX;
    }
    ++registry.nextHandleId;
    registry.handles.emplace(id, SystemHandle{false});
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemDestroyHandle(int handle) {
    ErrnoGuard errnoGuard;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    if (registry.handles.erase(handle) == 0) return SCE_NP_TROPHY2_ERROR_INVALID_HANDLE;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemAbortHandle(int handle) {
    ErrnoGuard errnoGuard;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.handles.find(handle);
    if (found == registry.handles.end()) return SCE_NP_TROPHY2_ERROR_INVALID_HANDLE;
    found->second.aborted = true;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemRegisterTitleUpdateCallback(int context, NpTrophy2SystemTitleUpdateCallback callback, void* userdata) {
    ErrnoGuard errnoGuard;
    if (callback == nullptr) return SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.contexts.find(context);
    if (found == registry.contexts.end()) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    const int callbackId = found->second.nextCallbackId++;
    found->second.updateCallbacks.push_back({callbackId, callback, userdata});
    return callbackId;
}

int APS5_VABI sceNpTrophy2SystemUnregisterTitleUpdateCallback(int context, int callbackId) {
    ErrnoGuard errnoGuard;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.contexts.find(context);
    if (found == registry.contexts.end()) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    auto& callbacks = found->second.updateCallbacks;
    const auto removed = std::erase_if(callbacks, [callbackId](const TitleUpdateRegistration& entry) { return entry.id == callbackId; });
    if (removed == 0) return SCE_NP_TROPHY2_ERROR_CALLBACK_NOT_FOUND;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemRegisterTitleSyncedCallback(int context, NpTrophy2SystemTitleSyncedCallback callback, void* userdata) {
    ErrnoGuard errnoGuard;
    if (callback == nullptr) return SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.contexts.find(context);
    if (found == registry.contexts.end()) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    const int callbackId = found->second.nextCallbackId++;
    found->second.syncedCallbacks.push_back({callbackId, callback, userdata});
    return callbackId;
}

int APS5_VABI sceNpTrophy2SystemUnregisterTitleSyncedCallback(int context, int callbackId) {
    ErrnoGuard errnoGuard;
    auto& registry = systemRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.contexts.find(context);
    if (found == registry.contexts.end()) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
    auto& callbacks = found->second.syncedCallbacks;
    const auto removed = std::erase_if(callbacks, [callbackId](const TitleSyncedRegistration& entry) { return entry.id == callbackId; });
    if (removed == 0) return SCE_NP_TROPHY2_ERROR_CALLBACK_NOT_FOUND;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemCheckCallback(int context) {
    ErrnoGuard errnoGuard;
    std::vector<TitleUpdateEvent> events;
    std::vector<TitleUpdateRegistration> callbacks;
    auto& registry = systemRegistry();
    {
        std::lock_guard lock(registry.mutex);
        const auto found = registry.contexts.find(context);
        if (found == registry.contexts.end()) return SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT;
        events.swap(found->second.pendingUpdates);
        callbacks = found->second.updateCallbacks;
    }
    for (const auto& event : events) {
        for (const auto& entry : callbacks) {
            bool stillRegistered = false;
            {
                std::lock_guard lock(registry.mutex);
                const auto found = registry.contexts.find(context);
                if (found != registry.contexts.end()) {
                    stillRegistered = std::any_of(found->second.updateCallbacks.begin(), found->second.updateCallbacks.end(),
                                                  [&entry](const TitleUpdateRegistration& candidate) { return candidate.id == entry.id; });
                }
            }
            if (stillRegistered) entry.callback(context, event.userId, event.titleId.c_str(), event.serviceLabel, entry.userdata);
        }
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemBuildTitleIconUri(int context, const char* npTitleId, uint32_t serviceLabel, char* uriBuffer, size_t bufferSize, size_t* requiredSize) {
    ErrnoGuard errnoGuard;
    return buildIconUri(context, npTitleId, serviceLabel, "ICON0.PNG", uriBuffer, bufferSize, requiredSize);
}

int APS5_VABI sceNpTrophy2SystemBuildGroupIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int groupId, char* uriBuffer, size_t bufferSize, size_t* requiredSize) {
    ErrnoGuard errnoGuard;
    if (groupId < NpTrophy2::BaseGroup) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
    const std::string entryName = groupId == NpTrophy2::BaseGroup ? "ICON0.PNG" : formatNumberedPng("GR", groupId);
    return buildIconUri(context, npTitleId, serviceLabel, entryName, uriBuffer, bufferSize, requiredSize);
}

int APS5_VABI sceNpTrophy2SystemBuildTrophyIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int trophyId, char* uriBuffer, size_t bufferSize, size_t* requiredSize) {
    ErrnoGuard errnoGuard;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    return buildIconUri(context, npTitleId, serviceLabel, formatNumberedPng("TROP", trophyId), uriBuffer, bufferSize, requiredSize);
}

int APS5_VABI sceNpTrophy2SystemBuildRewardIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int rewardId, char* uriBuffer, size_t bufferSize, size_t* requiredSize) {
    ErrnoGuard errnoGuard;
    if (rewardId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT;
    return buildIconUri(context, npTitleId, serviceLabel, formatNumberedPng("REWARD", rewardId), uriBuffer, bufferSize, requiredSize);
}

int APS5_VABI sceNpTrophy2SystemBuildBgImageIconUri(int context, const char* npTitleId, uint32_t serviceLabel, char* uriBuffer, size_t bufferSize, size_t* requiredSize) {
    ErrnoGuard errnoGuard;
    return buildIconUri(context, npTitleId, serviceLabel, "BG000.PNG", uriBuffer, bufferSize, requiredSize);
}

int APS5_VABI sceNpTrophy2SystemGetTrpIconByUri(int context, int handle, const char* uri, void* buffer, size_t* size) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (uri == nullptr || size == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string uriText;
    if (CopyGuestString_nid_no_patch(uri, NP_TROPHY2_SYSTEM_MAX_URI_LENGTH, uriText) != 0) {
        APS5_INVALID_ARG_EX;
    }
    std::size_t capacity = 0;
    if (buffer != nullptr && !GuestCopyIn_nid_no_patch(&capacity, size, sizeof(capacity))) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    std::uint32_t serviceLabel = 0;
    std::string entryName;
    if (!parseIconUri(uriText, titleId, serviceLabel, entryName)) return SCE_NP_TROPHY2_ERROR_INVALID_URI;
    std::optional<std::string> iconData;
    if (titleId == currentTitleId()) {
        try {
            iconData = NpTrophy2::ReadPackageEntry(serviceLabel, entryName);
        } catch (const std::runtime_error&) {
            iconData = std::nullopt;
        }
    }
    if (!iconData) {
        const std::size_t zero = 0;
        if (!GuestCopyOut_nid_no_patch(size, &zero, sizeof(zero))) {
            APS5_INVALID_ARG_EX;
        }
        return SCE_NP_TROPHY2_ERROR_ICON_FILE_NOT_FOUND;
    }
    const std::size_t required = iconData->size();
    if (!GuestCopyOut_nid_no_patch(size, &required, sizeof(required))) {
        APS5_INVALID_ARG_EX;
    }
    if (buffer == nullptr) return SCE_NP_TROPHY2_OK;
    if (capacity < required) return SCE_NP_TROPHY2_ERROR_INSUFFICIENT_BUFFER;
    if (required != 0 && !GuestCopyOut_nid_no_patch(buffer, iconData->data(), required)) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyTitleConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, NpTrophy2SystemTitleConf* conf) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (conf == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2SystemTitleConf local{};
    local.service_label = serviceLabel;
    NpTrophy2::CopyText(local.np_title_id, sizeof(local.np_title_id), titleId);
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        local.num_groups = NP_TROPHY2_NUM_GROUPS;
        local.num_trophies = total;
        local.num_platinum = NP_TROPHY2_NUM_PLATINUM;
        local.num_gold = NP_TROPHY2_NUM_GOLD;
        local.num_silver = NP_TROPHY2_NUM_SILVER;
        local.num_bronze = total;
    } else {
        const auto counts = NpTrophy2::CountTrophies(*package, std::nullopt, [](std::int32_t) { return false; });
        local.num_groups = static_cast<std::uint32_t>(package->groups.size());
        local.num_trophies = counts.trophies;
        local.num_platinum = counts.grades[NpTrophy2::GradePlatinum];
        local.num_gold = counts.grades[NpTrophy2::GradeGold];
        local.num_silver = counts.grades[NpTrophy2::GradeSilver];
        local.num_bronze = counts.grades[NpTrophy2::GradeBronze];
    }
    if (!GuestCopyOut_nid_no_patch(conf, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyTitleDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, NpTrophy2GameDetails* details) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (details == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2GameDetails local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        local.num_groups = NP_TROPHY2_NUM_GROUPS;
        local.num_trophies = total;
        local.num_platinum = NP_TROPHY2_NUM_PLATINUM;
        local.num_gold = NP_TROPHY2_NUM_GOLD;
        local.num_silver = NP_TROPHY2_NUM_SILVER;
        local.num_bronze = total;
        NpTrophy2::CopyText(local.title, sizeof(local.title), NP_TROPHY2_GAME_TITLE);
    } else {
        const auto counts = NpTrophy2::CountTrophies(*package, std::nullopt, [](std::int32_t) { return false; });
        local.num_groups = static_cast<std::uint32_t>(package->groups.size());
        local.num_trophies = counts.trophies;
        local.num_platinum = counts.grades[NpTrophy2::GradePlatinum];
        local.num_gold = counts.grades[NpTrophy2::GradeGold];
        local.num_silver = counts.grades[NpTrophy2::GradeSilver];
        local.num_bronze = counts.grades[NpTrophy2::GradeBronze];
        NpTrophy2::CopyText(local.title, sizeof(local.title), package->title);
    }
    if (!GuestCopyOut_nid_no_patch(details, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyTitleData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, NpTrophy2GameData* data) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (data == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2GameData local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        const auto unlocked = static_cast<std::uint32_t>(NpTrophy2::TitleStore().UnlockCount(userId, serviceLabel));
        local.unlocked_trophies = unlocked;
        local.unlocked_bronze = unlocked;
        local.progress_percentage = total == 0 ? 0u : unlocked * 100u / total;
    } else {
        const auto counts = NpTrophy2::CountTrophies(*package, std::nullopt, NpTrophy2::UnlockedBy(userId, serviceLabel));
        local.unlocked_trophies = counts.unlocked;
        local.unlocked_platinum = counts.unlockedGrades[NpTrophy2::GradePlatinum];
        local.unlocked_gold = counts.unlockedGrades[NpTrophy2::GradeGold];
        local.unlocked_silver = counts.unlockedGrades[NpTrophy2::GradeSilver];
        local.unlocked_bronze = counts.unlockedGrades[NpTrophy2::GradeBronze];
        local.progress_percentage = counts.Percentage();
    }
    if (!GuestCopyOut_nid_no_patch(data, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyGroupConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2SystemGroupConf* conf) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (conf == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2SystemGroupConf local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        if (groupId < NpTrophy2::BaseGroup) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        local.group_id = groupId < 0 ? NP_TROPHY2_GROUP_ID_BASE : groupId;
        local.num_trophies = total;
        local.num_platinum = NP_TROPHY2_NUM_PLATINUM;
        local.num_gold = NP_TROPHY2_NUM_GOLD;
        local.num_silver = NP_TROPHY2_NUM_SILVER;
        local.num_bronze = total;
    } else {
        if (!package->groups.contains(groupId)) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto counts = NpTrophy2::CountTrophies(*package, groupId, [](std::int32_t) { return false; });
        local.group_id = groupId;
        local.num_trophies = counts.trophies;
        local.num_platinum = counts.grades[NpTrophy2::GradePlatinum];
        local.num_gold = counts.grades[NpTrophy2::GradeGold];
        local.num_silver = counts.grades[NpTrophy2::GradeSilver];
        local.num_bronze = counts.grades[NpTrophy2::GradeBronze];
    }
    if (!GuestCopyOut_nid_no_patch(conf, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyGroupDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2GroupDetails* details) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (details == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2GroupDetails local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        if (groupId < NpTrophy2::BaseGroup) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        local.group_id = groupId < 0 ? NP_TROPHY2_GROUP_ID_BASE : groupId;
        local.num_trophies = total;
        local.num_platinum = NP_TROPHY2_NUM_PLATINUM;
        local.num_gold = NP_TROPHY2_NUM_GOLD;
        local.num_silver = NP_TROPHY2_NUM_SILVER;
        local.num_bronze = total;
        NpTrophy2::CopyText(local.title, sizeof(local.title), NP_TROPHY2_GROUP_TITLE);
    } else {
        const auto found = package->groups.find(groupId);
        if (found == package->groups.end()) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto counts = NpTrophy2::CountTrophies(*package, groupId, [](std::int32_t) { return false; });
        local.group_id = groupId;
        local.num_trophies = counts.trophies;
        local.num_platinum = counts.grades[NpTrophy2::GradePlatinum];
        local.num_gold = counts.grades[NpTrophy2::GradeGold];
        local.num_silver = counts.grades[NpTrophy2::GradeSilver];
        local.num_bronze = counts.grades[NpTrophy2::GradeBronze];
        NpTrophy2::CopyText(local.title, sizeof(local.title), found->second);
    }
    if (!GuestCopyOut_nid_no_patch(details, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyGroupData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2GroupData* data) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (data == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    NpTrophy2GroupData local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        if (groupId < NpTrophy2::BaseGroup) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const auto total = static_cast<std::uint32_t>(trophyIds.size());
        const auto unlocked = static_cast<std::uint32_t>(NpTrophy2::TitleStore().UnlockCount(userId, serviceLabel));
        local.group_id = groupId < 0 ? NP_TROPHY2_GROUP_ID_BASE : groupId;
        local.unlocked_trophies = unlocked;
        local.unlocked_bronze = unlocked;
        local.progress_percentage = total == 0 ? 0u : unlocked * 100u / total;
    } else {
        if (!package->groups.contains(groupId)) return SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID;
        const auto counts = NpTrophy2::CountTrophies(*package, groupId, NpTrophy2::UnlockedBy(userId, serviceLabel));
        local.group_id = groupId;
        local.unlocked_trophies = counts.unlocked;
        local.unlocked_platinum = counts.unlockedGrades[NpTrophy2::GradePlatinum];
        local.unlocked_gold = counts.unlockedGrades[NpTrophy2::GradeGold];
        local.unlocked_silver = counts.unlockedGrades[NpTrophy2::GradeSilver];
        local.unlocked_bronze = counts.unlockedGrades[NpTrophy2::GradeBronze];
        local.progress_percentage = counts.Percentage();
    }
    if (!GuestCopyOut_nid_no_patch(data, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2SystemTrophyConf* conf) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (conf == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    NpTrophy2SystemTrophyConf local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        if (!std::binary_search(trophyIds.begin(), trophyIds.end(), trophyId)) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        local.trophy_id = trophyId;
        local.trophy_grade = NP_TROPHY2_TROPHY_GRADE_BRONZE;
        local.group_id = NP_TROPHY2_GROUP_ID_BASE;
        local.target.type = NP_TROPHY2_PROGRESS_TYPE_NONE;
        local.target.value = NP_TROPHY2_PROGRESS_VALUE_NONE;
    } else {
        const auto found = package->trophies.find(trophyId);
        if (found == package->trophies.end()) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        local.trophy_id = found->second.id;
        local.trophy_grade = found->second.grade;
        local.group_id = found->second.groupId;
        local.hidden = found->second.hidden;
        local.has_reward = found->second.hasReward;
        if (const auto target = NpTrophy2::ProgressTarget(found->second)) {
            local.target.type = NP_TROPHY2_PROGRESS_TYPE_VALUE;
            local.target.value = *target;
        }
    }
    if (!GuestCopyOut_nid_no_patch(conf, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2Details* details) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (details == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    NpTrophy2Details local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        if (!std::binary_search(trophyIds.begin(), trophyIds.end(), trophyId)) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        fillTrophyPlaceholderDetails(trophyId, local);
    } else {
        const auto found = package->trophies.find(trophyId);
        if (found == package->trophies.end()) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        fillTrophyDetailsFromPackage(found->second, local);
    }
    if (!GuestCopyOut_nid_no_patch(details, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophyData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2Data* data) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (data == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    NpTrophy2Data local{};
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        if (!std::binary_search(trophyIds.begin(), trophyIds.end(), trophyId)) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        fillTrophyPlaceholderData(userId, serviceLabel, trophyId, local);
    } else {
        const auto found = package->trophies.find(trophyId);
        if (found == package->trophies.end()) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
        fillTrophyDataFromPackage(userId, serviceLabel, found->second, local);
    }
    if (!GuestCopyOut_nid_no_patch(data, &local, sizeof(local))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemGetTrophySetArray(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, uint32_t offset, uint32_t limit,
                                                  NpTrophy2Details* detailsArray, NpTrophy2Data* dataArray, uint32_t* count) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    if (count == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    const std::uint32_t cappedLimit = std::min(limit, NP_TROPHY2_SYSTEM_MAX_LIST_LIMIT);
    std::uint32_t written = 0;
    NpTrophy2Details localDetails{};
    NpTrophy2Data localData{};
    const auto copyOut = [&] {
        return (detailsArray == nullptr || GuestCopyOut_nid_no_patch(&detailsArray[written], &localDetails, sizeof(localDetails))) &&
               (dataArray == nullptr || GuestCopyOut_nid_no_patch(&dataArray[written], &localData, sizeof(localData)));
    };
    const auto* package = NpTrophy2::Package(serviceLabel);
    if (package == nullptr) {
        const auto trophyIds = packageFreeTrophyIds(serviceLabel);
        const std::size_t start = std::min<std::size_t>(offset, trophyIds.size());
        for (std::size_t i = start; i < trophyIds.size() && written < cappedLimit; ++i, ++written) {
            if (detailsArray != nullptr) fillTrophyPlaceholderDetails(trophyIds[i], localDetails);
            if (dataArray != nullptr) fillTrophyPlaceholderData(userId, serviceLabel, trophyIds[i], localData);
            if (!copyOut()) {
                APS5_INVALID_ARG_EX;
            }
        }
    } else {
        auto it = package->trophies.begin();
        std::advance(it, std::min<std::size_t>(offset, package->trophies.size()));
        for (; it != package->trophies.end() && written < cappedLimit; ++it, ++written) {
            if (detailsArray != nullptr) fillTrophyDetailsFromPackage(it->second, localDetails);
            if (dataArray != nullptr) fillTrophyDataFromPackage(userId, serviceLabel, it->second, localData);
            if (!copyOut()) {
                APS5_INVALID_ARG_EX;
            }
        }
    }
    if (!GuestCopyOut_nid_no_patch(count, &written, sizeof(written))) {
        APS5_INVALID_ARG_EX;
    }
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemListAllTitles(int context, int handle, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::set<std::uint32_t> uniqueLabels;
    for (const auto label : NpTrophy2::InstalledServiceLabels()) uniqueLabels.insert(label);
    for (const auto label : NpTrophy2::TitleStore().ListServiceLabels(std::nullopt)) uniqueLabels.insert(label);
    for (const auto label : NpTrophy2::TitleStats().ListServiceLabels(std::nullopt)) uniqueLabels.insert(label);
    const std::vector<std::uint32_t> labels(uniqueLabels.begin(), uniqueLabels.end());
    return writeTitleList(labels, currentTitleId(), std::nullopt, offset, limit, titles, count);
}

int APS5_VABI sceNpTrophy2SystemListPlayedTitles(int context, int handle, int userId, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::set<std::uint32_t> uniqueLabels;
    for (const auto label : NpTrophy2::TitleStore().ListServiceLabels(userId)) uniqueLabels.insert(label);
    for (const auto label : NpTrophy2::TitleStats().ListServiceLabels(userId)) uniqueLabels.insert(label);
    const std::vector<std::uint32_t> labels(uniqueLabels.begin(), uniqueLabels.end());
    return writeTitleList(labels, currentTitleId(), userId, offset, limit, titles, count);
}

int APS5_VABI sceNpTrophy2SystemListTitlesByNpTitleId(int context, int handle, const char* npTitleId, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::string requestedTitleId;
    if (const int status = readGuestTitleId(npTitleId, requestedTitleId); status != SCE_NP_TROPHY2_OK) return status;
    const auto activeTitle = currentTitleId();
    if (requestedTitleId != activeTitle) {
        return writeTitleList({}, requestedTitleId, std::nullopt, offset, limit, titles, count);
    }
    std::set<std::uint32_t> uniqueLabels;
    for (const auto label : NpTrophy2::InstalledServiceLabels()) uniqueLabels.insert(label);
    for (const auto label : NpTrophy2::TitleStore().ListServiceLabels(std::nullopt)) uniqueLabels.insert(label);
    for (const auto label : NpTrophy2::TitleStats().ListServiceLabels(std::nullopt)) uniqueLabels.insert(label);
    const std::vector<std::uint32_t> labels(uniqueLabels.begin(), uniqueLabels.end());
    return writeTitleList(labels, activeTitle, std::nullopt, offset, limit, titles, count);
}

int APS5_VABI sceNpTrophy2SystemDebugUnlockTrophy(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    if (const auto* package = NpTrophy2::Package(serviceLabel)) {
        if (!package->trophies.contains(trophyId)) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    }
    if (!NpTrophy2::RecordUnlock(userId, serviceLabel, trophyId)) return SCE_NP_TROPHY2_ERROR_TROPHY_ALREADY_UNLOCKED;
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemDebugLockTrophy(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    if (trophyId < 0) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    if (const auto* package = NpTrophy2::Package(serviceLabel)) {
        if (!package->trophies.contains(trophyId)) return SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID;
    }
    if (!NpTrophy2::TitleStore().Lock(userId, serviceLabel, trophyId)) return SCE_NP_TROPHY2_ERROR_TROPHY_NOT_UNLOCKED;
    enqueueUpdate(userId, titleId, serviceLabel);
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemRemoveTitleData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    std::string titleId;
    if (const int status = checkMatchingTitleId(npTitleId, titleId); status != SCE_NP_TROPHY2_OK) return status;
    bool changed = false;
    std::exception_ptr failure;
    {
        std::lock_guard transaction(NpTrophy2::StoreTransactionMutex());
        try {
            changed = NpTrophy2::TitleStore().RemoveTitle(userId, serviceLabel);
            if (NpTrophy2::TitleStats().RemoveTitle(userId, serviceLabel)) changed = true;
        } catch (...) {
            failure = std::current_exception();
        }
    }
    if (changed) enqueueUpdate(userId, titleId, serviceLabel);
    if (failure) std::rethrow_exception(failure);
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemRemoveUserData(int context, int handle, int userId) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    bool changed = false;
    std::exception_ptr failure;
    {
        std::lock_guard transaction(NpTrophy2::StoreTransactionMutex());
        try {
            changed = NpTrophy2::TitleStore().RemoveUser(userId);
            if (NpTrophy2::TitleStats().RemoveUser(userId)) changed = true;
        } catch (...) {
            failure = std::current_exception();
        }
    }
    if (changed) enqueueUpdate(userId, currentTitleId(), 0);
    if (failure) std::rethrow_exception(failure);
    return SCE_NP_TROPHY2_OK;
}

int APS5_VABI sceNpTrophy2SystemRemoveAll(int context, int handle) {
    ErrnoGuard errnoGuard;
    if (const int status = validateContextAndHandle(context, handle); status != SCE_NP_TROPHY2_OK) return status;
    bool changed = false;
    std::exception_ptr failure;
    {
        std::lock_guard transaction(NpTrophy2::StoreTransactionMutex());
        try {
            changed = NpTrophy2::TitleStore().RemoveAll();
            if (NpTrophy2::TitleStats().RemoveAll()) changed = true;
        } catch (...) {
            failure = std::current_exception();
        }
    }
    if (changed) enqueueUpdate(0, currentTitleId(), 0);
    if (failure) std::rethrow_exception(failure);
    return SCE_NP_TROPHY2_OK;
}

}
