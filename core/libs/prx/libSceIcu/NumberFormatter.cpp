#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/FieldPositionIteratorInternal.hpp"
#include "prx/libSceIcu/NumberFormatterBackend.hpp"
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
constexpr std::int32_t StackBufferCapacity = 256;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

struct FormatterSlot {
    void* handle;
    std::mutex mutex;
    explicit FormatterSlot(void* formatter) : handle(formatter) {}
    ~FormatterSlot() {
        if (handle) Icu::NumberFormatterBackend::Close(handle);
    }
};

struct ResultSlot {
    void* handle;
    std::mutex mutex;
    explicit ResultSlot(void* result) : handle(result) {}
    ~ResultSlot() {
        if (handle) Icu::NumberFormatterBackend::CloseResult(handle);
    }
};

std::mutex g_formattersMutex;
std::unordered_map<const void*, std::shared_ptr<FormatterSlot>> g_openFormatters;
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
    std::lock_guard lock(g_formattersMutex);
    const auto it = g_openResults.find(result);
    return it == g_openResults.end() ? nullptr : it->second;
}

std::shared_ptr<ResultSlot> UnregisterResult(const void* result) {
    if (!result) return nullptr;
    std::lock_guard lock(g_formattersMutex);
    const auto it = g_openResults.find(result);
    if (it == g_openResults.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openResults.erase(it);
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

std::string ReadGuestCString(const char* source, std::int32_t length, const char* caller) {
    std::string text;
    if (length >= 0) {
        std::size_t remaining = static_cast<std::size_t>(length);
        std::size_t copied = 0;
        char chunk[0x1000];
        while (remaining > 0) {
            const std::size_t count = std::min(remaining, sizeof(chunk));
            if (!CopyIn(chunk, source + copied, count)) GuestFault_nid_no_patch(caller);
            text.append(chunk, count);
            copied += count;
            remaining -= count;
        }
        return text;
    }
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

void PublishFormatter(std::shared_ptr<FormatterSlot> slot, std::int32_t* status, std::int32_t incoming,
                      std::int32_t outgoing, const char* caller) {
    const void* key = slot ? slot->handle : nullptr;
    if (key) {
        std::lock_guard lock(g_formattersMutex);
        g_openFormatters.emplace(key, slot);
    }
    try {
        WriteStatus(status, incoming, outgoing, caller);
    } catch (...) {
        if (key) {
            std::lock_guard lock(g_formattersMutex);
            g_openFormatters.erase(key);
        }
        throw;
    }
}

void PublishResult(std::shared_ptr<ResultSlot> slot, std::int32_t* status, std::int32_t incoming,
                   std::int32_t outgoing, const char* caller) {
    const void* key = slot ? slot->handle : nullptr;
    if (key) {
        std::lock_guard lock(g_formattersMutex);
        g_openResults.emplace(key, slot);
    }
    try {
        WriteStatus(status, incoming, outgoing, caller);
    } catch (...) {
        if (key) {
            std::lock_guard lock(g_formattersMutex);
            g_openResults.erase(key);
        }
        throw;
    }
}

}

extern "C" {

void APS5_VABI unumf_close_nid_postfix(UNumberFormatter* formatter) {
    if (!formatter) return;
    auto slot = UnregisterFormatter(formatter);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(slot->mutex);
}

void APS5_VABI unumf_closeResult_nid_postfix(UFormattedNumber* result) {
    if (!result) return;
    auto slot = UnregisterResult(result);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard slotLock(slot->mutex);
}

void APS5_VABI unumf_formatDecimal_nid_postfix(const UNumberFormatter* formatter, const char* value,
                                               std::int32_t valueLength, UFormattedNumber* result,
                                               std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!formatter) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto formatterSlot = AcquireFormatter(formatter);
    if (!formatterSlot) GuestFault_nid_no_patch(__func__);
    if (!result || !value || valueLength < -1) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);

    const std::string hostValue = ReadGuestCString(value, valueLength, __func__);
    std::int32_t outgoing = incoming;
    {
        std::scoped_lock lock(formatterSlot->mutex, resultSlot->mutex);
        Icu::NumberFormatterBackend::FormatDecimal(formatterSlot->handle, hostValue.c_str(),
                                                   static_cast<std::int32_t>(hostValue.size()), resultSlot->handle,
                                                   &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

void APS5_VABI unumf_formatDouble_nid_postfix(const UNumberFormatter* formatter, double value, UFormattedNumber* result,
                                              std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!formatter) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto formatterSlot = AcquireFormatter(formatter);
    if (!formatterSlot) GuestFault_nid_no_patch(__func__);
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);

    std::int32_t outgoing = incoming;
    {
        std::scoped_lock lock(formatterSlot->mutex, resultSlot->mutex);
        Icu::NumberFormatterBackend::FormatDouble(formatterSlot->handle, value, resultSlot->handle, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
}

UNumberFormatter* APS5_VABI unumf_openForSkeletonAndLocale_nid_postfix(const char16_t* skeleton,
                                                                       std::int32_t skeletonLength, const char* locale,
                                                                       std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (skeletonLength < -1 || (!skeleton && skeletonLength > 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }

    std::u16string hostSkeleton;
    const char16_t* skeletonPtr = nullptr;
    std::int32_t hostSkeletonLen = 0;
    if (skeleton) {
        hostSkeleton = ReadGuestU16String(skeleton, skeletonLength, __func__);
        skeletonPtr = hostSkeleton.c_str();
        hostSkeletonLen = static_cast<std::int32_t>(hostSkeleton.size());
    }
    const std::string hostLocale = locale ? ReadGuestCString(locale, -1, __func__) : Icu::DefaultLocaleName();

    std::int32_t outgoing = incoming;
    std::unique_ptr<void, decltype(&Icu::NumberFormatterBackend::Close)> rawGuard(
        Icu::NumberFormatterBackend::OpenForSkeletonAndLocale(skeletonPtr, hostSkeletonLen, hostLocale.c_str(),
                                                              &outgoing),
        &Icu::NumberFormatterBackend::Close);
    if (outgoing > 0) {
        rawGuard.reset();
    }
    std::shared_ptr<FormatterSlot> slot;
    try {
        if (rawGuard) {
            slot = std::make_shared<FormatterSlot>(rawGuard.get());
            rawGuard.release();
        }
        PublishFormatter(slot, status, incoming, outgoing, __func__);
    } catch (const std::bad_alloc&) {
        WriteStatus(status, incoming, MemoryAllocationError, __func__);
        return nullptr;
    }
    return slot ? static_cast<UNumberFormatter*>(slot->handle) : nullptr;
}

UFormattedNumber* APS5_VABI unumf_openResult_nid_postfix(std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;

    std::int32_t outgoing = incoming;
    std::unique_ptr<void, decltype(&Icu::NumberFormatterBackend::CloseResult)> rawGuard(
        Icu::NumberFormatterBackend::OpenResult(&outgoing), &Icu::NumberFormatterBackend::CloseResult);
    std::shared_ptr<ResultSlot> slot;
    try {
        if (rawGuard) {
            slot = std::make_shared<ResultSlot>(rawGuard.get());
            rawGuard.release();
        }
        PublishResult(slot, status, incoming, outgoing, __func__);
    } catch (const std::bad_alloc&) {
        WriteStatus(status, incoming, MemoryAllocationError, __func__);
        return nullptr;
    }
    return slot ? static_cast<UFormattedNumber*>(slot->handle) : nullptr;
}

void APS5_VABI unumf_resultGetAllFieldPositions_nid_postfix(const UFormattedNumber* result,
                                                            UFieldPositionIterator* fpositer, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return;
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }
    const auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);
    if (!fpositer) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return;
    }

    std::int32_t outgoing = incoming;
    {
        std::lock_guard slotLock(resultSlot->mutex);
        auto iterLock = Icu::AcquireFieldPositionIterator(fpositer, __func__);
        std::int32_t allocStatus = 0;
        auto staging = Icu::CreateStagingFieldPositionIterator(&allocStatus);
        if (allocStatus > 0 || !staging.native) {
            outgoing = allocStatus > 0 ? allocStatus : MemoryAllocationError;
        } else {
            Icu::NumberFormatterBackend::ResultGetAllFieldPositions(resultSlot->handle, staging.native, &outgoing);
        }
        WriteStatus(status, incoming, outgoing, __func__);
        if (staging.native && outgoing <= 0) {
            Icu::CommitFieldPositionIterator(iterLock, staging);
        }
    }
}

std::int32_t APS5_VABI unumf_resultToString_nid_postfix(const UFormattedNumber* result, char16_t* buffer,
                                                        std::int32_t bufferCapacity, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (!result) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    const auto resultSlot = AcquireResult(result);
    if (!resultSlot) GuestFault_nid_no_patch(__func__);
    if (buffer == nullptr ? bufferCapacity != 0 : bufferCapacity < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }

    std::int32_t outgoing = incoming;
    std::int32_t len = 0;
    {
        std::lock_guard slotLock(resultSlot->mutex);
        len = RunFormattedQuery(
            buffer, bufferCapacity, incoming, outgoing, __func__,
            [&](char16_t* buf, std::int32_t cap, std::int32_t* st) {
                return Icu::NumberFormatterBackend::ResultToString(resultSlot->handle, buf, cap, st);
            });
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return len;
}

}
