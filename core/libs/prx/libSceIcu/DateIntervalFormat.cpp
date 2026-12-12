#include "prx/libSceIcu/DateIntervalFormatBackend.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/FormattedValueInternal.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {

constexpr std::size_t MaxGuestStringBytes = 0x10000;
constexpr std::size_t MaxGuestU16Units = 0x10000;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct RawFormatterDeleter {
    void operator()(void* ptr) const {
        if (ptr) Icu::DateIntervalFormatBackend::Close(ptr);
    }
};

struct RawResultDeleter {
    void operator()(void* ptr) const {
        if (ptr) Icu::DateIntervalFormatBackend::CloseResult(ptr);
    }
};

struct FormatterSlot {
    void* handle;
    std::mutex mutex;
    explicit FormatterSlot(void* fmt) : handle(fmt) {}
    ~FormatterSlot() {
        if (handle) Icu::DateIntervalFormatBackend::Close(handle);
    }
};

struct ResultSlot {
    void* handle;
    const void* valueHandle = nullptr;
    std::mutex mutex;
    explicit ResultSlot(void* res) : handle(res) {}
    ~ResultSlot() {
        if (valueHandle) Icu::UnregisterFormattedValue(valueHandle);
        if (handle) Icu::DateIntervalFormatBackend::CloseResult(handle);
    }
};

std::mutex g_formattersMutex;
std::unordered_map<const void*, std::shared_ptr<FormatterSlot>> g_openFormatters;

std::mutex g_resultsMutex;
std::unordered_map<const void*, std::shared_ptr<ResultSlot>> g_openResults;

std::shared_ptr<FormatterSlot> AcquireFormatter(const void* formatter) {
    if (!formatter) return nullptr;
    std::lock_guard lock(g_formattersMutex);
    const auto it = g_openFormatters.find(formatter);
    return it == g_openFormatters.end() ? nullptr : it->second;
}

std::shared_ptr<FormatterSlot> UnregisterFormatter(const void* formatter) {
    if (!formatter) return nullptr;
    std::lock_guard lock(g_formattersMutex);
    const auto it = g_openFormatters.find(formatter);
    if (it == g_openFormatters.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openFormatters.erase(it);
    return slot;
}

std::shared_ptr<ResultSlot> AcquireResult(const void* result) {
    if (!result) return nullptr;
    std::lock_guard lock(g_resultsMutex);
    const auto it = g_openResults.find(result);
    return it == g_openResults.end() ? nullptr : it->second;
}

std::shared_ptr<ResultSlot> UnregisterResult(const void* result) {
    if (!result) return nullptr;
    std::lock_guard lock(g_resultsMutex);
    const auto it = g_openResults.find(result);
    if (it == g_openResults.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openResults.erase(it);
    return slot;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    Icu::RequireStatus(status);
    ErrnoGuard guard;
    std::int32_t value = 0;
    if (!GuestCopyIn_nid_no_patch(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(source, MaxGuestStringBytes, text) != 0) GuestFault_nid_no_patch(caller);
    return text;
}

std::u16string ReadGuestU16String(const char16_t* source, std::int32_t length, const char* caller) {
    std::u16string text;
    if (length >= 0) {
        const auto count = static_cast<std::size_t>(length);
        if (count > MaxGuestU16Units) GuestFault_nid_no_patch(caller);
        if (count == 0) return text;
        text.resize(count);
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(text.data(), source, count * sizeof(char16_t))) GuestFault_nid_no_patch(caller);
        return text;
    }
    for (;;) {
        if (text.size() >= MaxGuestU16Units) GuestFault_nid_no_patch(caller);
        char16_t unit = 0;
        {
            ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(&unit, source + text.size(), sizeof(unit))) GuestFault_nid_no_patch(caller);
        }
        if (unit == 0) return text;
        text.push_back(unit);
    }
}

}

extern "C" {

void APS5_VABI udtitvfmt_close_nid_postfix(UDateIntervalFormat* formatter) {
    if (!formatter) return;
    auto slot = UnregisterFormatter(formatter);
    if (!slot) GuestFault_nid_no_patch(__func__);
}

void APS5_VABI udtitvfmt_closeResult_nid_postfix(UFormattedDateInterval* result) {
    if (!result) return;
    auto slot = UnregisterResult(result);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard lock(slot->mutex);
    if (slot->valueHandle) {
        Icu::UnregisterFormattedValue(slot->valueHandle);
        slot->valueHandle = nullptr;
    }
}

void APS5_VABI udtitvfmt_formatCalendarToResult_nid_postfix(const UDateIntervalFormat* formatter, UCalendar* fromCalendar,
                                                            UCalendar* toCalendar, UFormattedDateInterval* result,
                                                            std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);
    if (!formatter || !fromCalendar || !toCalendar) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto formatterSlot = AcquireFormatter(formatter);
    if (!formatterSlot) GuestFault_nid_no_patch(__func__);
    NotImplemented_nid_no_patch(__func__);
}

void APS5_VABI udtitvfmt_formatToResult_nid_postfix(const UDateIntervalFormat* formatter, double fromDate, double toDate,
                                                    UFormattedDateInterval* result, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);
    if (!formatter) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    auto formatterSlot = AcquireFormatter(formatter);
    if (!formatterSlot) GuestFault_nid_no_patch(__func__);
    auto local = incoming;
    {
        std::scoped_lock lock(formatterSlot->mutex, resultSlot->mutex);
        Icu::DateIntervalFormatBackend::FormatToResult(formatterSlot->handle, fromDate, toDate, resultSlot->handle, &local);
    }
    WriteStatus(status, incoming, local, __func__);
}

UDateIntervalFormat* APS5_VABI udtitvfmt_open_nid_postfix(const char* locale, const char16_t* skeleton,
                                                          std::int32_t skeletonLength, const char16_t* tzID,
                                                          std::int32_t tzIDLength, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if ((!skeleton ? skeletonLength != 0 : skeletonLength < -1) || (!tzID ? tzIDLength != 0 : tzIDLength < -1)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestCString(locale, __func__), hostLocale.c_str())
                                   : Icu::DefaultLocaleName();
    std::u16string hostSkeleton;
    const char16_t* skeletonPtr = nullptr;
    std::int32_t hostSkeletonLen = 0;
    if (skeleton) {
        hostSkeleton = ReadGuestU16String(skeleton, skeletonLength, __func__);
        skeletonPtr = hostSkeleton.c_str();
        hostSkeletonLen = static_cast<std::int32_t>(hostSkeleton.size());
    }
    std::u16string hostTz;
    const char16_t* tzPtr = nullptr;
    std::int32_t hostTzLen = 0;
    if (tzID) {
        hostTz = ReadGuestU16String(tzID, tzIDLength, __func__);
        tzPtr = hostTz.c_str();
        hostTzLen = static_cast<std::int32_t>(hostTz.size());
    }
    auto local = incoming;
    std::unique_ptr<void, RawFormatterDeleter> guard(
        Icu::DateIntervalFormatBackend::Open(localePtr, skeletonPtr, hostSkeletonLen, tzPtr, hostTzLen, &local));
    void* raw = guard.get();
    std::shared_ptr<FormatterSlot> slot;
    if (raw) {
        slot = std::make_shared<FormatterSlot>(raw);
        guard.release();
        std::lock_guard lock(g_formattersMutex);
        g_openFormatters.emplace(raw, slot);
    }
    try {
        WriteStatus(status, incoming, local, __func__);
    } catch (...) {
        if (raw) UnregisterFormatter(raw);
        throw;
    }
    if (local > 0) {
        if (raw) UnregisterFormatter(raw);
        return nullptr;
    }
    return static_cast<UDateIntervalFormat*>(raw);
}

UFormattedDateInterval* APS5_VABI udtitvfmt_openResult_nid_postfix(std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    auto local = incoming;
    std::unique_ptr<void, RawResultDeleter> guard(Icu::DateIntervalFormatBackend::OpenResult(&local));
    void* raw = guard.get();
    std::shared_ptr<ResultSlot> slot;
    if (raw) {
        slot = std::make_shared<ResultSlot>(raw);
        guard.release();
        std::lock_guard lock(g_resultsMutex);
        g_openResults.emplace(raw, slot);
    }
    try {
        WriteStatus(status, incoming, local, __func__);
    } catch (...) {
        if (raw) UnregisterResult(raw);
        throw;
    }
    if (local > 0) {
        if (raw) UnregisterResult(raw);
        return nullptr;
    }
    return static_cast<UFormattedDateInterval*>(raw);
}

const UFormattedValue* APS5_VABI udtitvfmt_resultAsValue_nid_postfix(const UFormattedDateInterval* result, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    auto slot = AcquireResult(result);
    if (!slot) GuestFault_nid_no_patch(__func__);
    auto local = incoming;
    const void* value = nullptr;
    {
        std::lock_guard lock(slot->mutex);
        value = Icu::DateIntervalFormatBackend::ResultAsValue(slot->handle, &local);
        if (value && local <= 0) {
            slot->valueHandle = value;
            Icu::RegisterFormattedValue(value, slot, &slot->mutex);
        }
    }
    WriteStatus(status, incoming, local, __func__);
    return local > 0 ? nullptr : static_cast<const UFormattedValue*>(value);
}

}
