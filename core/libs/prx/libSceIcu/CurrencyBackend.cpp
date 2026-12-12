#include "prx/libSceIcu/CurrencyBackend.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "unicode/ucurr.h"
#include <cstdint>

namespace Icu::CurrencyBackend {

std::int32_t ForLocale(const char* locale, char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto len = ucurr_forLocale(locale, buff, buffCapacity, &local);
    *ec = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t ForLocaleAndDate(const char* locale, double date, std::int32_t index,
                              char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto len = ucurr_forLocaleAndDate(locale, date, index, buff, buffCapacity, &local);
    *ec = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t CountCurrencies(const char* locale, double date, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto count = ucurr_countCurrencies(locale, date, &local);
    *ec = static_cast<std::int32_t>(local);
    return count;
}

const char16_t* GetName(const char16_t* currency, const char* locale, std::int32_t nameStyle,
                        std::int8_t* isChoiceFormat, std::int32_t* len, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    UBool choice = -1;
    const auto* result = ucurr_getName(currency, locale, static_cast<UCurrNameStyle>(nameStyle),
                                       isChoiceFormat ? &choice : nullptr, len, &local);
    if (isChoiceFormat && choice != -1) *isChoiceFormat = choice ? 1 : 0;
    *ec = static_cast<std::int32_t>(local);
    return result;
}

const char16_t* GetPluralName(const char16_t* currency, const char* locale, std::int8_t* isChoiceFormat,
                              const char* pluralCount, std::int32_t* len, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    UBool choice = -1;
    const auto* result = ucurr_getPluralName(currency, locale, isChoiceFormat ? &choice : nullptr,
                                             pluralCount, len, &local);
    if (isChoiceFormat && choice != -1) *isChoiceFormat = choice ? 1 : 0;
    *ec = static_cast<std::int32_t>(local);
    return result;
}

std::int32_t GetDefaultFractionDigits(const char16_t* currency, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto digits = ucurr_getDefaultFractionDigits(currency, &local);
    *ec = static_cast<std::int32_t>(local);
    return digits;
}

std::int32_t GetDefaultFractionDigitsForUsage(const char16_t* currency, std::int32_t usage, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto digits = ucurr_getDefaultFractionDigitsForUsage(currency, static_cast<UCurrencyUsage>(usage), &local);
    *ec = static_cast<std::int32_t>(local);
    return digits;
}

double GetRoundingIncrement(const char16_t* currency, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto inc = ucurr_getRoundingIncrement(currency, &local);
    *ec = static_cast<std::int32_t>(local);
    return inc;
}

double GetRoundingIncrementForUsage(const char16_t* currency, std::int32_t usage, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto inc = ucurr_getRoundingIncrementForUsage(currency, static_cast<UCurrencyUsage>(usage), &local);
    *ec = static_cast<std::int32_t>(local);
    return inc;
}

std::int32_t GetNumericCode(const char16_t* currency) {
    return ucurr_getNumericCode(currency);
}

bool IsAvailable(const char16_t* isoCode, double from, double to, std::int32_t* errorCode) {
    auto local = static_cast<UErrorCode>(*errorCode);
    const auto available = ucurr_isAvailable(isoCode, from, to, &local);
    *errorCode = static_cast<std::int32_t>(local);
    return available != 0;
}

UEnumeration* OpenISOCurrencies(std::uint32_t currType, std::int32_t* pErrorCode, const char* caller) {
    return Icu::OpenHostEnumeration(
        pErrorCode,
        [currType](UErrorCode* local) { return ucurr_openISOCurrencies(currType, local); },
        caller);
}

UEnumeration* GetKeywordValuesForLocale(const char* key, const char* locale, bool commonlyUsed,
                                        std::int32_t* status, const char* caller) {
    return Icu::OpenHostEnumeration(
        status,
        [key, locale, commonlyUsed](UErrorCode* local) {
            return ucurr_getKeywordValuesForLocale(key, locale, commonlyUsed ? 1 : 0, local);
        },
        caller);
}

const void* Register(const char16_t* isoCode, const char* locale, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto key = ucurr_register(isoCode, locale, &local);
    *status = static_cast<std::int32_t>(local);
    return key;
}

bool Unregister(const void* key, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto ok = ucurr_unregister(key, &local);
    *status = static_cast<std::int32_t>(local);
    return ok != 0;
}

} // namespace Icu::CurrencyBackend
