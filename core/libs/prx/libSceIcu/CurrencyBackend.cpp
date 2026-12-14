#include "prx/libSceIcu/CurrencyBackend.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "prx/libc/include/General.hpp"
#include "charstr.h"
#include "ulocimp.h"
#include "unicode/ucurr.h"
#include "unicode/ures.h"
#include "ureslocs.h"
#include <cstdint>
#include <cstring>
#include <shared_mutex>

namespace Icu::CurrencyBackend {

std::shared_mutex& RegistryMutex() {
    static std::shared_mutex mutex;
    return mutex;
}

namespace {

double DecodeCurrencyDate(const std::int32_t* dateArray) noexcept {
    std::int64_t date64 = static_cast<std::int64_t>(static_cast<std::uint64_t>(dateArray[0]) << 32);
    date64 |= static_cast<std::int64_t>(dateArray[1]) & INT64_C(0x00000000FFFFFFFF);
    return static_cast<double>(date64);
}

void GuardCurrencyMapDates(const char* locale, double date, std::int32_t targetIndex, bool forDateLookup,
                           const char* caller) {
    UErrorCode regionStatus = U_ZERO_ERROR;
    icu::CharString id = ulocimp_getRegionForSupplementalData(locale, false, regionStatus);
    if (U_FAILURE(regionStatus) || id.isEmpty()) return;
    if (char* delim = std::strchr(id.data(), '_')) {
        id.truncate(static_cast<std::int32_t>(delim - id.data()));
    }
    UErrorCode localStatus = U_ZERO_ERROR;
    icu::LocalUResourceBundlePointer rb(ures_openDirect(U_ICUDATA_CURR, "supplementalData", &localStatus));
    if (U_FAILURE(localStatus)) return;
    icu::LocalUResourceBundlePointer cm(ures_getByKey(rb.getAlias(), "CurrencyMap", nullptr, &localStatus));
    if (U_FAILURE(localStatus)) return;
    icu::LocalUResourceBundlePointer countryArray(ures_getByKey(cm.getAlias(), id.data(), nullptr, &localStatus));
    if (U_FAILURE(localStatus)) return;
    const std::int32_t size = ures_getSize(countryArray.getAlias());
    if (forDateLookup && (targetIndex <= 0 || targetIndex > size)) return;
    std::int32_t currIndex = 0;
    for (std::int32_t i = 0; i < size; ++i) {
        UErrorCode entryStatus = U_ZERO_ERROR;
        icu::LocalUResourceBundlePointer currencyRes(ures_getByIndex(countryArray.getAlias(), i, nullptr, &entryStatus));
        if (U_FAILURE(entryStatus)) continue;
        UErrorCode fromStatus = U_ZERO_ERROR;
        std::int32_t fromLength = 0;
        icu::LocalUResourceBundlePointer fromRes(ures_getByKey(currencyRes.getAlias(), "from", nullptr, &fromStatus));
        const std::int32_t* fromArray = U_SUCCESS(fromStatus)
            ? ures_getIntVector(fromRes.getAlias(), &fromLength, &fromStatus)
            : nullptr;
        if (U_FAILURE(fromStatus) || !fromArray || fromLength < 2) {
            NotImplemented_nid_no_patch(caller);
        }
        const double fromDate = DecodeCurrencyDate(fromArray);
        if (ures_getSize(currencyRes.getAlias()) > 2) {
            UErrorCode toStatus = U_ZERO_ERROR;
            std::int32_t toLength = 0;
            icu::LocalUResourceBundlePointer toRes(ures_getByKey(currencyRes.getAlias(), "to", nullptr, &toStatus));
            const std::int32_t* toArray = U_SUCCESS(toStatus)
                ? ures_getIntVector(toRes.getAlias(), &toLength, &toStatus)
                : nullptr;
            if (U_FAILURE(toStatus) || !toArray || toLength < 2) {
                NotImplemented_nid_no_patch(caller);
            }
            const double toDate = DecodeCurrencyDate(toArray);
            if (forDateLookup && fromDate <= date && date < toDate) {
                if (++currIndex == targetIndex) return;
            }
        } else if (forDateLookup && fromDate <= date) {
            if (++currIndex == targetIndex) return;
        }
    }
}

} // namespace

std::int32_t ForLocale(const char* locale, char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec) {
    auto local = static_cast<UErrorCode>(*ec);
    const auto len = ucurr_forLocale(locale, buff, buffCapacity, &local);
    *ec = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t ForLocaleAndDate(const char* locale, double date, std::int32_t index,
                              char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec, const char* caller) {
    auto local = static_cast<UErrorCode>(*ec);
    if (U_SUCCESS(local) && ((buff && buffCapacity) || !buffCapacity)) {
        GuardCurrencyMapDates(locale, date, index, true, caller);
    }
    const auto len = ucurr_forLocaleAndDate(locale, date, index, buff, buffCapacity, &local);
    *ec = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t CountCurrencies(const char* locale, double date, std::int32_t* ec, const char* caller) {
    auto local = static_cast<UErrorCode>(*ec);
    if (U_SUCCESS(local)) GuardCurrencyMapDates(locale, date, 0, false, caller);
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
