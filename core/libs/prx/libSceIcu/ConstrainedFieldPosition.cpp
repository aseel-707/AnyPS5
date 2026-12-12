#include "prx/libSceIcu/ConstrainedFieldPositionInternal.hpp"
#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestPtr.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>

namespace {

constexpr std::int32_t Magic = 0x55434600;
constexpr std::int32_t IllegalArgumentError = 1;
constexpr std::int32_t InvalidFormatError = 3;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t CategoryUndefined = 0;

struct Position {
    std::int32_t magic = Magic;
    std::int32_t field = 0;
    std::int32_t start = 0;
    std::int32_t limit = 0;
    std::int32_t category = CategoryUndefined;
    Icu::ConstrainedFieldConstraint constraint = Icu::ConstrainedFieldConstraint::None;
    std::int64_t context = 0;
    std::mutex mutex;
};

std::mutex g_positionsMutex;
std::unordered_map<const Position*, std::shared_ptr<Position>> g_openPositions;

std::shared_ptr<Position> AcquirePosition(const Position* position) {
    if (!position) return nullptr;
    std::lock_guard lock(g_positionsMutex);
    const auto it = g_openPositions.find(position);
    return it == g_openPositions.end() ? nullptr : it->second;
}

template <typename T>
bool GuestCopyIn(T& out, const void* source) {
    return GuestPtr<const T>(source).CopyIn(out);
}

template <typename T>
bool GuestCopyOut(void* destination, const T& value) {
    return GuestPtr<T>(destination).CopyOut(value);
}

bool GuestWritable(void* destination, std::size_t bytes) {
    const int savedErrno = errno;
    bool writable = false;
    {
        const GuestArena::HostWrite guard(destination, bytes);
        writable = guard.Open() && GuestWritable_nid_no_patch(destination, bytes);
    }
    errno = savedErrno;
    return writable;
}

std::shared_ptr<Position> Validate(const UConstrainedFieldPosition* handle, std::int32_t* error, const char* caller) {
    if (!error) APS5_INVALID_ARG_EX;
    std::int32_t currentError = 0;
    if (!GuestCopyIn(currentError, error)) GuestFault_nid_no_patch(caller);
    if (currentError > 0) return nullptr;
    if (!handle) {
        if (!GuestCopyOut(error, IllegalArgumentError)) GuestFault_nid_no_patch(caller);
        return nullptr;
    }
    std::int32_t magic = 0;
    if (!GuestCopyIn(magic, handle)) GuestFault_nid_no_patch(caller);
    const auto* raw = reinterpret_cast<const Position*>(handle);
    auto position = AcquirePosition(raw);
    if (magic != Magic || !position) {
        if (!GuestCopyOut(error, InvalidFormatError)) GuestFault_nid_no_patch(caller);
        return nullptr;
    }
    return position;
}

}

namespace Icu {

bool AcquireConstrainedFieldPosition(UConstrainedFieldPosition* handle, ConstrainedFieldPositionHandle& out,
                                     ConstrainedFieldPositionState& state) {
    if (!handle) return false;
    auto slot = AcquirePosition(reinterpret_cast<const Position*>(handle));
    if (!slot) return false;
    std::unique_lock<std::mutex> slotLock(slot->mutex);
    if (slot->magic != Magic) return false;
    state.category = slot->category;
    state.field = slot->field;
    state.start = slot->start;
    state.limit = slot->limit;
    state.context = slot->context;
    state.constraint = slot->constraint;
    out.owner = slot;
    out.lock = std::move(slotLock);
    out.slot = slot.get();
    return true;
}

void CommitConstrainedFieldPosition(ConstrainedFieldPositionHandle& handle, const ConstrainedFieldPositionState& state) {
    if (!handle.slot) return;
    auto* position = static_cast<Position*>(handle.slot);
    position->category = state.category;
    position->field = state.field;
    position->start = state.start;
    position->limit = state.limit;
    position->context = state.context;
}

}

extern "C" {

UConstrainedFieldPosition* APS5_VABI ucfpos_open_nid_postfix(std::int32_t* error) {
    std::shared_ptr<Position> position;
    try {
        position = std::make_shared<Position>();
    } catch (const std::bad_alloc&) {
        if (!error) APS5_INVALID_ARG_EX;
        if (!GuestCopyOut(error, MemoryAllocationError)) {
            GuestFault_nid_no_patch(__func__);
        }
        return nullptr;
    }
    auto* raw = position.get();
    {
        std::lock_guard lock(g_positionsMutex);
        g_openPositions.emplace(raw, std::move(position));
    }
    return reinterpret_cast<UConstrainedFieldPosition*>(raw);
}

void APS5_VABI ucfpos_close_nid_postfix(UConstrainedFieldPosition* handle) {
    std::int32_t error = 0;
    auto position = Validate(handle, &error, __func__);
    if (!position) return;
    {
        std::lock_guard lock(g_positionsMutex);
        if (g_openPositions.erase(position.get()) == 0) return;
    }
    std::lock_guard slotLock(position->mutex);
    position->magic = 0;
}

void APS5_VABI ucfpos_constrainCategory_nid_postfix(UConstrainedFieldPosition* handle, std::int32_t category, std::int32_t* error) {
    auto position = Validate(handle, error, __func__);
    if (!position) return;
    std::lock_guard slotLock(position->mutex);
    position->constraint = Icu::ConstrainedFieldConstraint::Category;
    position->category = category;
}

void APS5_VABI ucfpos_constrainField_nid_postfix(UConstrainedFieldPosition* handle, std::int32_t category, std::int32_t field, std::int32_t* error) {
    auto position = Validate(handle, error, __func__);
    if (!position) return;
    std::lock_guard slotLock(position->mutex);
    position->constraint = Icu::ConstrainedFieldConstraint::Field;
    position->category = category;
    position->field = field;
}

std::int32_t APS5_VABI ucfpos_getCategory_nid_postfix(const UConstrainedFieldPosition* handle, std::int32_t* error) {
    auto position = Validate(handle, error, __func__);
    if (!position) return CategoryUndefined;
    std::lock_guard slotLock(position->mutex);
    return position->category;
}

std::int32_t APS5_VABI ucfpos_getField_nid_postfix(const UConstrainedFieldPosition* handle, std::int32_t* error) {
    auto position = Validate(handle, error, __func__);
    if (!position) return 0;
    std::lock_guard slotLock(position->mutex);
    return position->field;
}

void APS5_VABI ucfpos_getIndexes_nid_postfix(const UConstrainedFieldPosition* handle, std::int32_t* start, std::int32_t* limit, std::int32_t* error) {
    auto position = Validate(handle, error, __func__);
    if (!position) return;
    if (!start || !limit) APS5_INVALID_ARG_EX;
    if (!GuestWritable(start, sizeof(*start)) ||
        !GuestWritable(limit, sizeof(*limit))) {
        GuestFault_nid_no_patch(__func__);
    }
    std::int32_t startValue = 0;
    std::int32_t limitValue = 0;
    {
        std::lock_guard slotLock(position->mutex);
        startValue = position->start;
        limitValue = position->limit;
    }
    if (!GuestCopyOut(start, startValue) ||
        !GuestCopyOut(limit, limitValue)) {
        GuestFault_nid_no_patch(__func__);
    }
}

}
