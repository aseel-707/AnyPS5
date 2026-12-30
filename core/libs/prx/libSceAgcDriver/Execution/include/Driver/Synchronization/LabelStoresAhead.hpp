#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_SYNCHRONIZATION_LABELSTORESAHEAD_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_SYNCHRONIZATION_LABELSTORESAHEAD_HPP

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace AgcDriver::DriverDetail {

class LabelStoresAhead {
public:
    void Schedule(std::uint32_t queue, std::uint64_t dword) {
        auto& queues = entries[dword];
        auto entry = std::ranges::find(queues, queue, &Entry::queue);
        if (entry == queues.end()) entry = queues.insert(queues.end(), Entry{queue});
        ++entry->scheduled;
        ++entry->unexecuted;
    }

    void Execute(std::uint32_t queue, std::uint64_t dword) {
        const auto found = entries.find(dword);
        if (found == entries.end()) return;
        const auto entry = std::ranges::find(found->second, queue, &Entry::queue);
        if (entry != found->second.end() && entry->unexecuted != 0) --entry->unexecuted;
    }

    void Retire(std::uint32_t queue, std::uint64_t dword) {
        const auto found = entries.find(dword);
        if (found == entries.end()) return;
        const auto entry = std::ranges::find(found->second, queue, &Entry::queue);
        if (entry == found->second.end()) return;
        --entry->scheduled;
        entry->unexecuted = std::min(entry->unexecuted, entry->scheduled);
        if (entry->scheduled != 0) return;
        found->second.erase(entry);
        if (found->second.empty()) entries.erase(found);
    }

    bool Unexecuted(std::uint64_t dword) const {
        const auto found = entries.find(dword);
        return found != entries.end() && std::ranges::any_of(found->second, [](const Entry& entry) { return entry.unexecuted != 0; });
    }

    void Clear() {
        entries.clear();
    }

    bool Empty() const {
        return entries.empty();
    }

private:
    struct Entry {
        std::uint32_t queue = 0;
        std::uint32_t scheduled = 0;
        std::uint32_t unexecuted = 0;
    };

    std::unordered_map<std::uint64_t, std::vector<Entry>> entries;
};

}

#endif
