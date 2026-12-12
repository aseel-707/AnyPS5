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
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace {

constexpr auto& IcuUresClose = ures_close;

struct BundleRegistryEntry {
    bool isStackObject = false;
    bool closing = false;
    std::uint32_t magic1 = 0;
    std::uint32_t magic2 = 0;
    UResourceDataEntry* data = nullptr;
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

void RegisterResourceBundleHandle(UResourceBundle* bundle, bool isStackObject) {
    if (!bundle) return;
    UResourceBundle snapshot{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&snapshot, bundle, sizeof(snapshot));
    errno = savedErrno;
    BundleRegistryEntry entry{};
    entry.isStackObject = isStackObject;
    if (copied) {
        entry.magic1 = snapshot.fMagic1;
        entry.magic2 = snapshot.fMagic2;
        entry.data = snapshot.fData;
    }
    const std::lock_guard lock(BundleRegistryMutex);
    BundleRegistry[bundle] = entry;
}

bool IsRegisteredResourceBundleHandle(const UResourceBundle* bundle) {
    if (!bundle) return false;
    const std::lock_guard lock(BundleRegistryMutex);
    const auto it = BundleRegistry.find(bundle);
    return it != BundleRegistry.end() && !it->second.closing;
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
        UResourceBundle snapshot{};
        const int copyErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&snapshot, resB, sizeof(snapshot));
        errno = copyErrno;
        if (!copied) throw std::invalid_argument(std::string(__func__) + ": unreadable resource bundle");
        if (snapshot.fData != entry.data || snapshot.fMagic1 != entry.magic1 || snapshot.fMagic2 != entry.magic2) {
            throw std::runtime_error(std::string(__func__) + ": corrupted resource bundle handle");
        }
        const GuestArena::HostWrite bundleWrite(resB, sizeof(UResourceBundle));
        IcuUresClose(resB);
    } else {
        IcuUresClose(resB);
    }
    rollbackGuard.committed = true;
    const std::lock_guard lock(BundleRegistryMutex);
    BundleRegistry.erase(resB);
}

void APS5_VABI ures_initStackObject_nid_postfix(UResourceBundle* resB) {
    const std::array<std::byte, Icu68ResourceBundleSize> cleared{};
    const int savedErrno = errno;
    const bool written = GuestWritable_nid_no_patch(resB, cleared.size()) && GuestCopyOut_nid_no_patch(resB, cleared.data(), cleared.size());
    errno = savedErrno;
    if (!written) throw std::invalid_argument(std::string(__func__) + ": unwritable resource bundle");
    Icu::RegisterResourceBundleHandle(resB, true);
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
        Icu::IsRegisteredResourceBundleHandle(resB) ? offsetof(UResourceBundle, fRes) : Icu68ResourceOffset;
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
