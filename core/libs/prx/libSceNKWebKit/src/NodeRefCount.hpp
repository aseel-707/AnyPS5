#pragma once

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/TreeWalkerExports.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace NKWebKit::WebCoreAbi {

constexpr std::uint32_t NodeRefCountIncrement = 2;

inline std::mutex& NodeRefCountMutex() {
    static std::mutex mutex;
    return mutex;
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
    if (current - need == 0) _ZN7WebCore4Node14removedLastRefEv();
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
        _ZN7WebCore4Node14removedLastRefEv();
        return;
    }
    WriteNodeRefCountUnlocked(node, updated, function);
}

template<typename Publish>
inline void SwapNodeRefCount(Node* toAdd, Node* toSub, Publish&& publish, const char* function) {
    if (toAdd == toSub) return;
    std::lock_guard<std::mutex> lock(NodeRefCountMutex());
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
            _ZN7WebCore4Node14removedLastRefEv();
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
            }
        }
        throw;
    }
    if (toSub) {
        WriteNodeRefCountUnlocked(toSub, subCurrent - NodeRefCountIncrement, function);
    }
}

}  // namespace NKWebKit::WebCoreAbi
