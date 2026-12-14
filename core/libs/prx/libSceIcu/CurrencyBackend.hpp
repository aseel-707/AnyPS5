#pragma once
#include <cstdint>
#include <shared_mutex>

struct UEnumeration;

namespace Icu::CurrencyBackend {

std::shared_mutex& RegistryMutex();
std::int32_t ForLocale(const char* locale, char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec);
std::int32_t ForLocaleAndDate(const char* locale, double date, std::int32_t index,
                              char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec, const char* caller);
std::int32_t CountCurrencies(const char* locale, double date, std::int32_t* ec, const char* caller);
const char16_t* GetName(const char16_t* currency, const char* locale, std::int32_t nameStyle,
                        std::int8_t* isChoiceFormat, std::int32_t* len, std::int32_t* ec);
const char16_t* GetPluralName(const char16_t* currency, const char* locale, std::int8_t* isChoiceFormat,
                              const char* pluralCount, std::int32_t* len, std::int32_t* ec);
std::int32_t GetDefaultFractionDigits(const char16_t* currency, std::int32_t* ec);
std::int32_t GetDefaultFractionDigitsForUsage(const char16_t* currency, std::int32_t usage, std::int32_t* ec);
double GetRoundingIncrement(const char16_t* currency, std::int32_t* ec);
double GetRoundingIncrementForUsage(const char16_t* currency, std::int32_t usage, std::int32_t* ec);
std::int32_t GetNumericCode(const char16_t* currency);
bool IsAvailable(const char16_t* isoCode, double from, double to, std::int32_t* errorCode);
UEnumeration* OpenISOCurrencies(std::uint32_t currType, std::int32_t* pErrorCode, const char* caller);
UEnumeration* GetKeywordValuesForLocale(const char* key, const char* locale, bool commonlyUsed,
                                        std::int32_t* status, const char* caller);
const void* Register(const char16_t* isoCode, const char* locale, std::int32_t* status);
bool Unregister(const void* key, std::int32_t* status);

} // namespace Icu::CurrencyBackend
