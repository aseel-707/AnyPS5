#ifndef CORE_LIBS_PRX_LIBSCENPUNIVERSALDATASYSTEM_NPUNIVERSALDATASYSTEM_HPP
#define CORE_LIBS_PRX_LIBSCENPUNIVERSALDATASYSTEM_NPUNIVERSALDATASYSTEM_HPP

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "SceTypes.hpp"
#include "prx/libSceNpUniversalDataSystem/include/UdsEvent.hpp"
#include "prx/libc/include/General.hpp"

static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_OK = 0;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT = -2141900542;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_PARAM_SIZE = -2141900526;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_ALREADY_INITIALIZED = -2141900520;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED = -2141900521;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_EVENT = -2141900522;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_EVENT_NAME = -2141900531;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_KEY = -2141900524;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_VALUE = -2141900523;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_OBJECT = -2141900519;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY = -2141900518;
static constexpr int SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_OUT_OF_MEMORY = -2141900543;

static constexpr int NP_UNIVERSAL_DATA_SYSTEM_CONTEXT_DEFAULT = 1;
static constexpr int NP_UNIVERSAL_DATA_SYSTEM_HANDLE_DEFAULT  = 1;

namespace Uds {

bool SystemInitialized();

inline int CopyText(const char* text, std::string& copied, int unreadable) {
    if (text == nullptr) return unreadable;
    const int result = CopyGuestString_nid_no_patch(text, std::numeric_limits<std::size_t>::max(), copied);
    if (result == 12) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_OUT_OF_MEMORY;
    return result == 0 ? 0 : unreadable;
}

template <typename TValue>
class Owned {
public:
    TValue* Adopt(std::unique_ptr<TValue> value) {
        std::lock_guard lock(mutex);
        auto* pointer = value.get();
        values.emplace(pointer, std::move(value));
        return pointer;
    }

    void Release(const TValue* value) {
        std::unique_ptr<TValue> released;
        std::lock_guard lock(mutex);
        const auto found = values.find(value);
        if (found == values.end()) return;
        released = std::move(found->second);
        values.erase(found);
    }

    bool Contains(const TValue* value) {
        std::lock_guard lock(mutex);
        return values.contains(value);
    }

    TValue* Find(const TValue* value) {
        if (value == nullptr) return nullptr;
        std::lock_guard lock(mutex);
        const auto found = values.find(value);
        return found == values.end() ? nullptr : found->second.get();
    }

    template <typename F>
    void ForEach(F&& visit) {
        std::lock_guard lock(mutex);
        for (const auto& [pointer, value] : values) visit(value.get());
    }

    void Clear() {
        std::lock_guard lock(mutex);
        values.clear();
    }

private:
    std::mutex mutex;
    std::map<const TValue*, std::unique_ptr<TValue>> values;
};

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

template <typename F>
class RollbackGuard {
public:
    explicit RollbackGuard(F rollback) : action(std::move(rollback)) {}
    ~RollbackGuard() {
        if (active) action();
    }
    void Dismiss() { active = false; }

private:
    F action;
    bool active = true;
};

inline bool GuestCopyInPreservingErrno(void* destination, const void* source, std::size_t bytes) {
    ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

inline bool GuestCopyOutPreservingErrno(void* destination, const void* source, std::size_t bytes) {
    ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, bytes);
}

inline bool GuestWritablePreservingErrno(void* destination, std::size_t bytes) {
    ErrnoGuard guard;
    return GuestWritable_nid_no_patch(destination, bytes);
}

inline void CopyGuestStringChecked(const char* source, std::string& destination, const char* funcName) {
    static constexpr std::size_t limits[] = {256, 4096, 65536, 1048576};
    for (const std::size_t limit : limits) {
        int error = 0;
        {
            ErrnoGuard guard;
            error = CopyGuestString_nid_no_patch(source, limit, destination);
        }
        if (error == 0) return;
        if (error == 12) throw std::bad_alloc();
        if (error == 14) GuestFault_nid_no_patch(funcName);
    }
    GuestFault_nid_no_patch(funcName);
}

inline void CopyGuestBinaryChecked(const void* source, std::size_t size, Binary& destination, const char* funcName) {
    destination.clear();
    if (size == 0) return;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::uint8_t chunk[4096]{};
    std::size_t offset = 0;
    while (offset < size) {
        if (base > std::numeric_limits<std::uintptr_t>::max() - offset) GuestFault_nid_no_patch(funcName);
        const std::size_t count = (std::min)(sizeof(chunk), size - offset);
        if (!GuestCopyInPreservingErrno(chunk, reinterpret_cast<const void*>(base + offset), count)) {
            GuestFault_nid_no_patch(funcName);
        }
        destination.insert(destination.end(), chunk, chunk + count);
        offset += count;
    }
}

NpUniversalDataSystemEventPropertyArray* FindPublicArray(const void* target);
NpUniversalDataSystemEventPropertyObject* FindPublicObject(const void* target);

struct ContextOwner {
    std::int32_t userId = 0;
    std::uint32_t serviceLabel = 0;
};

std::optional<ContextOwner> FindContext(int context);

class EventPropertyMutex {
public:
    void lock();
    void unlock();
    bool try_lock();
    std::thread::id Owner() const;

private:
    std::recursive_mutex mutex;
};

EventPropertyMutex& PublicEventPropertyMutex();

enum class EventPropertyCheckpoint { TraversalBegin, TraversalEnd, MutationBegin };
using EventPropertyCheckpointHook = void (*)(EventPropertyCheckpoint checkpoint, std::thread::id lockOwner);

std::atomic<EventPropertyCheckpointHook>& EventPropertyCheckpointSlot();
void NotifyEventPropertyCheckpoint(EventPropertyCheckpoint checkpoint);

}

extern "C" void UdsSetEventPropertyCheckpointHook_nid_no_patch(Uds::EventPropertyCheckpointHook hook);

#endif
