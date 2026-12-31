#include "prx/libSceNpTrophy2/include/TrophyStore.hpp"
#include "prx/libSceNpTrophy2/include/TitleTrophies.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/RenameReplacing.hpp"
#include "prx/libkernel/AppMetadata/include/AppMetadata.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <locale>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace NpTrophy2 {

namespace {

class RecordLock {
public:
    explicit RecordLock(const std::filesystem::path& directory) {
        if (std::filesystem::create_directories(directory)) RecordWrittenPath_nid_no_patch(directory);
#ifdef _WIN32
        handle = CreateMutexW(nullptr, FALSE, L"Local\\AnyPS5.TrophyStore.Writer");
        if (handle == nullptr) throw std::system_error(GetLastError(), std::system_category(), "create trophy writer mutex");
        const auto result = WaitForSingleObject(handle, INFINITE);
        if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) return;
        const auto error = GetLastError();
        CloseHandle(handle);
        throw std::system_error(error, std::system_category(), "lock trophy records");
#else
        descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (descriptor < 0) throw std::system_error(errno, std::generic_category(), "open trophy directory");
        while (::flock(descriptor, LOCK_EX) != 0) {
            if (errno == EINTR) continue;
            const int error = errno;
            ::close(descriptor);
            throw std::system_error(error, std::generic_category(), "lock trophy records");
        }
#endif
    }

    RecordLock(const RecordLock&) = delete;
    RecordLock& operator=(const RecordLock&) = delete;

    ~RecordLock() {
#ifdef _WIN32
        ReleaseMutex(handle);
        CloseHandle(handle);
#else
        ::close(descriptor);
#endif
    }

private:
#ifdef _WIN32
    HANDLE handle;
#else
    int descriptor;
#endif
};

template <typename TValue>
bool parseNumber(std::string_view text, TValue& value) {
    const auto* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && stop == end;
}

template <typename TKey>
bool negative(TKey key) {
    if constexpr (std::is_signed_v<TKey>) return key < 0;
    return false;
}

template <typename TKey>
std::map<TKey, std::uint64_t> readRecord(const std::filesystem::path& path, const std::string& what, const char* pair) {
    std::map<TKey, std::uint64_t> values;
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error) throw std::filesystem::filesystem_error("cannot check the " + what, path, error);
    if (!exists) return values;
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read the " + what + " " + path.string());
    std::string line;
    std::size_t number = 0;
    while (std::getline(file, line)) {
        ++number;
        const auto space = line.find(' ');
        TKey key{};
        std::uint64_t value = 0;
        const std::string_view text(line);
        if (space == std::string::npos || !parseNumber(text.substr(0, space), key) || negative(key) || !parseNumber(text.substr(space + 1), value) || !values.emplace(key, value).second) {
            throw std::runtime_error("the " + what + " " + path.string() + " has a line " + std::to_string(number) + " that is not a new '" + pair + "' pair");
        }
    }
    if (file.bad()) throw std::runtime_error("cannot read the " + what + " " + path.string());
    return values;
}

template <typename TKey>
void writeRecord(const std::filesystem::path& path, const std::map<TKey, std::uint64_t>& values, const std::string& what) {
    auto temporary = path;
    temporary += ".tmp";
    struct StagedRecord {
        const std::filesystem::path& path;
        bool pending = false;
        ~StagedRecord() {
            if (!pending) return;
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } staged{temporary};
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (file.is_open()) {
            staged.pending = true;
            file.imbue(std::locale::classic());
            for (const auto& [key, value] : values) file << key << ' ' << value << '\n';
            file.close();
        }
        if (!file) throw std::runtime_error("cannot write the " + what + " " + temporary.string());
    }
    File::RenameReplacing(temporary, path);
    staged.pending = false;
    RecordWrittenPath_nid_no_patch(path);
}

std::string recordName(std::int32_t userId, std::uint32_t serviceLabel) {
    return std::to_string(userId) + "_" + std::to_string(serviceLabel);
}

bool parseRecordFilename(std::string_view filename, std::string_view suffix, std::int32_t& userId, std::uint32_t& serviceLabel) {
    if (!filename.ends_with(suffix)) return false;
    const auto stem = filename.substr(0, filename.size() - suffix.size());
    const auto underscore = stem.find('_');
    if (underscore == std::string_view::npos || underscore == 0 || underscore + 1 >= stem.size()) return false;
    return parseNumber(stem.substr(0, underscore), userId) && parseNumber(stem.substr(underscore + 1), serviceLabel);
}

bool removeRecordFile(const std::filesystem::path& path) {
    std::error_code error;
    const bool removed = std::filesystem::remove(path, error);
    if (error) throw std::filesystem::filesystem_error("cannot remove the trophy record", path, error);
    if (removed) {
        const auto parent = path.parent_path();
        if (!parent.empty()) RecordWrittenPath_nid_no_patch(parent);
    }
    return removed;
}

template <typename TCallback>
void forEachDirectoryEntry(const std::filesystem::path& directory, TCallback&& callback) {
    std::error_code error;
    const bool exists = std::filesystem::exists(directory, error);
    if (error) throw std::filesystem::filesystem_error("cannot check the trophy directory", directory, error);
    if (!exists) return;
    std::filesystem::directory_iterator it(directory, error);
    if (error == std::errc::no_such_file_or_directory) return;
    if (error) throw std::filesystem::filesystem_error("cannot list the trophy directory", directory, error);
    for (const std::filesystem::directory_iterator end; it != end;) {
        callback(*it);
        it.increment(error);
        if (error) throw std::filesystem::filesystem_error("cannot list the trophy directory", directory, error);
    }
}

struct Listener {
    std::uint64_t id = 0;
    NpTrophy2UnlockListener callback = nullptr;
    void* context = nullptr;
};

struct Listeners {
    std::mutex mutex;
    std::recursive_mutex dispatch;
    std::vector<Listener> entries;
    std::uint64_t next = 1;
};

bool registered(Listeners& registry, std::uint64_t id) {
    std::lock_guard lock(registry.mutex);
    return std::any_of(registry.entries.begin(), registry.entries.end(), [id](const Listener& entry) { return entry.id == id; });
}

Listeners& listeners() {
    static Listeners registry;
    return registry;
}

}

std::uint64_t CurrentTick() {
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return UnixEpochTick + static_cast<std::uint64_t>(now);
}

TrophyStore::TrophyStore(std::filesystem::path directory) : directory(std::move(directory)) {}

std::filesystem::path TrophyStore::RecordPath(std::int32_t userId, std::uint32_t serviceLabel) const {
    return directory / (recordName(userId, serviceLabel) + ".txt");
}

TrophyStore::Unlocks& TrophyStore::record(const Key& key, bool refresh) {
    const auto found = records.find(key);
    if (found != records.end() && !refresh) return found->second;
    auto unlocks = readRecord<std::int32_t>(RecordPath(key.first, key.second), "trophy record", "<trophy id> <unlock tick>");
    return records.insert_or_assign(key, std::move(unlocks)).first->second;
}

void TrophyStore::save(const Key& key, const Unlocks& unlocks) const {
    writeRecord(RecordPath(key.first, key.second), unlocks, "trophy record");
}

bool TrophyStore::Unlock(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId, std::uint64_t tick) {
    if (trophyId < 0) throw std::invalid_argument("trophy " + std::to_string(trophyId) + " cannot be unlocked: trophy ids are not negative");
    std::lock_guard lock(mutex);
    const Key key{userId, serviceLabel};
    const RecordLock writer(directory);
    auto& unlocks = record(key, true);
    if (unlocks.contains(trophyId)) return false;
    auto updated = unlocks;
    updated.emplace(trophyId, tick);
    save(key, updated);
    unlocks = std::move(updated);
    return true;
}

bool TrophyStore::Lock(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId) {
    if (trophyId < 0) throw std::invalid_argument("trophy " + std::to_string(trophyId) + " cannot be locked: trophy ids are not negative");
    std::lock_guard lock(mutex);
    const Key key{userId, serviceLabel};
    auto& unlocks = record(key);
    if (!unlocks.contains(trophyId)) return false;
    auto updated = unlocks;
    updated.erase(trophyId);
    save(key, updated);
    unlocks = std::move(updated);
    return true;
}

std::optional<std::uint64_t> TrophyStore::UnlockTick(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId) {
    std::lock_guard lock(mutex);
    const auto& unlocks = record({userId, serviceLabel});
    const auto found = unlocks.find(trophyId);
    if (found == unlocks.end()) return std::nullopt;
    return found->second;
}

std::size_t TrophyStore::UnlockCount(std::int32_t userId, std::uint32_t serviceLabel) {
    std::lock_guard lock(mutex);
    return record({userId, serviceLabel}).size();
}

std::vector<std::int32_t> TrophyStore::RecordedTrophyIds(std::uint32_t serviceLabel) {
    std::lock_guard lock(mutex);
    std::vector<std::int32_t> ids;
    for (const auto& [key, unlocks] : records) {
        if (key.second != serviceLabel) continue;
        for (const auto& [trophyId, tick] : unlocks) {
            (void)tick;
            ids.push_back(trophyId);
        }
    }
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        if (name.ends_with(".stats.txt")) return;
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (!parseRecordFilename(name, ".txt", fileUser, fileLabel) || fileLabel != serviceLabel) return;
        for (const auto& [trophyId, tick] : record({fileUser, fileLabel})) {
            (void)tick;
            ids.push_back(trophyId);
        }
    });
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

bool TrophyStore::RemoveTitle(std::int32_t userId, std::uint32_t serviceLabel) {
    std::lock_guard lock(mutex);
    const bool removedFile = removeRecordFile(RecordPath(userId, serviceLabel));
    const auto found = records.find({userId, serviceLabel});
    const bool hadCached = found != records.end() && !found->second.empty();
    if (found != records.end()) records.erase(found);
    return removedFile || hadCached;
}

bool TrophyStore::RemoveUser(std::int32_t userId) {
    std::lock_guard lock(mutex);
    std::vector<std::pair<Key, std::filesystem::path>> toRemove;
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        if (name.ends_with(".stats.txt")) return;
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (parseRecordFilename(name, ".txt", fileUser, fileLabel) && fileUser == userId) {
            toRemove.emplace_back(Key{fileUser, fileLabel}, entry.path());
        }
    });
    bool changed = false;
    for (const auto& [key, path] : toRemove) {
        if (removeRecordFile(path)) changed = true;
        const auto found = records.find(key);
        if (found != records.end()) {
            if (!found->second.empty()) changed = true;
            records.erase(found);
        }
    }
    for (auto it = records.begin(); it != records.end();) {
        if (it->first.first == userId) {
            if (!it->second.empty()) changed = true;
            it = records.erase(it);
        } else {
            ++it;
        }
    }
    return changed;
}

bool TrophyStore::RemoveAll() {
    std::lock_guard lock(mutex);
    std::vector<std::pair<Key, std::filesystem::path>> toRemove;
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        if (name.ends_with(".stats.txt")) return;
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (parseRecordFilename(name, ".txt", fileUser, fileLabel)) {
            toRemove.emplace_back(Key{fileUser, fileLabel}, entry.path());
        }
    });
    bool changed = false;
    for (const auto& [key, path] : toRemove) {
        if (removeRecordFile(path)) changed = true;
        const auto found = records.find(key);
        if (found != records.end()) {
            if (!found->second.empty()) changed = true;
            records.erase(found);
        }
    }
    for (const auto& [key, unlocks] : records) {
        (void)key;
        if (!unlocks.empty()) changed = true;
    }
    records.clear();
    return changed;
}

std::vector<std::uint32_t> TrophyStore::ListServiceLabels(std::optional<std::int32_t> userId) {
    std::lock_guard lock(mutex);
    std::vector<std::uint32_t> labels;
    for (const auto& [key, unlocks] : records) {
        if (unlocks.empty()) continue;
        if (!userId || key.first == *userId) labels.push_back(key.second);
    }
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        if (name.ends_with(".stats.txt")) return;
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (!parseRecordFilename(name, ".txt", fileUser, fileLabel)) return;
        if (userId && fileUser != *userId) return;
        if (!record({fileUser, fileLabel}).empty()) labels.push_back(fileLabel);
    });
    std::sort(labels.begin(), labels.end());
    labels.erase(std::unique(labels.begin(), labels.end()), labels.end());
    return labels;
}

TrophyStore& TitleStore() {
    static TrophyStore store(ResolvePath_nid_no_patch(TrophyRootGuest));
    return store;
}

StatStore::StatStore(std::filesystem::path directory) : directory(std::move(directory)) {}

std::filesystem::path StatStore::RecordPath(std::int32_t userId, std::uint32_t serviceLabel) const {
    return directory / (recordName(userId, serviceLabel) + ".stats.txt");
}

StatStore::Stats& StatStore::record(const Key& key, bool refresh) {
    const auto found = records.find(key);
    if (found != records.end() && !refresh) return found->second;
    auto stats = readRecord<std::uint64_t>(RecordPath(key.first, key.second), "stat record", "<stat id> <value>");
    return records.insert_or_assign(key, std::move(stats)).first->second;
}

void StatStore::Set(std::int32_t userId, std::uint32_t serviceLabel, std::uint64_t statId, std::uint64_t value) {
    std::lock_guard lock(mutex);
    const Key key{userId, serviceLabel};
    const RecordLock writer(directory);
    auto& stats = record(key, true);
    if (const auto found = stats.find(statId); found != stats.end() && found->second == value) return;
    auto updated = stats;
    updated[statId] = value;
    writeRecord(RecordPath(userId, serviceLabel), updated, "stat record");
    stats = std::move(updated);
}

std::uint64_t StatStore::Raise(std::int32_t userId, std::uint32_t serviceLabel, std::uint64_t statId, std::uint64_t value) {
    std::lock_guard lock(mutex);
    const Key key{userId, serviceLabel};
    const RecordLock writer(directory);
    auto& stats = record(key, true);
    if (const auto found = stats.find(statId); found != stats.end() && found->second >= value) return found->second;
    auto updated = stats;
    updated[statId] = value;
    writeRecord(RecordPath(userId, serviceLabel), updated, "stat record");
    stats = std::move(updated);
    return value;
}

std::uint64_t StatStore::UpdateBits(std::int32_t userId, std::uint32_t serviceLabel, std::uint64_t statId, std::uint64_t initial, std::uint64_t mask, bool clear) {
    std::lock_guard lock(mutex);
    const RecordLock writer(directory);
    auto& stats = record({userId, serviceLabel}, true);
    const auto found = stats.find(statId);
    const auto previous = found == stats.end() ? initial : found->second;
    const auto value = clear ? previous & ~mask : previous | mask;
    if (found != stats.end() && previous == value) return value;
    auto updated = stats;
    updated[statId] = value;
    writeRecord(RecordPath(userId, serviceLabel), updated, "stat record");
    stats = std::move(updated);
    return value;
}

std::uint64_t StatStore::Increment(std::int32_t userId, std::uint32_t serviceLabel, std::uint64_t statId, std::uint64_t initial, std::uint64_t maximum) {
    std::lock_guard lock(mutex);
    const RecordLock writer(directory);
    auto& stats = record({userId, serviceLabel}, true);
    const auto found = stats.find(statId);
    const auto previous = found == stats.end() ? initial : std::max(initial, found->second);
    const auto value = previous < maximum ? previous + 1 : maximum;
    if (found != stats.end() && found->second == value) return value;
    auto updated = stats;
    updated[statId] = value;
    writeRecord(RecordPath(userId, serviceLabel), updated, "stat record");
    stats = std::move(updated);
    return value;
}

std::optional<std::uint64_t> StatStore::Value(std::int32_t userId, std::uint32_t serviceLabel, std::uint64_t statId) {
    std::lock_guard lock(mutex);
    const auto& stats = record({userId, serviceLabel});
    const auto found = stats.find(statId);
    if (found == stats.end()) return std::nullopt;
    return found->second;
}

std::map<std::uint64_t, std::uint64_t> StatStore::Values(std::int32_t userId, std::uint32_t serviceLabel) {
    std::lock_guard lock(mutex);
    return record({userId, serviceLabel});
}

bool StatStore::RemoveTitle(std::int32_t userId, std::uint32_t serviceLabel) {
    std::lock_guard lock(mutex);
    const bool removedFile = removeRecordFile(RecordPath(userId, serviceLabel));
    const auto found = records.find({userId, serviceLabel});
    const bool hadCached = found != records.end() && !found->second.empty();
    if (found != records.end()) records.erase(found);
    return removedFile || hadCached;
}

bool StatStore::RemoveUser(std::int32_t userId) {
    std::lock_guard lock(mutex);
    std::vector<std::pair<Key, std::filesystem::path>> toRemove;
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (parseRecordFilename(name, ".stats.txt", fileUser, fileLabel) && fileUser == userId) {
            toRemove.emplace_back(Key{fileUser, fileLabel}, entry.path());
        }
    });
    bool changed = false;
    for (const auto& [key, path] : toRemove) {
        if (removeRecordFile(path)) changed = true;
        const auto found = records.find(key);
        if (found != records.end()) {
            if (!found->second.empty()) changed = true;
            records.erase(found);
        }
    }
    for (auto it = records.begin(); it != records.end();) {
        if (it->first.first == userId) {
            if (!it->second.empty()) changed = true;
            it = records.erase(it);
        } else {
            ++it;
        }
    }
    return changed;
}

bool StatStore::RemoveAll() {
    std::lock_guard lock(mutex);
    std::vector<std::pair<Key, std::filesystem::path>> toRemove;
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (parseRecordFilename(name, ".stats.txt", fileUser, fileLabel)) {
            toRemove.emplace_back(Key{fileUser, fileLabel}, entry.path());
        }
    });
    bool changed = false;
    for (const auto& [key, path] : toRemove) {
        if (removeRecordFile(path)) changed = true;
        const auto found = records.find(key);
        if (found != records.end()) {
            if (!found->second.empty()) changed = true;
            records.erase(found);
        }
    }
    for (const auto& [key, stats] : records) {
        (void)key;
        if (!stats.empty()) changed = true;
    }
    records.clear();
    return changed;
}

std::vector<std::uint32_t> StatStore::ListServiceLabels(std::optional<std::int32_t> userId) {
    std::lock_guard lock(mutex);
    std::vector<std::uint32_t> labels;
    for (const auto& [key, stats] : records) {
        if (stats.empty()) continue;
        if (!userId || key.first == *userId) labels.push_back(key.second);
    }
    forEachDirectoryEntry(directory, [&](const std::filesystem::directory_entry& entry) {
        const auto name = entry.path().filename().string();
        std::int32_t fileUser = 0;
        std::uint32_t fileLabel = 0;
        if (!parseRecordFilename(name, ".stats.txt", fileUser, fileLabel)) return;
        if (userId && fileUser != *userId) return;
        if (!record({fileUser, fileLabel}).empty()) labels.push_back(fileLabel);
    });
    std::sort(labels.begin(), labels.end());
    labels.erase(std::unique(labels.begin(), labels.end()), labels.end());
    return labels;
}

StatStore& TitleStats() {
    static StatStore store(ResolvePath_nid_no_patch(TrophyRootGuest));
    return store;
}

std::mutex& StoreTransactionMutex() {
    static std::mutex mutex;
    return mutex;
}

std::optional<std::uint64_t> ContextUnlockTick(int context, std::int32_t trophyId) {
    const auto owner = FindContext(context);
    if (!owner || trophyId < 0) return std::nullopt;
    return TitleStore().UnlockTick(owner->userId, owner->serviceLabel, trophyId);
}

std::size_t ContextUnlockCount(int context) {
    const auto owner = FindContext(context);
    return owner ? TitleStore().UnlockCount(owner->userId, owner->serviceLabel) : 0;
}

bool RecordUnlock(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId) {
    const auto title = GetAppTitleId_nid_postfix();
    const std::string_view titleId(title.value, static_cast<std::size_t>(std::find(std::begin(title.value), std::end(title.value), '\0') - std::begin(title.value)));
    const NpTrophy2Unlock unlock{std::string(titleId), userId, serviceLabel, trophyId, CurrentTick()};
    const bool newlyUnlocked = TitleStore().Unlock(userId, serviceLabel, trophyId, unlock.tick);
    if (newlyUnlocked) {
        std::fprintf(stderr, "[trophy] %s unlocked trophy %d for user %d\n", unlock.titleId.c_str(), trophyId, userId);
    }
    auto& registry = listeners();
    std::lock_guard dispatching(registry.dispatch);
    if (newlyUnlocked) {
        std::vector<Listener> current;
        {
            std::lock_guard lock(registry.mutex);
            current = registry.entries;
        }
        for (const auto& entry : current) {
            if (registered(registry, entry.id)) entry.callback(entry.context, unlock);
        }
    }
    if (const auto* package = Package(serviceLabel)) {
        if (const auto platinum = PlatinumToUnlock(*package, trophyId, UnlockedBy(userId, serviceLabel))) RecordUnlock(userId, serviceLabel, *platinum);
    }
    return newlyUnlocked;
}

}

extern "C" bool NpTrophy2RecordUnlock_nid_no_patch(std::int32_t userId, std::uint32_t serviceLabel, std::int32_t trophyId) {
    if (trophyId < 0) {
        std::fprintf(stderr, "[trophy] ignored the unlock of trophy %d for user %d: trophy ids are not negative\n", trophyId, userId);
        return false;
    }
    if (const auto* package = NpTrophy2::Package(serviceLabel)) {
        if (const auto refusal = NpTrophy2::PostedUnlockRefusal(*package, trophyId)) {
            std::fprintf(stderr, "[trophy] ignored the posted unlock of trophy %d for user %d: %s\n", trophyId, userId, refusal->c_str());
            return false;
        }
    }
    return NpTrophy2::RecordUnlock(userId, serviceLabel, trophyId);
}

extern "C" std::uint64_t NpTrophy2AddUnlockListener_nid_no_patch(NpTrophy2UnlockListener listener, void* context) {
    if (listener == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    auto& registry = NpTrophy2::listeners();
    std::lock_guard lock(registry.mutex);
    const auto id = registry.next++;
    registry.entries.push_back({id, listener, context});
    return id;
}

extern "C" void NpTrophy2RemoveUnlockListener_nid_no_patch(std::uint64_t id) {
    auto& registry = NpTrophy2::listeners();
    std::lock_guard dispatching(registry.dispatch);
    std::lock_guard lock(registry.mutex);
    std::erase_if(registry.entries, [id](const NpTrophy2::Listener& entry) { return entry.id == id; });
}
