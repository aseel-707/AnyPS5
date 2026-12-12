#include "prx/libSceIcu/CalendarInternal.hpp"
#include "prx/libSceIcu/DateFormatBackend.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/FieldPositionIteratorInternal.hpp"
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

constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t BufferOverflowError = 15;
constexpr std::int32_t StringNotTerminatedWarning = -124;
constexpr std::int32_t PatternStyle = -2;
constexpr std::int32_t StackBufferCapacity = 256;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

struct DateFormatSlot {
    void* handle;
    const void* borrowedCalendar = nullptr;
    bool closed = false;
    std::mutex mutex;

    explicit DateFormatSlot(void* fmt) : handle(fmt) {}

    ~DateFormatSlot() {
        if (borrowedCalendar) Icu::CalendarInternal::UnregisterBorrowedCalendar(borrowedCalendar);
        if (handle) Icu::DateFormatBackend::Close(handle);
    }
};

std::mutex g_dateFormatsMutex;
std::unordered_map<const void*, std::shared_ptr<DateFormatSlot>> g_openDateFormats;

std::shared_ptr<DateFormatSlot> AcquireDateFormat(const void* fmt) {
    if (!fmt) return nullptr;
    std::lock_guard lock(g_dateFormatsMutex);
    const auto it = g_openDateFormats.find(fmt);
    return it == g_openDateFormats.end() ? nullptr : it->second;
}

std::shared_ptr<DateFormatSlot> UnregisterDateFormat(const void* fmt) {
    if (!fmt) return nullptr;
    std::lock_guard lock(g_dateFormatsMutex);
    const auto it = g_openDateFormats.find(fmt);
    if (it == g_openDateFormats.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openDateFormats.erase(it);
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
    if (outgoingStatus > 0 && outgoingStatus != BufferOverflowError) return;
    std::int32_t toCopy = 0;
    if (outgoingStatus == BufferOverflowError || outgoingStatus == StringNotTerminatedWarning || length >= capacity) {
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

void PublishDateFormat(std::shared_ptr<DateFormatSlot> slot, std::int32_t* status, std::int32_t incoming,
                       std::int32_t outgoing, const char* caller) {
    const void* key = slot ? slot->handle : nullptr;
    if (key) {
        std::lock_guard lock(g_dateFormatsMutex);
        g_openDateFormats.emplace(key, slot);
    }
    try {
        WriteStatus(status, incoming, outgoing, caller);
    } catch (...) {
        if (key) {
            std::lock_guard lock(g_dateFormatsMutex);
            g_openDateFormats.erase(key);
        }
        throw;
    }
}

}

extern "C" {

void APS5_VABI udat_close_nid_postfix(UDateFormat* format) {
    if (!format) return;
    auto slot = UnregisterDateFormat(format);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(slot->mutex);
    slot->closed = true;
    if (slot->borrowedCalendar) {
        Icu::CalendarInternal::UnregisterBorrowedCalendar(slot->borrowedCalendar);
        slot->borrowedCalendar = nullptr;
    }
}

std::int32_t APS5_VABI udat_countSymbols_nid_postfix(const UDateFormat* fmt, std::int32_t type) {
    if (!fmt) return 0;
    const auto slot = AcquireDateFormat(fmt);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(slot->mutex);
    return Icu::DateFormatBackend::CountSymbols(slot->handle, type);
}

std::int32_t APS5_VABI udat_format_nid_postfix(const UDateFormat* format, double dateToFormat, char16_t* result,
                                               std::int32_t resultLength, UFieldPosition* position,
                                               std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    if (result == nullptr ? resultLength != 0 : resultLength < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }
    const auto slot = AcquireDateFormat(format);
    if (!slot) GuestFault_nid_no_patch(__func__);

    Icu::DateFormatBackend::FieldPositionData initialPos{};
    if (position && !CopyIn(&initialPos, position, sizeof(initialPos))) {
        GuestFault_nid_no_patch(__func__);
    }
    Icu::DateFormatBackend::FieldPositionData hostPos = initialPos;

    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(slot->mutex);
        len = RunFormattedQuery(
            result, resultLength, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                hostPos = initialPos;
                return Icu::DateFormatBackend::Format(slot->handle, dateToFormat, buf, cap,
                                                      position ? &hostPos : nullptr, st);
            });
    }
    if (position && !CopyOut(position, &hostPos, sizeof(hostPos))) {
        GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return len;
}

std::int32_t APS5_VABI udat_formatForFields_nid_postfix(const void* format, double dateToFormat, char16_t* result,
                                                        std::int32_t resultLength, void* fpositer,
                                                        std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    if (result == nullptr ? resultLength != 0 : resultLength < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }
    const auto slot = AcquireDateFormat(format);
    if (!slot) GuestFault_nid_no_patch(__func__);

    auto* guestIter = static_cast<UFieldPositionIterator*>(fpositer);
    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(slot->mutex);
        Icu::FieldPositionIteratorLock iterLock;
        if (guestIter) {
            iterLock = Icu::AcquireFieldPositionIterator(guestIter, __func__);
        }
        Icu::StagingFieldPositionIterator staging;
        len = RunFormattedQuery(
            result, resultLength, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                if (!guestIter) {
                    return Icu::DateFormatBackend::FormatForFields(slot->handle, dateToFormat, buf, cap, nullptr, st);
                }
                std::int32_t allocStatus = 0;
                auto candidate = Icu::CreateStagingFieldPositionIterator(&allocStatus);
                if (allocStatus > 0 || !candidate.native) {
                    *st = allocStatus > 0 ? allocStatus : MemoryAllocationError;
                    return -1;
                }
                const std::int32_t formattedLen = Icu::DateFormatBackend::FormatForFields(
                    slot->handle, dateToFormat, buf, cap, candidate.native, st);
                if (*st <= 0 || *st == BufferOverflowError) {
                    staging = std::move(candidate);
                }
                return formattedLen;
            });
        WriteStatus(status, incoming, outgoing, __func__);
        if (guestIter && staging.native && (outgoing <= 0 || outgoing == BufferOverflowError)) {
            Icu::CommitFieldPositionIterator(iterLock, staging);
        }
    }
    return len;
}

const UCalendar* APS5_VABI udat_getCalendar_nid_postfix(const UDateFormat* fmt) {
    const auto slot = AcquireDateFormat(fmt);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(slot->mutex);
    if (slot->closed) GuestFault_nid_no_patch(__func__);
    const void* cal = Icu::DateFormatBackend::GetCalendar(slot->handle);
    if (cal) {
        if (slot->borrowedCalendar && slot->borrowedCalendar != cal) {
            Icu::CalendarInternal::UnregisterBorrowedCalendar(slot->borrowedCalendar);
        }
        slot->borrowedCalendar = cal;
        Icu::CalendarInternal::RegisterBorrowedCalendar(cal, slot, &slot->mutex);
    }
    return static_cast<const UCalendar*>(cal);
}

std::int32_t APS5_VABI udat_getSymbols_nid_postfix(const void* fmt, std::int32_t type, std::int32_t index,
                                                   char16_t* result, std::int32_t resultLength, std::int32_t* status) {
    if (!fmt) return -1;
    const auto slot = AcquireDateFormat(fmt);
    if (!slot) GuestFault_nid_no_patch(__func__);
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (result == nullptr ? resultLength != 0 : resultLength < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    if (index < 0) return 0;

    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(slot->mutex);
        len = RunFormattedQuery(
            result, resultLength, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                return Icu::DateFormatBackend::GetSymbols(slot->handle, type, index, buf, cap, st);
            });
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return len;
}

UDateFormat* APS5_VABI udat_open_nid_postfix(std::int32_t timeStyle, std::int32_t dateStyle, const char* locale,
                                             const char16_t* tzID, std::int32_t tzIDLength, const char16_t* pattern,
                                             std::int32_t patternLength, std::int32_t* status) {
    if (!status) APS5_INVALID_ARG_EX;
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;

    std::u16string hostTz;
    const char16_t* tzPtr = nullptr;
    std::int32_t hostTzLen = 0;
    if (tzID) {
        if (tzIDLength < -1) {
            WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
            return nullptr;
        }
        hostTz = ReadGuestU16String(tzID, tzIDLength, __func__);
        tzPtr = hostTz.c_str();
        hostTzLen = static_cast<std::int32_t>(hostTz.size());
    }

    std::u16string hostPattern;
    const char16_t* patternPtr = nullptr;
    std::int32_t hostPatternLen = 0;
    if (timeStyle == PatternStyle) {
        if (patternLength < -1 || (!pattern && patternLength > 0)) {
            WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
            return nullptr;
        }
        if (pattern) {
            hostPattern = ReadGuestU16String(pattern, patternLength, __func__);
            patternPtr = hostPattern.c_str();
            hostPatternLen = static_cast<std::int32_t>(hostPattern.size());
        }
    }

    const std::string hostLocale = locale ? ReadGuestCString(locale, __func__) : Icu::DefaultLocaleName();

    std::int32_t outgoing = incoming;
    std::unique_ptr<void, decltype(&Icu::DateFormatBackend::Close)> rawGuard(
        Icu::DateFormatBackend::Open(timeStyle, dateStyle, hostLocale.c_str(), tzPtr, hostTzLen, patternPtr,
                                     hostPatternLen, &outgoing),
        &Icu::DateFormatBackend::Close);
    std::shared_ptr<DateFormatSlot> slot;
    try {
        if (rawGuard) {
            slot = std::make_shared<DateFormatSlot>(rawGuard.get());
            rawGuard.release();
        }
        PublishDateFormat(slot, status, incoming, outgoing, __func__);
    } catch (const std::bad_alloc&) {
        WriteStatus(status, incoming, MemoryAllocationError, __func__);
        return nullptr;
    }
    return slot ? static_cast<UDateFormat*>(slot->handle) : nullptr;
}

std::int32_t APS5_VABI udat_toPattern_nid_postfix(const UDateFormat* fmt, std::int8_t localized, char16_t* result,
                                                  std::int32_t resultLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return -1;
    if (result == nullptr ? resultLength != 0 : resultLength < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }
    if (!fmt) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return -1;
    }
    const auto slot = AcquireDateFormat(fmt);
    if (!slot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(slot->mutex);
        len = RunFormattedQuery(
            result, resultLength, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                return Icu::DateFormatBackend::ToPattern(slot->handle, localized, buf, cap, st);
            });
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return len;
}

}
