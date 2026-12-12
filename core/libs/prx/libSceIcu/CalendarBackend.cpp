#include "prx/libSceIcu/CalendarBackend.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "unicode/ucal.h"
#include <cstdint>

namespace Icu::CalendarBackend {

void* Open(const char16_t* zoneId, std::int32_t length, const char* locale, std::int32_t calendarType,
           std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UCalendar* cal = ucal_open(zoneId, length, locale, static_cast<UCalendarType>(calendarType), &local);
    *status = static_cast<std::int32_t>(local);
    return cal;
}

void Close(void* cal) {
    ucal_close(static_cast<UCalendar*>(cal));
}

void* Clone(const void* cal, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UCalendar* cloned = ucal_clone(static_cast<const UCalendar*>(cal), &local);
    *status = static_cast<std::int32_t>(local);
    return cloned;
}

std::int32_t Get(const void* cal, std::int32_t field, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t value = ucal_get(static_cast<const UCalendar*>(cal), static_cast<UCalendarDateFields>(field),
                                        &local);
    *status = static_cast<std::int32_t>(local);
    return value;
}

std::int32_t GetAttribute(const void* cal, std::int32_t attr) {
    return ucal_getAttribute(static_cast<const UCalendar*>(cal), static_cast<UCalendarAttribute>(attr));
}

std::int32_t GetCanonicalTimeZoneID(const char16_t* id, std::int32_t len, char16_t* result, std::int32_t resultCapacity,
                                    std::int8_t* isSystemID, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UBool hostIsSystemID = false;
    const std::int32_t outLen = ucal_getCanonicalTimeZoneID(id, len, result, resultCapacity,
                                                            isSystemID ? &hostIsSystemID : nullptr, &local);
    if (isSystemID) *isSystemID = hostIsSystemID ? 1 : 0;
    *status = static_cast<std::int32_t>(local);
    return outLen;
}

std::int32_t GetDayOfWeekType(const void* cal, std::int32_t dayOfWeek, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto type = ucal_getDayOfWeekType(static_cast<const UCalendar*>(cal),
                                            static_cast<UCalendarDaysOfWeek>(dayOfWeek), &local);
    *status = static_cast<std::int32_t>(local);
    return static_cast<std::int32_t>(type);
}

std::int32_t GetDefaultTimeZone(char16_t* result, std::int32_t resultCapacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t outLen = ucal_getDefaultTimeZone(result, resultCapacity, &local);
    *status = static_cast<std::int32_t>(local);
    return outLen;
}

UEnumeration* GetKeywordValuesForLocale(const char* key, const char* locale, std::int8_t commonlyUsed,
                                        std::int32_t* status) {
    return Icu::OpenHostEnumeration(
        status,
        [key, locale, commonlyUsed](UErrorCode* local) -> UEnumeration* {
            return ucal_getKeywordValuesForLocale(key, locale, commonlyUsed != 0, local);
        },
        "ucal_getKeywordValuesForLocale_nid_postfix");
}

std::int32_t GetTimeZoneDisplayName(const void* cal, std::int32_t displayNameType, const char* locale, char16_t* result,
                                    std::int32_t resultLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t outLen = ucal_getTimeZoneDisplayName(
        static_cast<const UCalendar*>(cal), static_cast<UCalendarDisplayNameType>(displayNameType), locale, result,
        resultLength, &local);
    *status = static_cast<std::int32_t>(local);
    return outLen;
}

UEnumeration* OpenTimeZoneIDEnumeration(std::int32_t zoneType, const char* region, const std::int32_t* rawOffset,
                                        std::int32_t* status) {
    return Icu::OpenHostEnumeration(
        status,
        [zoneType, region, rawOffset](UErrorCode* local) -> UEnumeration* {
            return ucal_openTimeZoneIDEnumeration(static_cast<USystemTimeZoneType>(zoneType), region, rawOffset, local);
        },
        "ucal_openTimeZoneIDEnumeration_nid_postfix");
}

UEnumeration* OpenTimeZones(std::int32_t* status) {
    return Icu::OpenHostEnumeration(
        status,
        [](UErrorCode* local) -> UEnumeration* { return ucal_openTimeZones(local); },
        "ucal_openTimeZones_nid_postfix");
}

void SetGregorianChange(void* cal, double date, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    ucal_setGregorianChange(static_cast<UCalendar*>(cal), date, &local);
    *status = static_cast<std::int32_t>(local);
}

void SetMillis(void* cal, double dateTime, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    ucal_setMillis(static_cast<UCalendar*>(cal), dateTime, &local);
    *status = static_cast<std::int32_t>(local);
}

}
