#include "prx/libSceIcu/CurrencyBackend.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/Enumeration.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/include/Currency.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace {

constexpr std::int32_t StringNotTerminatedWarning = -124;
constexpr std::int32_t StackCurrencyCapacity = 64;

std::unordered_map<const void*, const void*> g_registeredKeys;
std::uintptr_t g_nextRegistrationToken = 1;

struct RegisteredKeyGuard {
    const void* guestKey = nullptr;
    const void* nativeKey = nullptr;
    bool inserted = false;
    ~RegisteredKeyGuard() {
        if (!nativeKey) return;
        std::unique_lock lock(Icu::CurrencyBackend::RegistryMutex());
        if (inserted) g_registeredKeys.erase(guestKey);
        std::int32_t cleanupStatus = 0;
        Icu::CurrencyBackend::Unregister(nativeKey, &cleanupStatus);
    }
};

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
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
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offset = 0;
    for (;;) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + offset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        const std::size_t count = pageRemaining < 256 ? pageRemaining : 256;
        char chunk[256];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), count)) GuestFault_nid_no_patch(caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, count));
        text.append(chunk, end ? static_cast<std::size_t>(end - chunk) : count);
        if (end) return text;
        offset += count;
    }
}

std::u16string ReadGuestU16String(const char16_t* source, const char* caller) {
    std::u16string text;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t byteOffset = 0;
    for (;;) {
        if (byteOffset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto address = base + byteOffset;
        const std::size_t pageRemaining = 4096 - (address % 4096);
        std::size_t units = pageRemaining / sizeof(char16_t);
        if (units == 0) units = 1;
        if (units > 128) units = 128;
        char16_t chunk[128];
        if (!CopyIn(chunk, reinterpret_cast<const void*>(address), units * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
        for (std::size_t i = 0; i < units; ++i) {
            if (chunk[i] == 0) {
                text.append(chunk, i);
                return text;
            }
        }
        text.append(chunk, units);
        byteOffset += units * sizeof(char16_t);
    }
}

void CopyCurrencyOutput(char16_t* destination, std::int32_t capacity, const char16_t* hostBuffer,
                        std::int32_t length, std::int32_t outgoing, const char* caller) {
    if (!destination || capacity <= 0 || outgoing > 0 || length < 0) return;
    if (outgoing == StringNotTerminatedWarning || length >= capacity) return;
    const auto toCopy = static_cast<std::size_t>(length) + 1u;
    if (!CopyOut(destination, hostBuffer, toCopy * sizeof(char16_t))) GuestFault_nid_no_patch(caller);
}

} // namespace

extern "C" {

std::int32_t APS5_VABI ucurr_countCurrencies_nid_postfix(const char* locale, double date, std::int32_t* ec) {
    if (!ec) return 0;
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    const std::int32_t count = Icu::CurrencyBackend::CountCurrencies(resolvedLocale, date, &outgoing, __func__);
    WriteStatus(ec, incoming, outgoing, __func__);
    return count;
}

std::int32_t APS5_VABI ucurr_forLocale_nid_postfix(const char* locale, char16_t* buff, std::int32_t buffCapacity,
                                                   std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    if (buffCapacity < 0 || (buff == nullptr && buffCapacity > 0)) {
        WriteStatus(ec, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    char16_t hostBuffer[StackCurrencyCapacity]{};
    const std::int32_t hostCapacity = buffCapacity == 0 ? 0 : std::min(buffCapacity, StackCurrencyCapacity);
    std::int32_t len = 0;
    {
        std::shared_lock lock(Icu::CurrencyBackend::RegistryMutex());
        len = Icu::CurrencyBackend::ForLocale(
            resolvedLocale, hostCapacity > 0 ? hostBuffer : nullptr, hostCapacity, &outgoing);
    }
    if (buffCapacity > 0) {
        CopyCurrencyOutput(buff, buffCapacity, hostBuffer, len, outgoing, __func__);
    }
    WriteStatus(ec, incoming, outgoing, __func__);
    return len;
}

std::int32_t APS5_VABI ucurr_forLocaleAndDate_nid_postfix(const char* locale, double date, std::int32_t index,
                                                          char16_t* buff, std::int32_t buffCapacity,
                                                          std::int32_t* ec) {
    if (!ec) return 0;
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    if (buffCapacity < 0 || (buff == nullptr && buffCapacity > 0)) {
        WriteStatus(ec, incoming, Icu::IllegalArgument, __func__);
        return 0;
    }
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    char16_t hostBuffer[StackCurrencyCapacity]{};
    const std::int32_t hostCapacity = buffCapacity == 0 ? 0 : std::min(buffCapacity, StackCurrencyCapacity);
    const std::int32_t len = Icu::CurrencyBackend::ForLocaleAndDate(
        resolvedLocale, date, index, hostCapacity > 0 ? hostBuffer : nullptr, hostCapacity, &outgoing, __func__);
    if (buffCapacity > 0 && len > 0) {
        CopyCurrencyOutput(buff, buffCapacity, hostBuffer, len, outgoing, __func__);
    }
    WriteStatus(ec, incoming, outgoing, __func__);
    return len;
}

std::int32_t APS5_VABI ucurr_getDefaultFractionDigits_nid_postfix(const char16_t* currency, std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    std::u16string currencyCopy;
    if (currency) currencyCopy = ReadGuestU16String(currency, __func__);
    std::int32_t outgoing = incoming;
    const std::int32_t digits = Icu::CurrencyBackend::GetDefaultFractionDigits(
        currency ? currencyCopy.c_str() : nullptr, &outgoing);
    WriteStatus(ec, incoming, outgoing, __func__);
    return digits;
}

std::int32_t APS5_VABI ucurr_getDefaultFractionDigitsForUsage_nid_postfix(const char16_t* currency, std::int32_t usage,
                                                                          std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0;
    std::u16string currencyCopy;
    if (currency) currencyCopy = ReadGuestU16String(currency, __func__);
    std::int32_t outgoing = incoming;
    const std::int32_t digits = Icu::CurrencyBackend::GetDefaultFractionDigitsForUsage(
        currency ? currencyCopy.c_str() : nullptr, usage, &outgoing);
    WriteStatus(ec, incoming, outgoing, __func__);
    return digits;
}

UEnumeration* APS5_VABI ucurr_getKeywordValuesForLocale_nid_postfix(const char* key, const char* locale,
                                                                    std::int8_t commonlyUsed, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string keyCopy;
    if (key) keyCopy = ReadGuestCString(key, __func__);
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    UEnumeration* result = Icu::CurrencyBackend::GetKeywordValuesForLocale(
        key ? keyCopy.c_str() : nullptr, resolvedLocale, commonlyUsed != 0, &outgoing, __func__);
    try {
        WriteStatus(status, incoming, outgoing, __func__);
    } catch (...) {
        if (result) uenum_close_nid_postfix(result);
        throw;
    }
    return result;
}

const char16_t* APS5_VABI ucurr_getName(const char16_t* currency, const char* locale, std::int32_t nameStyle,
                                        std::int8_t* isChoiceFormat, std::int32_t* len, std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return nullptr;
    if (!currency) GuestFault_nid_no_patch(__func__);
    const std::u16string currencyCopy = ReadGuestU16String(currency, __func__);
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int8_t hostChoice = -1;
    std::int32_t hostLen = 0;
    std::int32_t outgoing = incoming;
    const char16_t* result = Icu::CurrencyBackend::GetName(
        currencyCopy.c_str(), resolvedLocale, nameStyle,
        isChoiceFormat ? &hostChoice : nullptr, &hostLen, &outgoing);
    const bool isFallbackToInput = (result == currencyCopy.c_str());
    if (isFallbackToInput) {
        if (!len) GuestFault_nid_no_patch(__func__);
        result = currency;
    }
    if (isChoiceFormat && hostChoice != -1) {
        if (!CopyOut(isChoiceFormat, &hostChoice, sizeof(hostChoice))) GuestFault_nid_no_patch(__func__);
    }
    if (len && result != nullptr) {
        if (!CopyOut(len, &hostLen, sizeof(hostLen))) GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(ec, incoming, outgoing, __func__);
    return result;
}

std::int32_t APS5_VABI ucurr_getNumericCode_nid_postfix(const char16_t* currency) {
    if (!currency) return 0;
    const std::u16string currencyCopy = ReadGuestU16String(currency, __func__);
    return Icu::CurrencyBackend::GetNumericCode(currencyCopy.c_str());
}

const char16_t* APS5_VABI ucurr_getPluralName_nid_postfix(const char16_t* currency, const char* locale,
                                                          std::int8_t* isChoiceFormat, const char* pluralCount,
                                                          std::int32_t* len, std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return nullptr;
    if (!currency) GuestFault_nid_no_patch(__func__);
    const std::u16string currencyCopy = ReadGuestU16String(currency, __func__);
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::string pluralCountCopy;
    if (pluralCount) pluralCountCopy = ReadGuestCString(pluralCount, __func__);
    std::int8_t hostChoice = -1;
    std::int32_t hostLen = 0;
    std::int32_t outgoing = incoming;
    const char16_t* result = Icu::CurrencyBackend::GetPluralName(
        currencyCopy.c_str(), resolvedLocale, isChoiceFormat ? &hostChoice : nullptr,
        pluralCount ? pluralCountCopy.c_str() : nullptr, &hostLen, &outgoing);
    const bool isFallbackToInput = (result == currencyCopy.c_str());
    if (isFallbackToInput) {
        if (!len) GuestFault_nid_no_patch(__func__);
        result = currency;
    }
    if (isChoiceFormat && hostChoice != -1) {
        if (!CopyOut(isChoiceFormat, &hostChoice, sizeof(hostChoice))) GuestFault_nid_no_patch(__func__);
    }
    if (len && result != nullptr) {
        if (!CopyOut(len, &hostLen, sizeof(hostLen))) GuestFault_nid_no_patch(__func__);
    }
    WriteStatus(ec, incoming, outgoing, __func__);
    return result;
}

double APS5_VABI ucurr_getRoundingIncrement_nid_postfix(const char16_t* currency, std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0.0;
    std::u16string currencyCopy;
    if (currency) currencyCopy = ReadGuestU16String(currency, __func__);
    std::int32_t outgoing = incoming;
    const double inc = Icu::CurrencyBackend::GetRoundingIncrement(
        currency ? currencyCopy.c_str() : nullptr, &outgoing);
    WriteStatus(ec, incoming, outgoing, __func__);
    return inc;
}

double APS5_VABI ucurr_getRoundingIncrementForUsage_nid_postfix(const char16_t* currency, std::int32_t usage,
                                                                std::int32_t* ec) {
    const std::int32_t incoming = ReadStatus(ec, __func__);
    if (incoming > 0) return 0.0;
    std::u16string currencyCopy;
    if (currency) currencyCopy = ReadGuestU16String(currency, __func__);
    std::int32_t outgoing = incoming;
    const double inc = Icu::CurrencyBackend::GetRoundingIncrementForUsage(
        currency ? currencyCopy.c_str() : nullptr, usage, &outgoing);
    WriteStatus(ec, incoming, outgoing, __func__);
    return inc;
}

std::int8_t APS5_VABI ucurr_isAvailable_nid_postfix(const char16_t* isoCode, double from, double to,
                                                    std::int32_t* errorCode) {
    const std::int32_t incoming = ReadStatus(errorCode, __func__);
    if (incoming > 0) return 0;
    std::u16string isoCopy;
    if (isoCode) isoCopy = ReadGuestU16String(isoCode, __func__);
    std::int32_t outgoing = incoming;
    const bool available = Icu::CurrencyBackend::IsAvailable(
        isoCode ? isoCopy.c_str() : nullptr, from, to, &outgoing);
    WriteStatus(errorCode, incoming, outgoing, __func__);
    return available ? 1 : 0;
}

UEnumeration* APS5_VABI ucurr_openISOCurrencies(std::uint32_t currType, std::int32_t* pErrorCode) {
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (incoming > 0) return nullptr;
    std::int32_t outgoing = incoming;
    UEnumeration* result = Icu::CurrencyBackend::OpenISOCurrencies(currType, &outgoing, __func__);
    try {
        WriteStatus(pErrorCode, incoming, outgoing, __func__);
    } catch (...) {
        if (result) uenum_close_nid_postfix(result);
        throw;
    }
    return result;
}

const void* APS5_VABI ucurr_register_nid_postfix(const char16_t* isoCode, const char* locale, std::int32_t* status) {
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::u16string isoCopy;
    if (isoCode) isoCopy = ReadGuestU16String(isoCode, __func__);
    if (!isoCode || isoCopy.size() != 3) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    std::string localeCopy;
    const char* resolvedLocale = nullptr;
    if (locale) {
        localeCopy = ReadGuestCString(locale, __func__);
        resolvedLocale = localeCopy.c_str();
    } else {
        resolvedLocale = Icu::DefaultLocaleName();
    }
    std::int32_t outgoing = incoming;
    RegisteredKeyGuard guard;
    {
        std::unique_lock lock(Icu::CurrencyBackend::RegistryMutex());
        guard.nativeKey = Icu::CurrencyBackend::Register(isoCopy.c_str(), resolvedLocale, &outgoing);
        if (guard.nativeKey) {
            try {
                if (g_nextRegistrationToken == 0) ++g_nextRegistrationToken;
                const void* guestKey = reinterpret_cast<const void*>(g_nextRegistrationToken++);
                g_registeredKeys.emplace(guestKey, guard.nativeKey);
                guard.guestKey = guestKey;
                guard.inserted = true;
            } catch (...) {
                std::int32_t cleanupStatus = 0;
                Icu::CurrencyBackend::Unregister(guard.nativeKey, &cleanupStatus);
                guard.nativeKey = nullptr;
                throw;
            }
        }
    }
    WriteStatus(status, incoming, outgoing, __func__);
    const void* result = guard.guestKey;
    guard.nativeKey = nullptr;
    return result;
}

std::int8_t APS5_VABI ucurr_unregister_nid_postfix(const void* key, std::int32_t* status) {
    if (!status) return 0;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0 || !key) return 0;
    std::int32_t outgoing = incoming;
    bool ok = false;
    {
        std::unique_lock lock(Icu::CurrencyBackend::RegistryMutex());
        const auto it = g_registeredKeys.find(key);
        if (it == g_registeredKeys.end()) return 0;
        const void* nativeKey = it->second;
        g_registeredKeys.erase(it);
        ok = Icu::CurrencyBackend::Unregister(nativeKey, &outgoing);
    }
    WriteStatus(status, incoming, outgoing, __func__);
    return ok ? 1 : 0;
}

}
