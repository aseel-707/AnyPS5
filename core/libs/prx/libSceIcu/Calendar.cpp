#include "prx/libSceIcu/CalendarBackend.hpp"
#include "prx/libSceIcu/CalendarInternal.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr std::int32_t AttributeCount = 5;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t BufferOverflowError = 15;
constexpr std::int32_t StringNotTerminatedWarning = -124;
constexpr std::int32_t StackBufferCapacity = 256;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

struct CalendarSlot {
    void* handle;
    std::mutex ownMutex;
    std::mutex* mutex;
    std::shared_ptr<void> borrowedOwner;
    bool borrowed;

    explicit CalendarSlot(void* cal) : handle(cal), mutex(&ownMutex), borrowed(false) {}

    CalendarSlot(const void* cal, std::shared_ptr<void> owner, std::mutex* ownerMutex)
        : handle(const_cast<void*>(cal)), mutex(ownerMutex), borrowedOwner(std::move(owner)), borrowed(true) {}

    ~CalendarSlot() {
        if (!borrowed && handle) Icu::CalendarBackend::Close(handle);
    }
};

std::mutex g_calendarsMutex;
std::unordered_map<const void*, std::shared_ptr<CalendarSlot>> g_openCalendars;

std::shared_ptr<CalendarSlot> AcquireCalendar(const void* cal) {
    if (!cal) return nullptr;
    std::lock_guard lock(g_calendarsMutex);
    const auto it = g_openCalendars.find(cal);
    return it == g_openCalendars.end() ? nullptr : it->second;
}

std::shared_ptr<CalendarSlot> UnregisterOwnedCalendar(const void* cal) {
    if (!cal) return nullptr;
    std::lock_guard lock(g_calendarsMutex);
    const auto it = g_openCalendars.find(cal);
    if (it == g_openCalendars.end() || it->second->borrowed) return nullptr;
    auto slot = std::move(it->second);
    g_openCalendars.erase(it);
    return slot;
}

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, bytes);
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

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    for (;;) {
        char chunk[0x1000];
        const auto address = reinterpret_cast<std::uintptr_t>(source) + text.size();
        const std::size_t count = sizeof(chunk) - (address % sizeof(chunk));
        if (!CopyIn(chunk, reinterpret_cast<const char*>(address), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t copied = 0;
        char16_t chunk[0x800];
        while (remaining > 0) {
            const std::size_t units = std::min(remaining, sizeof(chunk) / sizeof(chunk[0]));
            if (!CopyIn(chunk, source + copied, units * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
            text.append(chunk, units);
            copied += units;
            remaining -= units;
        }
        return text;
    }
    for (;;) {
        char16_t unit = 0;
        if (!CopyIn(&unit, source + text.size(), sizeof(unit))) GuestFault_nid_no_patch(caller);
        if (unit == 0) return text;
        text.push_back(unit);
    }
}

void CopyFormattedOutput(char16_t* destination, std::int32_t capacity, const char16_t* hostBuffer,
                         std::int32_t length, std::int32_t outgoingStatus, const char* caller) {
    if (!destination || capacity <= 0) return;
    if (outgoingStatus > 0) return;
    std::int32_t toCopy = 0;
    if (outgoingStatus == StringNotTerminatedWarning || length >= capacity) {
        toCopy = capacity;
    } else if (length >= 0) {
        toCopy = length + 1;
    }
    if (toCopy > 0 && !CopyOut(destination, hostBuffer, static_cast<std::size_t>(toCopy) * sizeof(char16_t))) {
        GuestFault_nid_no_patch(caller);
    }
}

template<typename Fn>
std::int32_t RunFormattedQuery(char16_t* destination, std::int32_t capacity, std::int32_t incoming,
                               std::int32_t& outgoing, const char* caller, Fn&& fn) {
    if (capacity == 0) {
        outgoing = incoming;
        return fn(nullptr, 0, &outgoing);
    }
    char16_t stackBuffer[StackBufferCapacity]{};
    const std::int32_t probeCapacity = std::min(capacity, StackBufferCapacity);
    std::int32_t probeStatus = incoming;
    const std::int32_t len = fn(stackBuffer, probeCapacity, &probeStatus);
    const bool needRetry = capacity > StackBufferCapacity &&
        (probeStatus == BufferOverflowError || probeStatus == StringNotTerminatedWarning || len >= StackBufferCapacity);
    if (!needRetry) {
        outgoing = probeStatus;
        CopyFormattedOutput(destination, capacity, stackBuffer, len, outgoing, caller);
        return len;
    }
    const std::size_t hostCapacity = static_cast<std::size_t>(
        std::min<std::int64_t>(capacity, static_cast<std::int64_t>(len) + 1));
    std::vector<char16_t> hostBuffer(hostCapacity);
    outgoing = incoming;
    const std::int32_t fullLen = fn(hostBuffer.data(), static_cast<std::int32_t>(hostCapacity), &outgoing);
    CopyFormattedOutput(destination, capacity, hostBuffer.data(), fullLen, outgoing, caller);
    return fullLen;
}

void PublishCalendar(std::shared_ptr<CalendarSlot> slot, std::int32_t* status, std::int32_t incoming,
                     std::int32_t outgoing, const char* caller) {
    const void* key = slot ? slot->handle : nullptr;
    if (key) {
        std::lock_guard lock(g_calendarsMutex);
        g_openCalendars.emplace(key, slot);
    }
    try {
        WriteStatus(status, incoming, outgoing, caller);
    } catch (...) {
        if (key) {
            std::lock_guard lock(g_calendarsMutex);
            g_openCalendars.erase(key);
        }
        throw;
    }
}

}

namespace Icu::CalendarInternal {

void RegisterBorrowedCalendar(const void* handle, std::shared_ptr<void> owner, std::mutex* ownerMutex) {
    if (!handle || !owner || !ownerMutex) return;
    auto slot = std::make_shared<CalendarSlot>(handle, std::move(owner), ownerMutex);
    std::lock_guard lock(g_calendarsMutex);
    g_openCalendars.insert_or_assign(handle, std::move(slot));
}

void UnregisterBorrowedCalendar(const void* handle) {
    if (!handle) return;
    std::lock_guard lock(g_calendarsMutex);
    const auto it = g_openCalendars.find(handle);
    if (it != g_openCalendars.end() && it->second->borrowed) {
        g_openCalendars.erase(it);
    }
}

}

extern "C" {

UCalendar* APS5_VABI ucal_clone_nid_postfix(const UCalendar* cal, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    const auto sourceSlot = AcquireCalendar(cal);
    if (!sourceSlot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    std::unique_ptr<void, decltype(&Icu::CalendarBackend::Close)> rawGuard(nullptr, &Icu::CalendarBackend::Close);
    {
        std::lock_guard slotLock(*sourceSlot->mutex);
        rawGuard.reset(Icu::CalendarBackend::Clone(sourceSlot->handle, &outgoing));
    }
    std::shared_ptr<CalendarSlot> clonedSlot;
    try {
        if (rawGuard) {
            clonedSlot = std::make_shared<CalendarSlot>(rawGuard.get());
            rawGuard.release();
        }
        PublishCalendar(clonedSlot, status, incoming, outgoing, __func__);
    } catch (const std::bad_alloc&) {
        WriteStatus(status, incoming, MemoryAllocationError, __func__);
        return nullptr;
    }
    return clonedSlot ? static_cast<UCalendar*>(clonedSlot->handle) : nullptr;
}

void APS5_VABI ucal_close_nid_postfix(UCalendar* cal) {
    if (!cal) return;
    auto slot = UnregisterOwnedCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(*slot->mutex);
}

std::int32_t APS5_VABI ucal_get_nid_postfix(const UCalendar* cal, UCalendarDateFields field, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    const auto slot = AcquireCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    std::int32_t value = -1;
    {
        std::lock_guard slotLock(*slot->mutex);
        value = Icu::CalendarBackend::Get(slot->handle, field, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return value;
}

std::int32_t APS5_VABI ucal_getAttribute_nid_postfix(const UCalendar* cal, std::int32_t attr) {
    if (attr < 0 || attr >= AttributeCount) return -1;
    const auto slot = AcquireCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(*slot->mutex);
    return Icu::CalendarBackend::GetAttribute(slot->handle, attr);
}

std::int32_t APS5_VABI ucal_getCanonicalTimeZoneID_nid_postfix(
    const char16_t* id,
    std::int32_t len,
    char16_t* result,
    std::int32_t resultCapacity,
    std::int8_t* isSystemID,
    std::int32_t* status) {
    if (!status) return 0;
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (isSystemID) {
        const std::int8_t zero = 0;
        if (!CopyOut(isSystemID, &zero, sizeof(zero))) GuestFault_nid_no_patch(__func__);
    }
    if (!id || len == 0 || len < -1 || !result || resultCapacity <= 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }

    const std::u16string hostId = ReadGuestU16String(id, len, __func__);
    std::int8_t hostIsSystemID = 0;
    std::int32_t outgoing = incoming;
    const std::int32_t outLen = RunFormattedQuery(
        result, resultCapacity, incoming, outgoing, __func__,
        [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
            return Icu::CalendarBackend::GetCanonicalTimeZoneID(
                hostId.c_str(), static_cast<std::int32_t>(hostId.size()), buf, cap,
                isSystemID ? &hostIsSystemID : nullptr, st);
        });
    if (isSystemID && (outgoing <= 0 || outgoing == BufferOverflowError)) {
        if (!CopyOut(isSystemID, &hostIsSystemID, sizeof(hostIsSystemID))) GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return outLen;
}

std::int32_t APS5_VABI ucal_getDayOfWeekType_nid_postfix(const UCalendar* cal, std::int32_t dayOfWeek,
                                                         std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    const auto slot = AcquireCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    std::int32_t result = 0;
    {
        std::lock_guard slotLock(*slot->mutex);
        result = Icu::CalendarBackend::GetDayOfWeekType(slot->handle, dayOfWeek, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return result;
}

std::int32_t APS5_VABI ucal_getDefaultTimeZone_nid_postfix(char16_t* result, std::int32_t resultCapacity,
                                                          std::int32_t* ec) {
    if (!ec) return 0;
    const auto incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    if (result == nullptr ? resultCapacity != 0 : resultCapacity < 0) {
        WriteStatus(ec, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }

    std::int32_t outgoing = incoming;
    const std::int32_t len = RunFormattedQuery(
        result, resultCapacity, incoming, outgoing, __func__,
        [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
            return Icu::CalendarBackend::GetDefaultTimeZone(buf, cap, st);
        });
    WriteStatus(ec, incoming, outgoing, __func__);
    return len;
}

UEnumeration* APS5_VABI ucal_getKeywordValuesForLocale_nid_postfix(const char* key, const char* locale,
                                                                   std::int8_t commonlyUsed, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string hostKey;
    const char* keyPtr = nullptr;
    if (key) {
        hostKey = ReadGuestCString(key, __func__);
        keyPtr = hostKey.c_str();
    }
    const std::string hostLocale = locale ? ReadGuestCString(locale, __func__) : Icu::DefaultLocaleName();
    ErrnoGuard guard;
    return Icu::CalendarBackend::GetKeywordValuesForLocale(keyPtr, hostLocale.c_str(), commonlyUsed, status);
}

std::int32_t APS5_VABI ucal_getTimeZoneDisplayName_nid_postfix(const void* calendar, std::int32_t displayNameType,
                                                               const char* locale, char16_t* result,
                                                               std::int32_t resultLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    const auto slot = AcquireCalendar(calendar);
    if (!slot) GuestFault_nid_no_patch(__func__);
    if (result == nullptr ? resultLength != 0 : resultLength < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }

    const std::string hostLocale = locale ? ReadGuestCString(locale, __func__) : Icu::DefaultLocaleName();
    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(*slot->mutex);
        len = RunFormattedQuery(
            result, resultLength, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                return Icu::CalendarBackend::GetTimeZoneDisplayName(
                    slot->handle, displayNameType, hostLocale.c_str(), buf, cap, st);
            });
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return len;
}

UCalendar* APS5_VABI ucal_open_nid_postfix(const char16_t* zoneId, std::int32_t length, const char* locale,
                                           std::int32_t calendarType, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;

    std::u16string hostZone;
    const char16_t* zonePtr = nullptr;
    std::int32_t hostZoneLen = 0;
    if (zoneId) {
        if (length < -1) {
            WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
            return nullptr;
        }
        hostZone = ReadGuestU16String(zoneId, length, __func__);
        zonePtr = hostZone.c_str();
        hostZoneLen = static_cast<std::int32_t>(hostZone.size());
    }

    const std::string hostLocale = locale ? ReadGuestCString(locale, __func__) : Icu::DefaultLocaleName();

    std::int32_t outgoing = incoming;
    std::unique_ptr<void, decltype(&Icu::CalendarBackend::Close)> rawGuard(
        Icu::CalendarBackend::Open(zonePtr, hostZoneLen, hostLocale.c_str(), calendarType, &outgoing),
        &Icu::CalendarBackend::Close);
    std::shared_ptr<CalendarSlot> slot;
    try {
        if (rawGuard) {
            slot = std::make_shared<CalendarSlot>(rawGuard.get());
            rawGuard.release();
        }
        PublishCalendar(slot, status, incoming, outgoing, __func__);
    } catch (const std::bad_alloc&) {
        WriteStatus(status, incoming, MemoryAllocationError, __func__);
        return nullptr;
    }
    return slot ? static_cast<UCalendar*>(slot->handle) : nullptr;
}

UEnumeration* APS5_VABI ucal_openTimeZoneIDEnumeration_nid_postfix(std::int32_t zoneType, const char* region,
                                                                   const std::int32_t* rawOffset, std::int32_t* ec) {
    const auto incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return nullptr;

    std::string hostRegion;
    const char* regionPtr = nullptr;
    if (region) {
        hostRegion = ReadGuestCString(region, __func__);
        regionPtr = hostRegion.c_str();
    }

    std::int32_t hostRawOffset = 0;
    const std::int32_t* rawOffsetPtr = nullptr;
    if (rawOffset) {
        if (!CopyIn(&hostRawOffset, rawOffset, sizeof(hostRawOffset))) GuestFault_nid_no_patch(__func__);
        rawOffsetPtr = &hostRawOffset;
    }

    ErrnoGuard guard;
    return Icu::CalendarBackend::OpenTimeZoneIDEnumeration(zoneType, regionPtr, rawOffsetPtr, ec);
}

UEnumeration* APS5_VABI ucal_openTimeZones_nid_postfix(std::int32_t* ec) {
    const auto incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return nullptr;
    ErrnoGuard guard;
    return Icu::CalendarBackend::OpenTimeZones(ec);
}

void APS5_VABI ucal_setGregorianChange_nid_postfix(UCalendar* cal, UDate date, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!cal) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto slot = AcquireCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    {
        std::lock_guard slotLock(*slot->mutex);
        Icu::CalendarBackend::SetGregorianChange(slot->handle, date, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

void APS5_VABI ucal_setMillis_nid_postfix(UCalendar* cal, UDate dateTime, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    const auto slot = AcquireCalendar(cal);
    if (!slot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    {
        std::lock_guard slotLock(*slot->mutex);
        Icu::CalendarBackend::SetMillis(slot->handle, dateTime, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

}
