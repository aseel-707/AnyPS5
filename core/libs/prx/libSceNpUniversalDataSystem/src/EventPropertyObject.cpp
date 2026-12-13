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

Owned<NpUniversalDataSystemEventPropertyArray>& PublicEventPropertyArrays();

Owned<NpUniversalDataSystemEventPropertyObject>& PublicEventPropertyObjects() {
    static Owned<NpUniversalDataSystemEventPropertyObject> registry;
    return registry;
}

bool PublicArrayIsLive(const void* target);

Owned<NpUniversalDataSystemEvent>& PublicEvents();

}

namespace {

NpUniversalDataSystemEventPropertyObject* ValueFindObject(Uds::Value& value, const void* target);

NpUniversalDataSystemEventPropertyObject* ObjectFindObject(NpUniversalDataSystemEventPropertyObject* object, const void* target) {
    if (object == target) return object;
    for (auto& [key, value] : object->properties) {
        if (auto* found = ValueFindObject(value, target)) return found;
    }
    return nullptr;
}

NpUniversalDataSystemEventPropertyObject* ArrayFindObject(NpUniversalDataSystemEventPropertyArray* array, const void* target) {
    for (auto& value : array->values) {
        if (auto* found = ValueFindObject(value, target)) return found;
    }
    return nullptr;
}

NpUniversalDataSystemEventPropertyObject* ValueFindObject(Uds::Value& value, const void* target) {
    if (auto* object = std::get_if<std::shared_ptr<NpUniversalDataSystemEventPropertyObject>>(&value)) {
        return ObjectFindObject(object->get(), target);
    }
    if (auto* array = std::get_if<std::shared_ptr<NpUniversalDataSystemEventPropertyArray>>(&value)) {
        return ArrayFindObject(array->get(), target);
    }
    return nullptr;
}

}

namespace Uds {

NpUniversalDataSystemEventPropertyObject* FindPublicObject(const void* target) {
    if (target == nullptr) return nullptr;
    NotifyEventPropertyCheckpoint(EventPropertyCheckpoint::TraversalBegin);
    NpUniversalDataSystemEventPropertyObject* found = nullptr;
    PublicEventPropertyObjects().ForEach([&](auto* root) {
        if (found == nullptr) found = ObjectFindObject(root, target);
    });
    if (found == nullptr) {
        PublicEventPropertyArrays().ForEach([&](auto* root) {
            if (found == nullptr) found = ArrayFindObject(root, target);
        });
    }
    if (found == nullptr) {
        PublicEvents().ForEach([&](auto* root) {
            if (found == nullptr) found = ObjectFindObject(&root->properties, target);
        });
    }
    NotifyEventPropertyCheckpoint(EventPropertyCheckpoint::TraversalEnd);
    return found;
}

bool PublicObjectIsLive(const void* target) {
    return FindPublicObject(target) != nullptr;
}

}

namespace {

int resolveTargetAndKey(
    NpUniversalDataSystemEventPropertyObject* object,
    const char* key,
    NpUniversalDataSystemEventPropertyObject*& target,
    std::string& copiedKey,
    const char* funcName)
{
    target = Uds::FindPublicObject(object);
    if (target == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_OBJECT;
    if (key == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_KEY;
    Uds::CopyGuestStringChecked(key, copiedKey, funcName);
    if (copiedKey.empty()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_KEY;
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

}

extern "C" {

int APS5_VABI sceNpUniversalDataSystemCreateEventPropertyObject(NpUniversalDataSystemEventPropertyObject** new_object) {
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    if (new_object == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    if (!Uds::GuestWritablePreservingErrno(new_object, sizeof(*new_object))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    auto* created = Uds::PublicEventPropertyObjects().Adopt(std::make_unique<NpUniversalDataSystemEventPropertyObject>());
    Uds::RollbackGuard releaseCreated([created] { Uds::PublicEventPropertyObjects().Release(created); });
    if (!Uds::GuestCopyOutPreservingErrno(new_object, &created, sizeof(created))) {
        return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_INVALID_ARGUMENT;
    }
    releaseCreated.Dismiss();
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemDestroyEventPropertyObject(NpUniversalDataSystemEventPropertyObject* object) {
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    Uds::PublicEventPropertyObjects().Release(object);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetString(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, const char* value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    if (value == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_VALUE;
    std::string copiedValue;
    Uds::CopyGuestStringChecked(value, copiedValue, __func__);
    target->Set(copiedKey, std::move(copiedValue));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetInt32(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, int32_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetUInt32(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, uint32_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetInt64(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, int64_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetUInt64(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, uint64_t value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetFloat32(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, float value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetFloat64(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, double value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetBool(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, bool value)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    target->Set(copiedKey, value);
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetBinary(
    NpUniversalDataSystemEventPropertyObject* object, const char* key, const void* value, size_t value_size)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
    if (value == nullptr) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NULL_VALUE;
    Uds::Binary copied;
    Uds::CopyGuestBinaryChecked(value, value_size, copied, __func__);
    target->Set(copiedKey, std::move(copied));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetObject(
    NpUniversalDataSystemEventPropertyObject* object,
    const char* key,
    const NpUniversalDataSystemEventPropertyObject* value,
    NpUniversalDataSystemEventPropertyObject** value_ptr)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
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
    target->Set(copiedKey, std::move(child));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

int APS5_VABI sceNpUniversalDataSystemEventPropertyObjectSetArray(
    NpUniversalDataSystemEventPropertyObject* object,
    const char* key,
    const NpUniversalDataSystemEventPropertyArray* value,
    NpUniversalDataSystemEventPropertyArray** value_ptr)
{
    if (!Uds::SystemInitialized()) return SCE_NP_UNIVERSAL_DATA_SYSTEM_ERROR_NOT_INITIALIZED;
    std::lock_guard<Uds::EventPropertyMutex> propertyLock(Uds::PublicEventPropertyMutex());
    NpUniversalDataSystemEventPropertyObject* target = nullptr;
    std::string copiedKey;
    if (const int error = resolveTargetAndKey(object, key, target, copiedKey, __func__); error != SCE_NP_UNIVERSAL_DATA_SYSTEM_OK) return error;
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
    target->Set(copiedKey, std::move(child));
    return SCE_NP_UNIVERSAL_DATA_SYSTEM_OK;
}

}
