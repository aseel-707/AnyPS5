#include "prx/libSceNpUniversalDataSystem/include/Api.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include "NpUniversalDataSystem.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace Uds {

namespace {
thread_local int eventPropertyMutexDepth = 0;
}

Owned<NpUniversalDataSystemEventPropertyArray>& PublicEventPropertyArrays() {
    static Owned<NpUniversalDataSystemEventPropertyArray> registry;
    return registry;
}

EventPropertyMutex& PublicEventPropertyMutex() {
    static EventPropertyMutex mutex;
    return mutex;
}

void EventPropertyMutex::lock() {
    mutex.lock();
    ++eventPropertyMutexDepth;
}

void EventPropertyMutex::unlock() {
    --eventPropertyMutexDepth;
    mutex.unlock();
}

bool EventPropertyMutex::try_lock() {
    if (!mutex.try_lock()) return false;
    ++eventPropertyMutexDepth;
    return true;
}

std::thread::id EventPropertyMutex::Owner() const {
    return eventPropertyMutexDepth > 0 ? std::this_thread::get_id() : std::thread::id{};
}

std::atomic<EventPropertyCheckpointHook>& EventPropertyCheckpointSlot() {
    static std::atomic<EventPropertyCheckpointHook> slot{nullptr};
    return slot;
}

void NotifyEventPropertyCheckpoint(EventPropertyCheckpoint checkpoint) {
    const auto hook = EventPropertyCheckpointSlot().load(std::memory_order_acquire);
    if (hook != nullptr) hook(checkpoint, PublicEventPropertyMutex().Owner());
}

Owned<NpUniversalDataSystemEventPropertyObject>& PublicEventPropertyObjects();

bool PublicObjectIsLive(const void* target);

Owned<NpUniversalDataSystemEvent>& PublicEvents();

}

namespace {

NpUniversalDataSystemEventPropertyArray* ValueFindArray(Uds::Value& value, const void* target);

NpUniversalDataSystemEventPropertyArray* ArrayFindArray(NpUniversalDataSystemEventPropertyArray* array, const void* target) {
    if (array == target) return array;
    for (auto& value : array->values) {
        if (auto* found = ValueFindArray(value, target)) return found;
    }
    return nullptr;
}

NpUniversalDataSystemEventPropertyArray* ObjectFindArray(NpUniversalDataSystemEventPropertyObject* object, const void* target) {
    for (auto& [key, value] : object->properties) {
        if (auto* found = ValueFindArray(value, target)) return found;
    }
    return nullptr;
}

NpUniversalDataSystemEventPropertyArray* ValueFindArray(Uds::Value& value, const void* target) {
    if (auto* object = std::get_if<std::shared_ptr<NpUniversalDataSystemEventPropertyObject>>(&value)) {
        return ObjectFindArray(object->get(), target);
    }
    if (auto* array = std::get_if<std::shared_ptr<NpUniversalDataSystemEventPropertyArray>>(&value)) {
        return ArrayFindArray(array->get(), target);
    }
    return nullptr;
}

}

namespace Uds {

NpUniversalDataSystemEventPropertyArray* FindPublicArray(const void* target) {
    if (target == nullptr) return nullptr;
    NotifyEventPropertyCheckpoint(EventPropertyCheckpoint::TraversalBegin);
    NpUniversalDataSystemEventPropertyArray* found = nullptr;
    PublicEventPropertyArrays().ForEach([&](auto* root) {
        if (found == nullptr) found = ArrayFindArray(root, target);
    });
    if (found == nullptr) {
        PublicEventPropertyObjects().ForEach([&](auto* root) {
            if (found == nullptr) found = ObjectFindArray(root, target);
        });
    }
    if (found == nullptr) {
        PublicEvents().ForEach([&](auto* root) {
            if (found == nullptr) found = ObjectFindArray(&root->properties, target);
        });
    }
    NotifyEventPropertyCheckpoint(EventPropertyCheckpoint::TraversalEnd);
    return found;
}

bool PublicArrayIsLive(const void* target) {
    return FindPublicArray(target) != nullptr;
}

}

extern "C" {

int APS5_VABI sceNpUniversalDataSystemCreateEventPropertyArray(NpUniversalDataSystemEventPropertyArray** new_array) {
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    if (new_array == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    if (!Uds::GuestWritablePreservingErrno(new_array, sizeof(*new_array))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    auto* created = Uds::PublicEventPropertyArrays().Adopt(std::make_unique<NpUniversalDataSystemEventPropertyArray>());
    Uds::RollbackGuard releaseCreated([created] { Uds::PublicEventPropertyArrays().Release(created); });
    if (!Uds::GuestCopyOutPreservingErrno(new_array, &created, sizeof(created))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    releaseCreated.Dismiss();
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemDestroyEventPropertyArray(NpUniversalDataSystemEventPropertyArray* array) {
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    Uds::PublicEventPropertyArrays().Release(array);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetString(
    NpUniversalDataSystemEventPropertyArray* array, const char* value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    if (value == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_VALUE;
    std::string copied;
    Uds::CopyGuestStringChecked(value, copied, __func__);
    target->Add(std::move(copied));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetInt32(
    NpUniversalDataSystemEventPropertyArray* array, int32_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetUInt32(
    NpUniversalDataSystemEventPropertyArray* array, uint32_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetInt64(
    NpUniversalDataSystemEventPropertyArray* array, int64_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetUInt64(
    NpUniversalDataSystemEventPropertyArray* array, uint64_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetFloat32(
    NpUniversalDataSystemEventPropertyArray* array, float value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetFloat64(
    NpUniversalDataSystemEventPropertyArray* array, double value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetBool(
    NpUniversalDataSystemEventPropertyArray* array, bool value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    target->Add(value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetBinary(
    NpUniversalDataSystemEventPropertyArray* array, const void* value, size_t value_size)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    if (value == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_VALUE;
    Uds::Binary copied;
    Uds::CopyGuestBinaryChecked(value, value_size, copied, __func__);
    target->Add(std::move(copied));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetObject(
    NpUniversalDataSystemEventPropertyArray* array,
    const NpUniversalDataSystemEventPropertyObject* value,
    NpUniversalDataSystemEventPropertyObject** value_ptr)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    const NpUniversalDataSystemEventPropertyObject* source = nullptr;
    if (value != nullptr) {
        source = Uds::FindPublicObject(value);
        if (source == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_OBJECT;
    }
    if (value_ptr != nullptr && !Uds::GuestWritablePreservingErrno(value_ptr, sizeof(*value_ptr))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    auto child = std::make_shared<NpUniversalDataSystemEventPropertyObject>(source != nullptr ? source->Clone() : NpUniversalDataSystemEventPropertyObject{});
    if (value_ptr != nullptr) {
        auto* pointer = child.get();
        if (!Uds::GuestCopyOutPreservingErrno(value_ptr, &pointer, sizeof(pointer))) {
            return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
        }
    }
    target->Add(std::move(child));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyArraySetArray(
    NpUniversalDataSystemEventPropertyArray* array,
    const NpUniversalDataSystemEventPropertyArray* value,
    NpUniversalDataSystemEventPropertyArray** value_ptr)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    auto* target = Uds::FindPublicArray(array);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    const NpUniversalDataSystemEventPropertyArray* source = nullptr;
    if (value != nullptr) {
        source = Uds::FindPublicArray(value);
        if (source == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_ARRAY;
    }
    if (value_ptr != nullptr && !Uds::GuestWritablePreservingErrno(value_ptr, sizeof(*value_ptr))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    auto child = std::make_shared<NpUniversalDataSystemEventPropertyArray>(source != nullptr ? source->Clone() : NpUniversalDataSystemEventPropertyArray{});
    if (value_ptr != nullptr) {
        auto* pointer = child.get();
        if (!Uds::GuestCopyOutPreservingErrno(value_ptr, &pointer, sizeof(pointer))) {
            return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
        }
    }
    target->Add(std::move(child));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

}

extern "C" void UdsSetEventPropertyCheckpointHook_nid_no_patch(Uds::EventPropertyCheckpointHook hook) {
    Uds::EventPropertyCheckpointSlot().store(hook, std::memory_order_release);
}
