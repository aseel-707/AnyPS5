// © 2016 and later: Unicode, Inc. and others.
// License & terms of use: http://www.unicode.org/copyright.html
/*
******************************************************************************
* Copyright (C) 1997-2016, International Business Machines Corporation and
* others. All Rights Reserved.
******************************************************************************
*/
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uresbund.cpp
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uresdata.cpp

#include "prx/libSceIcu/ResourceBundleRegistry.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ures.h"
#include "uresimp.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace {

constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t ResourceTypeMismatch = 17;
constexpr std::uint32_t TypeShift = 28;
constexpr std::uint32_t SignBit = 0x08000000u;
constexpr std::uint32_t SignExtension = 0xf0000000u;
constexpr std::uint32_t MagnitudeMask = 0x07ffffffu;
constexpr std::int32_t IntegerType = 7;
constexpr std::int32_t PublicTypes[16] = { 0, 1, 2, 3, 2, 2, 0, 7, 8, 8, -1, -1, -1, -1, 14, -1 };

void ReadGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

void WriteGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool writable = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

void RequireWritable(void* address, std::size_t bytes, const char* caller) {
    if (!address) return;
    const int savedErrno = errno;
    const bool writable = GuestWritable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest output");
}

template <typename TValue>
TValue ReadField(const void* base, std::size_t offset, const char* caller) {
    TValue value{};
    const auto* address = static_cast<const std::uint8_t*>(base) + offset;
    ReadGuest(&value, address, sizeof(value), caller);
    return value;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    std::int32_t value = 0;
    ReadGuest(&value, status, sizeof(value), caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t value, const char* caller) {
    WriteGuest(status, &value, sizeof(value), caller);
}

const char* EntryName(const UResourceBundle* bundle, std::size_t entryOffset, const char* caller) {
    const void* entry = ReadField<const void*>(bundle, entryOffset, caller);
    if (!entry) throw std::invalid_argument(std::string(caller) + ": null resource data entry");
    return ReadField<const char*>(entry, offsetof(UResourceDataEntry, fName), caller);
}

} // namespace

extern "C" {

std::int32_t APS5_VABI ures_getType_nid_postfix(const UResourceBundle* resB) {
    if (!resB) return -1;
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        return PublicTypes[lease.HostBundle()->fRes >> TypeShift];
    }
    const std::uint32_t resource = ReadField<std::uint32_t>(resB, offsetof(UResourceBundle, fRes), __func__);
    return PublicTypes[resource >> TypeShift];
}

std::int32_t APS5_VABI ures_getSize_nid_postfix(const UResourceBundle* resB) {
    if (!resB) return 0;
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        return lease.HostBundle()->fSize;
    }
    return ReadField<std::int32_t>(resB, offsetof(UResourceBundle, fSize), __func__);
}

const char* APS5_VABI ures_getKey_nid_postfix(const UResourceBundle* resB) {
    if (!resB) return nullptr;
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        return lease.HostBundle()->fKey;
    }
    return ReadField<const char*>(resB, offsetof(UResourceBundle, fKey), __func__);
}

std::int32_t APS5_VABI ures_getInt_nid_postfix(const UResourceBundle* resB, std::int32_t* status) {
    constexpr std::int32_t failure = static_cast<std::int32_t>(0xffffffffu);
    if (!status) return failure;
    const std::int32_t currentStatus = ReadStatus(status, __func__);
    if (currentStatus > 0) return failure;
    if (!resB) {
        WriteStatus(status, IllegalArgument, __func__);
        return failure;
    }
    std::uint32_t resource = 0;
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        resource = lease.HostBundle()->fRes;
    } else {
        resource = ReadField<std::uint32_t>(resB, offsetof(UResourceBundle, fRes), __func__);
    }
    if (static_cast<std::int32_t>(resource >> TypeShift) != IntegerType) {
        WriteStatus(status, ResourceTypeMismatch, __func__);
        return failure;
    }
    const std::uint32_t value = (resource & SignBit) ? (resource | SignExtension) : (resource & MagnitudeMask);
    return static_cast<std::int32_t>(value);
}

const char* APS5_VABI ures_getLocaleByType_nid_postfix(
    const UResourceBundle* resB, std::int32_t type, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t currentStatus = ReadStatus(status, __func__);
    if (currentStatus > 0) return nullptr;
    if (!resB) {
        WriteStatus(status, IllegalArgument, __func__);
        return nullptr;
    }
    Icu::HostBundleReadLease lease;
    bool isInitialized = false;
    if (lease.TryAcquire(resB, isInitialized, __func__)) {
        const UResourceBundle* host = lease.HostBundle();
        const UResourceDataEntry* entry = nullptr;
        if (type == 0) {
            entry = host->fData;
        } else if (type == 1) {
            entry = host->fValidLocaleDataEntry;
        } else {
            WriteStatus(status, IllegalArgument, __func__);
            return nullptr;
        }
        if (!entry) throw std::invalid_argument(std::string(__func__) + ": null resource data entry");
        return entry->fName;
    }
    if (type == 0) return EntryName(resB, offsetof(UResourceBundle, fData), __func__);
    if (type == 1) return EntryName(resB, offsetof(UResourceBundle, fValidLocaleDataEntry), __func__);
    WriteStatus(status, IllegalArgument, __func__);
    return nullptr;
}

const char16_t* APS5_VABI ures_getString_nid_postfix(
    const UResourceBundle* resB, std::int32_t* length, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    RequireWritable(length, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleReadLease lease(resB, __func__);
    std::int32_t localLen = 0;
    if (length) ReadGuest(&localLen, length, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        ures_getString(lease.HostBundle(), length ? &localLen : nullptr, &localStatus));
    if (length) WriteGuest(length, &localLen, sizeof(localLen), __func__);
    WriteStatus(status, static_cast<std::int32_t>(localStatus), __func__);
    return result;
}

const char16_t* APS5_VABI ures_getStringByIndex_nid_postfix(const UResourceBundle* resB, std::int32_t index,
    std::int32_t* length, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    RequireWritable(length, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleReadLease lease(resB, __func__);
    std::int32_t localLen = 0;
    if (length) ReadGuest(&localLen, length, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        ures_getStringByIndex(lease.HostBundle(), index, length ? &localLen : nullptr, &localStatus));
    if (length) WriteGuest(length, &localLen, sizeof(localLen), __func__);
    WriteStatus(status, static_cast<std::int32_t>(localStatus), __func__);
    return result;
}

const std::uint8_t* APS5_VABI ures_getBinary_nid_postfix(
    const UResourceBundle* resB, std::int32_t* length, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    RequireWritable(length, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleReadLease lease(resB, __func__);
    std::int32_t localLen = 0;
    if (length) ReadGuest(&localLen, length, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const std::uint8_t* result = ures_getBinary(lease.HostBundle(), length ? &localLen : nullptr, &localStatus);
    if (length) WriteGuest(length, &localLen, sizeof(localLen), __func__);
    WriteStatus(status, static_cast<std::int32_t>(localStatus), __func__);
    return result;
}

const std::int32_t* APS5_VABI ures_getIntVector_nid_postfix(
    const UResourceBundle* resB, std::int32_t* length, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    RequireWritable(length, sizeof(std::int32_t), __func__);
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleReadLease lease(resB, __func__);
    std::int32_t localLen = 0;
    if (length) ReadGuest(&localLen, length, sizeof(localLen), __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const std::int32_t* result = ures_getIntVector(lease.HostBundle(), length ? &localLen : nullptr, &localStatus);
    if (length) WriteGuest(length, &localLen, sizeof(localLen), __func__);
    WriteStatus(status, static_cast<std::int32_t>(localStatus), __func__);
    return result;
}

UResourceBundle* APS5_VABI ures_getByIndex_nid_postfix(const UResourceBundle* resB, std::int32_t index,
    UResourceBundle* fillIn, std::int32_t* status) {
    if (!status) return fillIn;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return fillIn;
    RequireWritable(status, sizeof(std::int32_t), __func__);
    Icu::HostBundleCall call(resB, fillIn, false, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    UResourceBundle* result = ures_getByIndex(call.SourceArg(), index, call.Target(), &localStatus);
    const bool returnedFillIn = call.MatchesTarget(result);
    struct OwnedGuard {
        UResourceBundle* bundle;
        ~OwnedGuard() {
            if (bundle) Icu::CloseNativeResourceBundle(bundle);
        }
    } guard{result && !returnedFillIn ? result : nullptr};
    if (returnedFillIn && U_SUCCESS(localStatus)) {
        call.CommitFillInSuccess();
    } else if (fillIn && !U_SUCCESS(localStatus)) {
        call.CommitFillInFailure();
    }
    WriteStatus(status, static_cast<std::int32_t>(localStatus), __func__);
    if (result && U_SUCCESS(localStatus)) {
        if (!returnedFillIn) {
            UResourceBundle* owned = guard.bundle;
            guard.bundle = nullptr;
            return call.WrapNewResult(owned);
        }
        return fillIn;
    }
    return returnedFillIn ? fillIn : nullptr;
}

const char* APS5_VABI ures_getVersionNumberInternal_nid_postfix(const UResourceBundle* resB) {
    if (!resB) return nullptr;
    Icu::HostBundleWriteLease lease(const_cast<UResourceBundle*>(resB), __func__);
    return ures_getVersionNumberInternal(lease.HostBundle());
}

}
