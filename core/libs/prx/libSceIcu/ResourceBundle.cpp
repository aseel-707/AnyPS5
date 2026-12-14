// © 2016 and later: Unicode, Inc. and others.
// License & terms of use: http://www.unicode.org/copyright.html
/*
******************************************************************************
* Copyright (C) 1997-2016, International Business Machines Corporation and
* others. All Rights Reserved.
******************************************************************************
*/
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uresbund.cpp

#include "prx/libSceIcu/ResourceBundleRegistry.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "unicode/ures.h"
#include "uresimp.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace {

constexpr auto& IcuUresClose = ures_close;
constexpr auto& IcuUresInitStackObject = ures_initStackObject;

struct BundleRegistryEntry {
    bool isStackObject = false;
    bool initialized = false;
    bool closing = false;
    bool resPathIsHeap = false;
    std::uint32_t magic1 = 0;
    std::uint32_t magic2 = 0;
    UResourceDataEntry* data = nullptr;
    char* version = nullptr;
    char* resPath = nullptr;
    std::shared_ptr<std::string> ownedKey;
};

std::mutex BundleRegistryMutex;
std::unordered_map<const UResourceBundle*, BundleRegistryEntry> BundleRegistry;

constexpr std::size_t Icu68ResourceBundleSize = 200;
constexpr std::size_t Icu68ResourceDataEntryOffset = 8;
constexpr std::size_t Icu68ResourceOffset = 172;
constexpr std::uint32_t IntegerType = 7;
constexpr std::uint32_t TypeShift = 28;
constexpr std::uint32_t ValueMask = 0x0fffffff;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t ResourceTypeMismatch = 17;

bool CopyIn(void* destination, const void* source, std::size_t bytes, int savedErrno, const char* caller) {
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!copied) NotImplemented_nid_no_patch(caller);
    return copied;
}

void CopyOut(void* destination, const void* source, std::size_t bytes, int savedErrno, const char* caller) {
    const bool copied = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!copied) NotImplemented_nid_no_patch(caller);
}

}

#undef ures_close

#include "prx/libSceIcu/RecoveredSignatures.hpp"

namespace Icu {

static bool IsExistingHeapBundle(const UResourceBundle* bundle) {
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.isStackObject;
}

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized) {
    if (!bundle) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(bundle);
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) {
        if (effectiveIsStack) throw std::invalid_argument("RegisterResourceBundleHandle: unreadable stack resource bundle");
        std::memcpy(&snapshot, bundle, sizeof(snapshot));
    }
    const auto* inlineBuf = reinterpret_cast<const char*>(bundle) + offsetof(UResourceBundle, fResBuf);
    BundleRegistryEntry entry{};
    entry.isStackObject = effectiveIsStack;
    entry.initialized = isInitialized && snapshot.fData != nullptr;
    entry.magic1 = snapshot.fMagic1;
    entry.magic2 = snapshot.fMagic2;
    entry.data = snapshot.fData;
    entry.version = snapshot.fVersion;
    entry.resPath = snapshot.fResPath;
    entry.resPathIsHeap = snapshot.fResPath != nullptr && snapshot.fResPath != inlineBuf;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto existing = BundleRegistry.find(bundle);
    if (existing != BundleRegistry.end() && !existing->second.isStackObject) {
        entry.isStackObject = false;
    }
    BundleRegistry[bundle] = std::move(entry);
}

void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset) {
    if (!bundle) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(bundle);
    auto keyStorage = std::make_shared<std::string>(std::move(ownedKey));
    const char* keyPtr = keyStorage->c_str() + keyOffset;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(
            reinterpret_cast<std::uint8_t*>(bundle) + offsetof(UResourceBundle, fKey), &keyPtr, sizeof(keyPtr));
        errno = savedErrno;
        if (!wrote) throw std::invalid_argument("RegisterResourceBundleHandleWithKey: unwritable resource bundle");
    } else {
        bundle->fKey = keyPtr;
    }
    RegisterResourceBundleHandle(bundle, effectiveIsStack, true);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    if (it != BundleRegistry.end()) {
        it->second.ownedKey = std::move(keyStorage);
    }
}

SourceBundleState CaptureSourceBundleState(const UResourceBundle* source) {
    SourceBundleState state{};
    if (!source) return state;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(source);
        if (it != BundleRegistry.end() && !it->second.closing) {
            state.version = it->second.version;
            state.ownedKey = it->second.ownedKey;
        }
    }
    if (!state.version) {
        UResourceBundle snapshot{};
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, source, sizeof(snapshot));
        errno = savedErrno;
        if (copied) {
            state.version = snapshot.fVersion;
        }
    }
    return state;
}

void DetachSharedResourceBundleVersion(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const char* sourceVersion) {
    if (!result || result == source || !sourceVersion) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(result);
    char* resultVersion = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(
            &resultVersion,
            reinterpret_cast<const std::uint8_t*>(result) + offsetof(UResourceBundle, fVersion),
            sizeof(resultVersion));
        errno = savedErrno;
        if (!copied) return;
    } else {
        resultVersion = result->fVersion;
    }
    if (resultVersion != sourceVersion) return;
    char* nullVersion = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(
            reinterpret_cast<std::uint8_t*>(result) + offsetof(UResourceBundle, fVersion),
            &nullVersion,
            sizeof(nullVersion));
        errno = savedErrno;
        if (!wrote) throw std::invalid_argument("DetachSharedResourceBundleVersion: unwritable resource bundle");
    } else {
        result->fVersion = nullptr;
    }
}

void FinalizeDerivedResourceBundle(
    UResourceBundle* result, bool isStackObject, const UResourceBundle* source, const SourceBundleState& sourceState) {
    if (!result) return;
    DetachSharedResourceBundleVersion(result, isStackObject, source, sourceState.version);
    RegisterResourceBundleHandle(result, isStackObject, true);
    if (!sourceState.ownedKey) return;
    const bool effectiveIsStack = isStackObject && !IsExistingHeapBundle(result);
    const char* resultKey = nullptr;
    if (effectiveIsStack) {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(
            &resultKey,
            reinterpret_cast<const std::uint8_t*>(result) + offsetof(UResourceBundle, fKey),
            sizeof(resultKey));
        errno = savedErrno;
        if (!copied) return;
    } else {
        resultKey = result->fKey;
    }
    if (!resultKey) return;
    const auto keyAddr = reinterpret_cast<std::uintptr_t>(resultKey);
    const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceState.ownedKey->data());
    const auto ownedEnd = ownedStart + sourceState.ownedKey->size();
    if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(result);
        if (it != BundleRegistry.end()) {
            it->second.ownedKey = sourceState.ownedKey;
        }
    }
}

void RefreshFailedFillInBundle(
    UResourceBundle* fillIn, const UResourceBundle* source, const SourceBundleState& sourceState) {
    if (!fillIn) return;
    bool registered = false;
    bool isStackObject = false;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(fillIn);
        if (it == BundleRegistry.end() || it->second.closing) return;
        registered = true;
        isStackObject = it->second.isStackObject;
    }
    if (!registered) return;
    DetachSharedResourceBundleVersion(fillIn, isStackObject, source, sourceState.version);
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, fillIn, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) return;
    const auto* inlineBuf = reinterpret_cast<const char*>(fillIn) + offsetof(UResourceBundle, fResBuf);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(fillIn);
    if (it == BundleRegistry.end() || it->second.closing) return;
    if (snapshot.fData != it->second.data ||
        snapshot.fMagic1 != it->second.magic1 ||
        snapshot.fMagic2 != it->second.magic2 ||
        snapshot.fVersion != it->second.version ||
        snapshot.fResPath != it->second.resPath) {
        it->second.initialized = snapshot.fData != nullptr;
        it->second.magic1 = snapshot.fMagic1;
        it->second.magic2 = snapshot.fMagic2;
        it->second.data = snapshot.fData;
        it->second.version = snapshot.fVersion;
        it->second.resPath = snapshot.fResPath;
        it->second.resPathIsHeap = snapshot.fResPath != nullptr && snapshot.fResPath != inlineBuf;
        if (sourceState.ownedKey && snapshot.fKey) {
            const auto keyAddr = reinterpret_cast<std::uintptr_t>(snapshot.fKey);
            const auto ownedStart = reinterpret_cast<std::uintptr_t>(sourceState.ownedKey->data());
            const auto ownedEnd = ownedStart + sourceState.ownedKey->size();
            if (keyAddr >= ownedStart && keyAddr <= ownedEnd) {
                it->second.ownedKey = sourceState.ownedKey;
            }
        }
    }
}

bool ValidateResourceBundleVersionBeforeGet(const UResourceBundle* bundle, const char* caller) {
    if (!bundle) return false;
    char* registeredVersion = nullptr;
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(bundle);
        if (it == BundleRegistry.end()) return false;
        if (it->second.closing) {
            throw std::runtime_error(std::string(caller) + ": unknown resource bundle handle");
        }
        registeredVersion = it->second.version;
    }
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) {
        throw std::invalid_argument(std::string(caller) + ": unreadable resource bundle");
    }
    if (snapshot.fVersion != registeredVersion) {
        throw std::runtime_error(std::string(caller) + ": corrupted resource bundle handle");
    }
    return registeredVersion == nullptr;
}

void RefreshResourceBundleVersion(const UResourceBundle* bundle) {
    if (!bundle) return;
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) return;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    if (it != BundleRegistry.end() && !it->second.closing && it->second.version == nullptr) {
        it->second.version = snapshot.fVersion;
    }
}

bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle) {
    if (!bundle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.closing;
}

bool IsInitializedResourceBundleHandle(const UResourceBundle* bundle) {
    if (!bundle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.closing && it->second.initialized;
}

void CloseNativeResourceBundle(UResourceBundle* bundle) {
    if (bundle) IcuUresClose(bundle);
}

}

extern "C" {

void APS5_VABI ures_close(UResourceBundle* resB) {
    if (!resB) {
        return;
    }
    BundleRegistryEntry entry{};
    {
        const std::lock_guard lock(BundleRegistryMutex);
        const auto it = BundleRegistry.find(resB);
        if (it == BundleRegistry.end() || it->second.closing) {
            throw std::runtime_error(std::string(__func__) + ": unknown resource bundle handle");
        }
        it->second.closing = true;
        entry = it->second;
    }
    struct CloseRollbackGuard {
        const UResourceBundle* handle;
        bool committed = false;
        ~CloseRollbackGuard() {
            if (committed) return;
            const std::lock_guard lock(BundleRegistryMutex);
            const auto it = BundleRegistry.find(handle);
            if (it != BundleRegistry.end()) {
                it->second.closing = false;
            }
        }
    } rollbackGuard{resB};
    if (entry.isStackObject) {
        const int savedErrno = errno;
        const bool accessible =
            GuestReadable_nid_no_patch(resB, sizeof(UResourceBundle)) &&
            GuestWritable_nid_no_patch(resB, sizeof(UResourceBundle));
        errno = savedErrno;
        if (!accessible) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        const GuestArena::HostWrite bundleWrite(resB, sizeof(UResourceBundle));
        if (!bundleWrite.Open()) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        UResourceBundle snapshot{};
        const int copyErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, resB, sizeof(snapshot));
        errno = copyErrno;
        if (!copied) throw std::invalid_argument(std::string(__func__) + ": unreadable resource bundle");
        if (snapshot.fData != entry.data ||
            snapshot.fMagic1 != entry.magic1 ||
            snapshot.fMagic2 != entry.magic2 ||
            snapshot.fVersion != entry.version ||
            snapshot.fResPath != entry.resPath) {
            throw std::runtime_error(std::string(__func__) + ": corrupted resource bundle handle");
        }
        snapshot.fData = nullptr;
        snapshot.fVersion = nullptr;
        snapshot.fResPath = nullptr;
        snapshot.fResPathLen = 0;
        const int writeErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(resB, &snapshot, sizeof(snapshot));
        errno = writeErrno;
        if (!wrote) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
        {
            const std::lock_guard lock(BundleRegistryMutex);
            BundleRegistry.erase(resB);
            rollbackGuard.committed = true;
        }
        UResourceBundle hostBundle{};
        IcuUresInitStackObject(&hostBundle);
        hostBundle.fData = entry.data;
        hostBundle.fVersion = entry.version;
        hostBundle.fResPath = entry.resPathIsHeap ? entry.resPath : nullptr;
        IcuUresClose(&hostBundle);
    } else {
        {
            const std::lock_guard lock(BundleRegistryMutex);
            BundleRegistry.erase(resB);
            rollbackGuard.committed = true;
        }
        IcuUresClose(resB);
    }
}

void APS5_VABI ures_initStackObject_nid_postfix(UResourceBundle* resB) {
    const std::array<std::byte, Icu68ResourceBundleSize> cleared{};
    const int savedErrno = errno;
    const bool written = GuestWritable_nid_no_patch(resB, cleared.size()) && GuestCopyOut_nid_no_patch(resB, cleared.data(), cleared.size());
    errno = savedErrno;
    if (!written) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
    Icu::RegisterResourceBundleHandle(resB, true, false);
}

const char* APS5_VABI ures_getLocaleInternal_nid_postfix(const UResourceBundle* bundle, std::int32_t* status) {
    if (!status) return nullptr;
    const int savedErrno = errno;
    std::int32_t currentStatus;
    CopyIn(&currentStatus, status, sizeof(currentStatus), savedErrno, __func__);
    if (currentStatus > 0) return nullptr;
    if (!bundle) {
        currentStatus = IllegalArgument;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return nullptr;
    }

    const auto address = reinterpret_cast<std::uintptr_t>(bundle);
    if (address > UINTPTR_MAX - Icu68ResourceDataEntryOffset) NotImplemented_nid_no_patch(__func__);
    const void* entry;
    CopyIn(&entry, reinterpret_cast<const void*>(address + Icu68ResourceDataEntryOffset), sizeof(entry), savedErrno,
           __func__);
    const char* name;
    CopyIn(&name, entry, sizeof(name), savedErrno, __func__);
    return name;
}

const char* APS5_VABI ures_getLocale_nid_postfix(const UResourceBundle* bundle, std::int32_t* status) {
    return ures_getLocaleInternal_nid_postfix(bundle, status);
}

std::uint32_t APS5_VABI ures_getUInt_nid_postfix(const UResourceBundle* resB, std::int32_t* status) {
    constexpr std::uint32_t failure = UINT32_MAX;
    if (!status) return failure;

    const int savedErrno = errno;
    std::int32_t currentStatus;
    CopyIn(&currentStatus, status, sizeof(currentStatus), savedErrno, __func__);
    if (currentStatus > 0) return failure;
    if (!resB) {
        currentStatus = IllegalArgument;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return failure;
    }

    std::uint32_t resource;
    const std::size_t resourceOffset =
        Icu::IsInitializedResourceBundleHandle(resB) ? offsetof(UResourceBundle, fRes) : Icu68ResourceOffset;
    const auto* resourceAddress = reinterpret_cast<const std::uint8_t*>(resB) + resourceOffset;
    CopyIn(&resource, resourceAddress, sizeof(resource), savedErrno, __func__);
    if ((resource >> TypeShift) != IntegerType) {
        currentStatus = ResourceTypeMismatch;
        CopyOut(status, &currentStatus, sizeof(currentStatus), savedErrno, __func__);
        return failure;
    }
    return resource & ValueMask;
}

}
