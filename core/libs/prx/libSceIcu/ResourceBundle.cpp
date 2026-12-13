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

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject, bool isInitialized) {
    if (!bundle) return;
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    if (!copied) {
        if (isStackObject) throw std::invalid_argument("RegisterResourceBundleHandle: unreadable stack resource bundle");
        std::memcpy(&snapshot, bundle, sizeof(snapshot));
    }
    const auto* inlineBuf = reinterpret_cast<const char*>(bundle) + offsetof(UResourceBundle, fResBuf);
    BundleRegistryEntry entry{};
    entry.isStackObject = isStackObject;
    entry.initialized = isInitialized && snapshot.fData != nullptr;
    entry.magic1 = snapshot.fMagic1;
    entry.magic2 = snapshot.fMagic2;
    entry.data = snapshot.fData;
    entry.version = snapshot.fVersion;
    entry.resPath = snapshot.fResPath;
    entry.resPathIsHeap = snapshot.fResPath != nullptr && snapshot.fResPath != inlineBuf;
    const std::lock_guard lock(BundleRegistryMutex);
    BundleRegistry[bundle] = std::move(entry);
}

void RegisterResourceBundleHandleWithKey(
    UResourceBundle* bundle, bool isStackObject, std::string ownedKey, std::size_t keyOffset) {
    if (!bundle) return;
    auto keyStorage = std::make_shared<std::string>(std::move(ownedKey));
    const char* keyPtr = keyStorage->c_str() + keyOffset;
    if (isStackObject) {
        const int savedErrno = errno;
        const bool wrote = GuestCopyOut_nid_no_patch(
            reinterpret_cast<std::uint8_t*>(bundle) + offsetof(UResourceBundle, fKey), &keyPtr, sizeof(keyPtr));
        errno = savedErrno;
        if (!wrote) throw std::invalid_argument("RegisterResourceBundleHandleWithKey: unwritable resource bundle");
    } else {
        bundle->fKey = keyPtr;
    }
    RegisterResourceBundleHandle(bundle, isStackObject, true);
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    if (it != BundleRegistry.end()) {
        it->second.ownedKey = std::move(keyStorage);
    }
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
    if (it != BundleRegistry.end() && !it->second.closing) {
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
        snapshot.fData = nullptr;
        snapshot.fVersion = nullptr;
        snapshot.fResPath = nullptr;
        snapshot.fResPathLen = 0;
        const int writeErrno = errno;
        GuestCopyOut_nid_no_patch(resB, &snapshot, sizeof(snapshot));
        errno = writeErrno;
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
