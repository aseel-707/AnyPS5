#include "prx/libSceIcu/NumberFormatInternal.hpp"
#include "prx/libSceIcu/PluralRulesBackend.hpp"
#include "prx/libSceIcu/include/InventoryExports.hpp"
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
#include <utility>
#include <vector>

namespace {

constexpr std::int32_t PluralTypeCount = 2;
constexpr std::int32_t StackBufferCapacity = 64;
constexpr std::size_t MaxGuestU16Units = 0x10000;
constexpr std::int32_t StringNotTerminatedWarning = -124;

struct RawPluralRulesDeleter {
    void operator()(void* ptr) const {
        if (ptr) Icu::PluralRulesBackend::Close(ptr);
    }
};

struct PluralRulesSlot {
    void* handle;
    std::mutex mutex;
    explicit PluralRulesSlot(void* rules) : handle(rules) {}
    ~PluralRulesSlot() {
        if (handle) Icu::PluralRulesBackend::Close(handle);
    }
};

std::mutex g_pluralRulesMutex;
std::unordered_map<const void*, std::shared_ptr<PluralRulesSlot>> g_openPluralRules;

std::shared_ptr<PluralRulesSlot> AcquirePluralRules(const void* rules) {
    if (!rules) return nullptr;
    std::lock_guard lock(g_pluralRulesMutex);
    const auto it = g_openPluralRules.find(rules);
    return it == g_openPluralRules.end() ? nullptr : it->second;
}

std::shared_ptr<PluralRulesSlot> UnregisterPluralRules(const void* rules) {
    if (!rules) return nullptr;
    std::lock_guard lock(g_pluralRulesMutex);
    const auto it = g_openPluralRules.find(rules);
    if (it == g_openPluralRules.end()) return nullptr;
    auto slot = std::move(it->second);
    g_openPluralRules.erase(it);
    return slot;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    Icu::RequireStatus(status);
    const int savedErrno = errno;
    std::int32_t value = 0;
    const bool ok = GuestCopyIn_nid_no_patch(&value, status, sizeof(value));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(status, &outgoing, sizeof(outgoing));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(caller);
}

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    for (;;) {
        char chunk[0x1000];
        const auto address = reinterpret_cast<std::uintptr_t>(source) + text.size();
        const std::size_t count = sizeof(chunk) - address % sizeof(chunk);
        const int savedErrno = errno;
        const bool ok = GuestCopyIn_nid_no_patch(chunk, source + text.size(), count);
        errno = savedErrno;
        if (!ok) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
    }
}

void CopyOutputToGuest(char16_t* destination, std::int32_t capacity, const char16_t* hostBuffer,
                       std::int32_t length, std::int32_t outgoingStatus, const char* caller) {
    if (!destination || capacity <= 0) return;
    if (outgoingStatus > 0) return;
    std::int32_t toCopy = 0;
    if (outgoingStatus == StringNotTerminatedWarning || length >= capacity) {
        toCopy = capacity;
    } else if (length >= 0) {
        toCopy = length + 1;
    }
    if (toCopy > 0) {
        const int savedErrno = errno;
        const bool ok = GuestCopyOut_nid_no_patch(destination, hostBuffer, static_cast<std::size_t>(toCopy) * sizeof(char16_t));
        errno = savedErrno;
        if (!ok) GuestFault_nid_no_patch(caller);
    }
}

}

extern "C" {

void APS5_VABI uplrules_close_nid_postfix(UPluralRules* uplrules) {
    if (!uplrules) {
        return;
    }
    auto slot = UnregisterPluralRules(uplrules);
    if (!slot) GuestFault_nid_no_patch(__func__);
}

UEnumeration* APS5_VABI uplrules_getKeywords_nid_postfix(const UPluralRules* uplrules, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (!uplrules) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    auto slot = AcquirePluralRules(uplrules);
    if (!slot) GuestFault_nid_no_patch(__func__);
    std::lock_guard lock(slot->mutex);
    return Icu::PluralRulesBackend::GetKeywords(slot->handle, status);
}

UPluralRules* APS5_VABI uplrules_openForType_nid_postfix(const char* locale, std::int32_t type, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (type >= PluralTypeCount) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestCString(locale, __func__), hostLocale.c_str()) : uloc_getDefault();
    auto local = incoming;
    std::unique_ptr<void, RawPluralRulesDeleter> guard(
        Icu::PluralRulesBackend::OpenForType(localePtr, type, &local));
    void* raw = guard.get();
    std::shared_ptr<PluralRulesSlot> slot;
    if (raw) {
        slot = std::make_shared<PluralRulesSlot>(raw);
        guard.release();
        std::lock_guard lock(g_pluralRulesMutex);
        g_openPluralRules.emplace(raw, slot);
    }
    try {
        WriteStatus(status, incoming, local, __func__);
    } catch (...) {
        if (slot) UnregisterPluralRules(raw);
        throw;
    }
    return static_cast<UPluralRules*>(raw);
}

std::int32_t APS5_VABI uplrules_selectWithFormat_nid_postfix(const UPluralRules* uplrules, double number,
                                                             const UNumberFormat* fmt, char16_t* keyword,
                                                             std::int32_t capacity, std::int32_t* status) {
    const auto incoming = ReadStatus(status, __func__);
    if (incoming > 0) return 0;
    if (!uplrules || !fmt || (keyword == nullptr ? capacity != 0 : capacity < 0)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    auto slot = AcquirePluralRules(uplrules);
    if (!slot) GuestFault_nid_no_patch(__func__);
    Icu::NumberFormatHandle numberFormat;
    if (!Icu::AcquireNumberFormat(fmt, numberFormat)) GuestFault_nid_no_patch(__func__);
    if (keyword && capacity > 0) {
        const auto units = static_cast<std::size_t>(capacity);
        if (units > MaxGuestU16Units) GuestFault_nid_no_patch(__func__);
        const int savedErrno = errno;
        const bool writable = GuestWritable_nid_no_patch(keyword, units * sizeof(char16_t));
        errno = savedErrno;
        if (!writable) GuestFault_nid_no_patch(__func__);
    }
    char16_t stackBuffer[StackBufferCapacity]{};
    std::vector<char16_t> heapBuffer;
    char16_t* hostBuffer = nullptr;
    if (keyword && capacity > 0) {
        if (capacity <= StackBufferCapacity) {
            hostBuffer = stackBuffer;
        } else {
            heapBuffer.assign(static_cast<std::size_t>(capacity), 0);
            hostBuffer = heapBuffer.data();
        }
    }
    auto local = incoming;
    std::int32_t length = 0;
    {
        std::lock_guard lock(slot->mutex);
        length = Icu::PluralRulesBackend::SelectWithFormat(
            slot->handle, number, numberFormat.handle, hostBuffer, capacity, &local);
    }
    CopyOutputToGuest(keyword, capacity, hostBuffer, length, local, __func__);
    WriteStatus(status, incoming, local, __func__);
    return length;
}

}
