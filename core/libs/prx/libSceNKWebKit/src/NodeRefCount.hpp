#pragma once

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/TreeWalkerExports.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace NKWebKit::WebCoreAbi {

struct PendingNodeReleaseEntry {
    Node* node{nullptr};
    std::uint64_t count{0};
    bool allowZero{false};
};

inline std::mutex& NodeRefCountMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::vector<PendingNodeReleaseEntry>& PendingNodeReleases() {
    static std::vector<PendingNodeReleaseEntry> pending;
    return pending;
}

inline void EnsurePendingNodeReleaseCapacityUnlocked(std::size_t extra) {
    auto& pending = PendingNodeReleases();
    if (pending.capacity() - pending.size() < extra) {
        pending.reserve(pending.size() + extra);
    }
}

inline void EnsurePendingNodeReleaseCapacity(std::size_t extra) {
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    EnsurePendingNodeReleaseCapacityUnlocked(extra);
}

inline void RecordPendingNodeReleaseUnlocked(Node* node, std::uint64_t count, bool allowZero) noexcept {
    if (!node || count == 0) return;
    auto& pending = PendingNodeReleases();
    for (auto& entry : pending) {
        if (entry.node == node) {
            entry.count += count;
            entry.allowZero = entry.allowZero || allowZero;
            return;
        }
    }
    if (pending.size() < pending.capacity()) {
        pending.push_back(PendingNodeReleaseEntry{node, count, allowZero});
        return;
    }
    try {
        pending.push_back(PendingNodeReleaseEntry{node, count, allowZero});
    } catch (...) {
    }
}

inline std::uint32_t* NodeRefCountField(Node* node) {
    return reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(node) + offsetof(Node, refCountAndParentBit));
}

inline const std::uint32_t* NodeRefCountField(const Node* node) {
    return reinterpret_cast<const std::uint32_t*>(
        reinterpret_cast<const unsigned char*>(node) + offsetof(Node, refCountAndParentBit));
}

inline std::uint32_t ReadNodeRefCountUnlocked(const Node* node, const char* function) {
    if (!node) GuestFault_nid_no_patch(function);
    std::uint32_t value = 0;
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(&value, NodeRefCountField(node), sizeof(value));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
    return value;
}

inline void RequireWritableNodeRefCountUnlocked(Node* node, const char* function) {
    if (!node) GuestFault_nid_no_patch(function);
    std::uint32_t* field = NodeRefCountField(node);
    const int savedErrno = errno;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(field, sizeof(std::uint32_t));
        ok = guard.Open() && GuestWritable_nid_no_patch(field, sizeof(std::uint32_t));
    }
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

inline void WriteNodeRefCountUnlocked(Node* node, std::uint32_t value, const char* function) {
    if (!node) GuestFault_nid_no_patch(function);
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(NodeRefCountField(node), &value, sizeof(value));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

inline std::uint32_t ReadNodeRefCount(const Node* node, const char* function) {
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    return ReadNodeRefCountUnlocked(node, function);
}

inline void PreflightAddNodeRefCount(Node* node, std::size_t count, const char* function) {
    if (!node || count == 0) return;
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    const std::uint32_t current = ReadNodeRefCountUnlocked(node, function);
    const std::uint64_t total = static_cast<std::uint64_t>(current)
        + static_cast<std::uint64_t>(count) * NodeRefCountIncrement;
    if (total > UINT32_MAX) GuestFault_nid_no_patch(function);
    RequireWritableNodeRefCountUnlocked(node, function);
}

inline void PreflightSubNodeRefCount(Node* node, std::size_t count, const char* function) {
    if (!node || count == 0) return;
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    const std::uint32_t current = ReadNodeRefCountUnlocked(node, function);
    const std::uint64_t need = static_cast<std::uint64_t>(count) * NodeRefCountIncrement;
    if (current < need) GuestFault_nid_no_patch(function);
    if (current - need == 0) NotImplemented_nid_no_patch("_ZN7WebCore4Node14removedLastRefEv");
    RequireWritableNodeRefCountUnlocked(node, function);
}

inline void AddNodeRefCount(Node* node, std::uint64_t count, const char* function) {
    if (!node || count == 0) return;
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    const std::uint32_t current = ReadNodeRefCountUnlocked(node, function);
    const std::uint64_t delta = count * NodeRefCountIncrement;
    if (delta > UINT32_MAX || current > UINT32_MAX - static_cast<std::uint32_t>(delta)) {
        GuestFault_nid_no_patch(function);
    }
    WriteNodeRefCountUnlocked(node, current + static_cast<std::uint32_t>(delta), function);
}

inline void SubNodeRefCount(Node* node, std::uint64_t count, bool allowZero, const char* function) {
    if (!node || count == 0) return;
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    const std::uint32_t current = ReadNodeRefCountUnlocked(node, function);
    const std::uint64_t delta = count * NodeRefCountIncrement;
    if (delta > current) GuestFault_nid_no_patch(function);
    const std::uint32_t updated = current - static_cast<std::uint32_t>(delta);
    if (!allowZero && updated == 0) {
        NotImplemented_nid_no_patch("_ZN7WebCore4Node14removedLastRefEv");
        return;
    }
    WriteNodeRefCountUnlocked(node, updated, function);
}

inline void FlushPendingNodeReleasesUnlocked(const char* function) {
    auto& pending = PendingNodeReleases();
    std::size_t writeIndex = 0;
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const auto entry = pending[i];
        if (!entry.node || entry.count == 0) continue;
        bool flushed = false;
        try {
            const std::uint32_t current = ReadNodeRefCountUnlocked(entry.node, function);
            const std::uint64_t delta = entry.count * NodeRefCountIncrement;
            if (delta <= current) {
                const std::uint32_t updated = current - static_cast<std::uint32_t>(delta);
                if (entry.allowZero || updated != 0) {
                    WriteNodeRefCountUnlocked(entry.node, updated, function);
                    flushed = true;
                }
            }
        } catch (...) {
        }
        if (!flushed) {
            pending[writeIndex++] = entry;
        }
    }
    pending.resize(writeIndex);
}

inline void FlushPendingNodeReleases(const char* function) {
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    FlushPendingNodeReleasesUnlocked(function);
}

inline void ReleaseNodeRefDuringUnwind(Node* node, const char* function) noexcept {
    if (!node) return;
    try {
        std::lock_guard<std::mutex> lock(NodeRefCountMutex());
        try {
            const std::uint32_t current = ReadNodeRefCountUnlocked(node, function);
            if (current < NodeRefCountIncrement) {
                RecordPendingNodeReleaseUnlocked(node, 1, true);
                return;
            }
            WriteNodeRefCountUnlocked(node, current - NodeRefCountIncrement, function);
        } catch (...) {
            RecordPendingNodeReleaseUnlocked(node, 1, true);
        }
    } catch (...) {
    }
}

template<typename Publish>
inline void SwapNodeRefCount(Node* toAdd, Node* toSub, Publish&& publish, const char* function) {
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
    FlushPendingNodeReleasesUnlocked(function);
    if (toAdd == toSub) return;
    EnsurePendingNodeReleaseCapacityUnlocked(2);
    std::uint32_t addCurrent = 0;
    std::uint32_t subCurrent = 0;
    if (toAdd) {
        addCurrent = ReadNodeRefCountUnlocked(toAdd, function);
        const std::uint64_t total = static_cast<std::uint64_t>(addCurrent) + NodeRefCountIncrement;
        if (total > UINT32_MAX) GuestFault_nid_no_patch(function);
        RequireWritableNodeRefCountUnlocked(toAdd, function);
    }
    if (toSub) {
        subCurrent = ReadNodeRefCountUnlocked(toSub, function);
        if (subCurrent < NodeRefCountIncrement) GuestFault_nid_no_patch(function);
        if (subCurrent - NodeRefCountIncrement == 0) {
            NotImplemented_nid_no_patch("_ZN7WebCore4Node14removedLastRefEv");
            return;
        }
        RequireWritableNodeRefCountUnlocked(toSub, function);
    }
    if (toAdd) {
        WriteNodeRefCountUnlocked(toAdd, addCurrent + NodeRefCountIncrement, function);
    }
    try {
        publish();
    } catch (...) {
        if (toAdd) {
            try {
                WriteNodeRefCountUnlocked(toAdd, addCurrent, function);
            } catch (...) {
                RecordPendingNodeReleaseUnlocked(toAdd, 1, true);
            }
        }
        throw;
    }
    if (toSub) {
        try {
            WriteNodeRefCountUnlocked(toSub, subCurrent - NodeRefCountIncrement, function);
        } catch (...) {
            RecordPendingNodeReleaseUnlocked(toSub, 1, false);
            throw;
        }
    }
}

}  // namespace NKWebKit::WebCoreAbi
