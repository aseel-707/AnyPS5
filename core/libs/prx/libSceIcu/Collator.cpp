#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "prx/libSceIcu/CollatorBackend.hpp"
#include "prx/libSceIcu/CollatorInternal.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/Iterator.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Set.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/include/CollatorAvailability.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::int32_t UcolDefault = -1;
constexpr std::int32_t UcolEqual = 0;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t BufferOverflowError = 15;
constexpr std::int32_t StackReorderCapacity = 32;

struct NativeCollatorDeleter {
    void operator()(void* ptr) const {
        if (ptr) Icu::CollatorBackend::Close(ptr);
    }
};

struct CollatorSlot {
    void* handle;
    bool owned = true;
    std::shared_mutex mutex;
    explicit CollatorSlot(void* coll, bool isOwned = true) noexcept : handle(coll), owned(isOwned) {}
    ~CollatorSlot() {
        if (owned && handle) Icu::CollatorBackend::Close(handle);
    }
};

using ActiveIterCollatorList = std::vector<const CollatorSlot*>;

struct ActiveIterCollatorsTag {};
struct ActiveExclusiveCollatorsTag {};

ActiveIterCollatorList& ActiveIterCollators() {
    return HostThreadLocal<ActiveIterCollatorList, ActiveIterCollatorsTag>();
}

ActiveIterCollatorList& ActiveExclusiveCollators() {
    return HostThreadLocal<ActiveIterCollatorList, ActiveExclusiveCollatorsTag>();
}

bool IsActiveIterCollator(const CollatorSlot* slot) {
    const auto& active = ActiveIterCollators();
    return std::find(active.begin(), active.end(), slot) != active.end();
}

bool IsActiveExclusiveCollator(const CollatorSlot* slot) {
    const auto& active = ActiveExclusiveCollators();
    return std::find(active.begin(), active.end(), slot) != active.end();
}

class ActiveIterCollatorGuard {
public:
    explicit ActiveIterCollatorGuard(const CollatorSlot* slot)
        : m_active(&ActiveIterCollators()) {
        m_active->push_back(slot);
    }

    ActiveIterCollatorGuard(const ActiveIterCollatorGuard&) = delete;
    ActiveIterCollatorGuard& operator=(const ActiveIterCollatorGuard&) = delete;

    ~ActiveIterCollatorGuard() {
        m_active->pop_back();
    }

private:
    ActiveIterCollatorList* m_active;
};

class CollatorReadLock {
public:
    CollatorReadLock(CollatorSlot& slot, const char* caller) {
        if (IsActiveExclusiveCollator(&slot)) GuestFault_nid_no_patch(caller);
        if (Icu::BreakIteratorBackend::IsInGuestCallback()) {
            m_lock = std::shared_lock<std::shared_mutex>(slot.mutex, std::try_to_lock);
            if (!m_lock.owns_lock()) GuestFault_nid_no_patch(caller);
            return;
        }
        m_lock = std::shared_lock<std::shared_mutex>(slot.mutex);
    }

    CollatorReadLock(const CollatorReadLock&) = delete;
    CollatorReadLock& operator=(const CollatorReadLock&) = delete;

private:
    std::shared_lock<std::shared_mutex> m_lock;
};

class CollatorWriteLock {
public:
    CollatorWriteLock(CollatorSlot& slot, const char* caller) {
        if (IsActiveIterCollator(&slot) || IsActiveExclusiveCollator(&slot)) GuestFault_nid_no_patch(caller);
        if (Icu::BreakIteratorBackend::IsInGuestCallback()) {
            m_lock = std::unique_lock<std::shared_mutex>(slot.mutex, std::try_to_lock);
            if (!m_lock.owns_lock()) GuestFault_nid_no_patch(caller);
            return;
        }
        m_lock = std::unique_lock<std::shared_mutex>(slot.mutex);
    }

    CollatorWriteLock(const CollatorWriteLock&) = delete;
    CollatorWriteLock& operator=(const CollatorWriteLock&) = delete;

private:
    std::unique_lock<std::shared_mutex> m_lock;
};

std::mutex g_collatorsMutex;
std::map<const void*, std::shared_ptr<CollatorSlot>> g_openCollators;

std::shared_ptr<CollatorSlot> AcquireCollator(const void* coll) {
    if (!coll) return nullptr;
    std::lock_guard lock(g_collatorsMutex);
    const auto it = g_openCollators.find(coll);
    return it == g_openCollators.end() ? nullptr : it->second;
}

std::shared_ptr<CollatorSlot> UnregisterCollator(const void* coll) {
    if (!coll) return nullptr;
    std::lock_guard lock(g_collatorsMutex);
    const auto it = g_openCollators.find(coll);
    if (it == g_openCollators.end() || !it->second->owned) return nullptr;
    auto slot = std::move(it->second);
    g_openCollators.erase(it);
    return slot;
}

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    if (!status) GuestFault_nid_no_patch(caller);
    std::int32_t value = 0;
    if (!CopyIn(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    if (!CopyOut(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, std::int32_t length, const char* caller) {
    std::string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t offset = 0;
        char chunk[4096];
        while (remaining > 0) {
            if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
            const std::size_t count = std::min<std::size_t>(remaining, sizeof(chunk));
            if (!CopyIn(chunk, reinterpret_cast<const void*>(base + offset), count)) GuestFault_nid_no_patch(caller);
            text.append(chunk, count);
            offset += count;
            remaining -= count;
        }
        return text;
    }
    std::size_t offset = 0;
    for (;;) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + offset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        const std::size_t count = pageRemaining < 256 ? pageRemaining : 256;
        char chunk[256];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
        offset += count;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t byteOffset = 0;
        char16_t chunk[2048];
        while (remaining > 0) {
            if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
            const std::size_t units = std::min<std::size_t>(remaining, sizeof(chunk) / sizeof(char16_t));
            const std::size_t bytes = units * sizeof(char16_t);
            if (!CopyIn(chunk, reinterpret_cast<const void*>(base + byteOffset), bytes)) GuestFault_nid_no_patch(caller);
            text.append(chunk, units);
            byteOffset += bytes;
            remaining -= units;
        }
        return text;
    }
    std::size_t byteOffset = 0;
    for (;;) {
        if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + byteOffset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        if (pageRemaining < sizeof(char16_t)) {
            char16_t unit = 0;
            if (!CopyIn(&unit, reinterpret_cast<const void*>(address), sizeof(unit))) GuestFault_nid_no_patch(caller);
            if (unit == 0) return text;
            text.push_back(unit);
            byteOffset += sizeof(char16_t);
            continue;
        }
        const std::size_t units = std::min<std::size_t>(pageRemaining / sizeof(char16_t), 256);
        char16_t chunk[256];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), units * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        for (std::size_t i = 0; i < units; ++i) {
            if (chunk[i] == 0) {
                text.append(chunk, i);
                return text;
            }
        }
        text.append(chunk, units);
        byteOffset += units * sizeof(char16_t);
    }
}

struct GuestIteratorState {
    UCharIterator* guest;
    UCharIterator snapshot;
    std::uint32_t validatedMask = 0;
};

constexpr std::uint32_t BitGetIndex = 1u << 0;
constexpr std::uint32_t BitMove = 1u << 1;
constexpr std::uint32_t BitHasNext = 1u << 2;
constexpr std::uint32_t BitHasPrevious = 1u << 3;
constexpr std::uint32_t BitCurrent = 1u << 4;
constexpr std::uint32_t BitNext = 1u << 5;
constexpr std::uint32_t BitPrevious = 1u << 6;
constexpr std::uint32_t BitReserved = 1u << 7;
constexpr std::uint32_t BitGetState = 1u << 8;
constexpr std::uint32_t BitSetState = 1u << 9;

template<typename Fn>
Fn RequireGuestCallback(GuestIteratorState* state, std::uint32_t bit, Fn fn) {
    if ((state->validatedMask & bit) != 0) return fn;
    if (!fn || !GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn))) {
        GuestFault_nid_no_patch("ucol_strcollIter_nid_postfix");
    }
    state->validatedMask |= bit;
    return fn;
}

std::int32_t CallGuestGetIndex(void* rawState, std::int32_t origin) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitGetIndex, state->snapshot.getIndex)(
        state->guest, static_cast<UCharIteratorOrigin>(origin));
}

std::int32_t CallGuestMove(void* rawState, std::int32_t delta, std::int32_t origin) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitMove, state->snapshot.move)(
        state->guest, delta, static_cast<UCharIteratorOrigin>(origin));
}

std::int8_t CallGuestHasNext(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitHasNext, state->snapshot.hasNext)(state->guest);
}

std::int8_t CallGuestHasPrevious(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitHasPrevious, state->snapshot.hasPrevious)(state->guest);
}

std::int32_t CallGuestCurrent(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitCurrent, state->snapshot.current)(state->guest);
}

std::int32_t CallGuestNext(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitNext, state->snapshot.next)(state->guest);
}

std::int32_t CallGuestPrevious(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitPrevious, state->snapshot.previous)(state->guest);
}

std::int32_t CallGuestReserved(void* rawState, std::int32_t something) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitReserved, state->snapshot.reservedFn)(state->guest, something);
}

std::uint32_t CallGuestGetState(void* rawState) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    return RequireGuestCallback(state, BitGetState, state->snapshot.getState)(state->guest);
}

void CallGuestSetState(void* rawState, std::uint32_t stateValue, std::int32_t* status) {
    auto* state = static_cast<GuestIteratorState*>(rawState);
    RequireGuestCallback(state, BitSetState, state->snapshot.setState)(state->guest, stateValue, status);
}

constexpr Icu::CollatorBackend::GuestIteratorOps GuestIterOps{
    CallGuestGetIndex, CallGuestMove, CallGuestHasNext, CallGuestHasPrevious, CallGuestCurrent,
    CallGuestNext, CallGuestPrevious, CallGuestReserved, CallGuestGetState, CallGuestSetState};

GuestIteratorState LoadIteratorState(UCharIterator* guest, const char* caller) {
    GuestIteratorState state{guest, {}, 0};
    if (!CopyIn(&state.snapshot, guest, sizeof(state.snapshot))) GuestFault_nid_no_patch(caller);
    return state;
}

Icu::CollatorBackend::GuestIteratorBridge MakeIteratorBridge(GuestIteratorState& state) noexcept {
    Icu::CollatorBackend::GuestIteratorBridge bridge{};
    bridge.guest = state.guest;
    bridge.state = &state;
    bridge.ops = &GuestIterOps;
    bridge.length = state.snapshot.length;
    bridge.start = state.snapshot.start;
    bridge.index = state.snapshot.index;
    bridge.limit = state.snapshot.limit;
    bridge.reservedField = state.snapshot.reservedField;
    return bridge;
}

} // namespace

namespace Icu::CollatorInternal {

struct StagedBorrowedCollator::Impl {
    void* handle = nullptr;
    std::shared_ptr<CollatorSlot> slot;
    std::map<const void*, std::shared_ptr<CollatorSlot>>::node_type node;
    bool committed = false;

    ~Impl() noexcept {
        if (committed && handle) {
            std::lock_guard lock(g_collatorsMutex);
            const auto it = g_openCollators.find(handle);
            if (it != g_openCollators.end() && it->second == slot) {
                g_openCollators.erase(it);
            }
        }
    }
};

StagedBorrowedCollator::StagedBorrowedCollator() noexcept = default;
StagedBorrowedCollator::StagedBorrowedCollator(std::unique_ptr<Impl> state) noexcept : impl(std::move(state)) {}
StagedBorrowedCollator::StagedBorrowedCollator(StagedBorrowedCollator&&) noexcept = default;
StagedBorrowedCollator& StagedBorrowedCollator::operator=(StagedBorrowedCollator&&) noexcept = default;
StagedBorrowedCollator::~StagedBorrowedCollator() noexcept = default;

void* StagedBorrowedCollator::NativeHandle() const noexcept {
    return impl ? impl->handle : nullptr;
}

void StagedBorrowedCollator::Commit() noexcept {
    if (!impl || impl->committed || !impl->node) return;
    std::lock_guard lock(g_collatorsMutex);
    g_openCollators.insert(std::move(impl->node));
    impl->committed = true;
}

StagedBorrowedCollator StageBorrowedCollator(void* nativeCollator) {
    if (!nativeCollator) return {};
    auto state = std::make_unique<StagedBorrowedCollator::Impl>();
    state->handle = nativeCollator;
    state->slot = std::make_shared<CollatorSlot>(nativeCollator, false);
    std::map<const void*, std::shared_ptr<CollatorSlot>> staging;
    staging.emplace(nativeCollator, state->slot);
    state->node = staging.extract(nativeCollator);
    return StagedBorrowedCollator(std::move(state));
}

BorrowedCollatorLock::BorrowedCollatorLock(const StagedBorrowedCollator& collator, const char* caller) {
    if (!collator.impl || !collator.impl->slot) return;
    auto* slot = collator.impl->slot.get();
    if (IsActiveIterCollator(slot) || IsActiveExclusiveCollator(slot)) GuestFault_nid_no_patch(caller);
    if (Icu::BreakIteratorBackend::IsInGuestCallback()) {
        if (!slot->mutex.try_lock()) GuestFault_nid_no_patch(caller);
    } else {
        slot->mutex.lock();
    }
    try {
        ActiveExclusiveCollators().push_back(slot);
    } catch (...) {
        slot->mutex.unlock();
        throw;
    }
    slot_ = slot;
    mutex_ = &slot->mutex;
}

BorrowedCollatorLock::~BorrowedCollatorLock() noexcept {
    if (!slot_) return;
    auto& active = ActiveExclusiveCollators();
    const auto it = std::find(active.rbegin(), active.rend(), static_cast<const CollatorSlot*>(slot_));
    if (it != active.rend()) active.erase(std::next(it).base());
    static_cast<std::shared_mutex*>(mutex_)->unlock();
}

}

extern "C" {

void APS5_VABI ucol_close_nid_postfix(UCollator* coll) {
    if (!coll) return;
    auto slot = UnregisterCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
}

std::int32_t APS5_VABI ucol_getAttribute_nid_postfix(const UCollator* coll, std::int32_t attr, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0 || !coll) return UcolDefault;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::int32_t outgoing = incoming;
    std::int32_t result = UcolDefault;
    {
        CollatorReadLock lock(*slot, __func__);
        result = Icu::CollatorBackend::GetAttribute(slot->handle, attr, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return result;
}

void APS5_VABI ucol_getContractionsAndExpansions_nid_postfix(const UCollator* coll, USet* contractions, USet* expansions,
                                                             std::int8_t addPrefixes, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!coll) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    auto setLease = Icu::AcquireMutableNativeSets(contractions, expansions, __func__);
    std::int32_t outgoing = incoming;
    {
        CollatorReadLock lock(*slot, __func__);
        Icu::CollatorBackend::GetContractionsAndExpansions(slot->handle, setLease.First(), setLease.Second(),
                                                           addPrefixes != 0, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

}

extern "C" {

UEnumeration* APS5_VABI ucol_getKeywordValues_nid_postfix(const char* keyword, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (!keyword) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    const std::string keywordCopy = ReadGuestCString(keyword, -1, __func__);
    if (keywordCopy != "collation") {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    std::int32_t outgoing = incoming;
    UEnumeration* result = Icu::CollatorBackend::GetKeywordValues(keywordCopy.c_str(), &outgoing, __func__);
    try {
        WriteStatus(status, incoming, outgoing, __func__);
    } catch (...) {
        if (result) uenum_close_nid_postfix(result);
        throw;
    }
    return result;
}

UEnumeration* APS5_VABI ucol_getKeywordValuesForLocale_nid_postfix(const char* key, const char* locale,
                                                                   std::int8_t commonlyUsed, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string keyCopy;
    if (key) keyCopy = ReadGuestCString(key, -1, __func__);
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, -1, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    UEnumeration* result = Icu::CollatorBackend::GetKeywordValuesForLocale(
        key ? keyCopy.c_str() : nullptr, resolvedLocale, commonlyUsed != 0, &outgoing, __func__);
    try {
        WriteStatus(status, incoming, outgoing, __func__);
    } catch (...) {
        if (result) uenum_close_nid_postfix(result);
        throw;
    }
    return result;
}

std::int32_t APS5_VABI ucol_getReorderCodes_nid_postfix(const UCollator* coll, std::int32_t* dest,
                                                        std::int32_t destCapacity, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    if (destCapacity < 0 || (dest == nullptr && destCapacity > 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    std::int32_t outgoing = incoming;
    std::int32_t count = 0;
    if (destCapacity == 0) {
        CollatorReadLock lock(*slot, __func__);
        count = Icu::CollatorBackend::GetReorderCodes(slot->handle, nullptr, 0, &outgoing);
    } else if (destCapacity <= StackReorderCapacity) {
        std::int32_t stackDest[StackReorderCapacity]{};
        {
            CollatorReadLock lock(*slot, __func__);
            count = Icu::CollatorBackend::GetReorderCodes(slot->handle, stackDest, destCapacity, &outgoing);
        }
        if (outgoing <= 0 && count > 0) {
            const auto toCopy = static_cast<std::size_t>(std::min(count, destCapacity));
            if (!CopyOut(dest, stackDest, toCopy * sizeof(std::int32_t))) GuestFault_nid_no_patch(__func__);
        }
    } else {
        std::int32_t probeStatus = incoming;
        std::int32_t probeCount = 0;
        std::int32_t stackDest[StackReorderCapacity]{};
        {
            CollatorReadLock lock(*slot, __func__);
            probeCount = Icu::CollatorBackend::GetReorderCodes(slot->handle, stackDest, StackReorderCapacity, &probeStatus);
        }
        if (probeStatus != BufferOverflowError) {
            outgoing = probeStatus;
            count = probeCount;
            if (outgoing <= 0 && count > 0) {
                const auto toCopy = static_cast<std::size_t>(std::min(count, destCapacity));
                if (!CopyOut(dest, stackDest, toCopy * sizeof(std::int32_t))) GuestFault_nid_no_patch(__func__);
            }
        } else {
            const auto hostCapacity = static_cast<std::size_t>(std::min(destCapacity, probeCount));
            std::vector<std::int32_t> hostDest(hostCapacity);
            {
                CollatorReadLock lock(*slot, __func__);
                count = Icu::CollatorBackend::GetReorderCodes(slot->handle, hostDest.data(),
                                                              static_cast<std::int32_t>(hostCapacity), &outgoing);
            }
            if (outgoing <= 0 && count > 0) {
                const auto toCopy = static_cast<std::size_t>(std::min(count, static_cast<std::int32_t>(hostCapacity)));
                if (!CopyOut(dest, hostDest.data(), toCopy * sizeof(std::int32_t))) GuestFault_nid_no_patch(__func__);
            }
        }
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return count;
}

const char16_t* APS5_VABI ucol_getRules_nid_postfix(const UCollator* coll, std::int32_t* length) {
    if (!coll || !length) GuestFault_nid_no_patch(__func__);
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::int32_t outLength = 0;
    const char16_t* rules = nullptr;
    {
        CollatorReadLock lock(*slot, __func__);
        rules = Icu::CollatorBackend::GetRules(slot->handle, &outLength);
    }
    if (!CopyOut(length, &outLength, sizeof(outLength))) GuestFault_nid_no_patch(__func__);
    return rules;
}

UColAttributeValue APS5_VABI ucol_getStrength_nid_postfix(const UCollator* coll) {
    if (!coll) return UCOL_DEFAULT;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    CollatorReadLock lock(*slot, __func__);
    return static_cast<UColAttributeValue>(Icu::CollatorBackend::GetStrength(slot->handle));
}

USet* APS5_VABI ucol_getTailoredSet_nid_postfix(const UCollator* coll, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::int32_t outgoing = incoming;
    USet* nativeSet = nullptr;
    {
        CollatorReadLock lock(*slot, __func__);
        nativeSet = Icu::CollatorBackend::GetTailoredSet(slot->handle, &outgoing);
    }
    USet* guestSet = nullptr;
    if (outgoing <= 0 && nativeSet) {
        guestSet = Icu::WrapOwnedSet(nativeSet);
        if (!guestSet) outgoing = MemoryAllocationError;
    }
    try {
        WriteStatus(status, incoming, outgoing, __func__);
    } catch (...) {
        if (guestSet) uset_close_nid_postfix(guestSet);
        throw;
    }
    return guestSet;
}

UCollator* APS5_VABI ucol_open_nid_postfix(const char* locale, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, -1, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    std::unique_ptr<void, NativeCollatorDeleter> nativeGuard(
        Icu::CollatorBackend::Open(resolvedLocale, &outgoing));
    if (!nativeGuard) {
        WriteStatus(status, incoming, outgoing, __func__);
        return nullptr;
    }
    auto slot = std::make_shared<CollatorSlot>(nativeGuard.get());
    nativeGuard.release();
    const void* key = slot->handle;
    {
        std::lock_guard lock(g_collatorsMutex);
        g_openCollators.emplace(key, slot);
    }
    try {
        WriteStatus(status, incoming, outgoing, __func__);
    } catch (...) {
        std::lock_guard lock(g_collatorsMutex);
        g_openCollators.erase(key);
        throw;
    }
    return reinterpret_cast<UCollator*>(const_cast<void*>(key));
}

void APS5_VABI ucol_setAttribute_nid_postfix(UCollator* coll, UColAttribute attr, UColAttributeValue value,
                                             std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0 || !coll) return;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::int32_t outgoing = incoming;
    {
        CollatorWriteLock lock(*slot, __func__);
        Icu::CollatorBackend::SetAttribute(slot->handle, static_cast<std::int32_t>(attr),
                                           static_cast<std::int32_t>(value), &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

void APS5_VABI ucol_setStrength_nid_postfix(UCollator* coll, UColAttributeValue strength) {
    if (!coll) return;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    CollatorWriteLock lock(*slot, __func__);
    Icu::CollatorBackend::SetStrength(slot->handle, static_cast<std::int32_t>(strength));
}

std::int32_t APS5_VABI ucol_strcoll_nid_postfix(const UCollator* coll, const char16_t* source, std::int32_t sourceLength,
                                                const char16_t* target, std::int32_t targetLength) {
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    if ((source == nullptr && sourceLength != 0) || (target == nullptr && targetLength != 0) ||
        sourceLength < -1 || targetLength < -1) {
        return UcolEqual;
    }
    std::u16string sourceCopy;
    if (source) sourceCopy = ReadGuestU16String(source, sourceLength, __func__);
    std::u16string targetCopy;
    if (target) targetCopy = ReadGuestU16String(target, targetLength, __func__);
    const auto* srcPtr = source ? sourceCopy.c_str() : nullptr;
    const auto srcLen = source ? static_cast<std::int32_t>(sourceCopy.size()) : 0;
    const auto* tgtPtr = target ? targetCopy.c_str() : nullptr;
    const auto tgtLen = target ? static_cast<std::int32_t>(targetCopy.size()) : 0;
    CollatorReadLock lock(*slot, __func__);
    return Icu::CollatorBackend::Strcoll(slot->handle, srcPtr, srcLen, tgtPtr, tgtLen);
}

std::int32_t APS5_VABI ucol_strcollUTF8_nid_postfix(const UCollator* coll, const char* source, std::int32_t sourceLength,
                                                    const char* target, std::int32_t targetLength,
                                                    std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return UcolEqual;
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    if ((source == nullptr && sourceLength != 0) || (target == nullptr && targetLength != 0) ||
        sourceLength < -1 || targetLength < -1) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return UcolEqual;
    }
    std::string sourceCopy;
    if (source) sourceCopy = ReadGuestCString(source, sourceLength, __func__);
    std::string targetCopy;
    if (target) targetCopy = ReadGuestCString(target, targetLength, __func__);
    const auto* srcPtr = source ? sourceCopy.c_str() : nullptr;
    const auto srcLen = source ? static_cast<std::int32_t>(sourceCopy.size()) : 0;
    const auto* tgtPtr = target ? targetCopy.c_str() : nullptr;
    const auto tgtLen = target ? static_cast<std::int32_t>(targetCopy.size()) : 0;
    std::int32_t outgoing = incoming;
    std::int32_t result = UcolEqual;
    {
        CollatorReadLock lock(*slot, __func__);
        result = Icu::CollatorBackend::StrcollUTF8(slot->handle, srcPtr, srcLen, tgtPtr, tgtLen, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return result;
}

std::int32_t APS5_VABI ucol_strcollIter_nid_postfix(const UCollator* coll, UCharIterator* sIter, UCharIterator* tIter,
                                                    std::int32_t* status) {
    if (!status) return UcolEqual;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return UcolEqual;
    if (!sIter || !tIter || !coll) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return UcolEqual;
    }
    auto slot = AcquireCollator(coll);
    if (!slot) GuestFault_nid_no_patch(__func__);
    auto sourceState = LoadIteratorState(sIter, __func__);
    if (sIter == tIter) return UcolEqual;
    auto targetState = LoadIteratorState(tIter, __func__);
    auto sourceBridge = MakeIteratorBridge(sourceState);
    auto targetBridge = MakeIteratorBridge(targetState);
    std::int32_t cloneStatus = 0;
    std::unique_ptr<void, NativeCollatorDeleter> snapshot;
    {
        CollatorReadLock lock(*slot, __func__);
        snapshot.reset(Icu::CollatorBackend::Clone(slot->handle, &cloneStatus));
    }
    if (cloneStatus > 0 || !snapshot) {
        WriteStatus(status, incoming, cloneStatus > 0 ? cloneStatus : MemoryAllocationError, __func__);
        return UcolEqual;
    }
    std::int32_t outgoing = incoming;
    std::int32_t result = UcolEqual;
    {
        ActiveIterCollatorGuard iterGuard(slot.get());
        result = Icu::CollatorBackend::StrcollIter(snapshot.get(), &sourceBridge, &targetBridge, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return result;
}

}
