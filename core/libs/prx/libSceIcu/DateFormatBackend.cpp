#include "prx/libSceIcu/DateFormatBackend.hpp"
#include "unicode/udat.h"
#include <cstdint>
#include <cstring>

namespace Icu::DateFormatBackend {

static_assert(sizeof(FieldPositionData) == sizeof(UFieldPosition));

void* Open(std::int32_t timeStyle, std::int32_t dateStyle, const char* locale, const char16_t* tzID,
           std::int32_t tzIDLength, const char16_t* pattern, std::int32_t patternLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UDateFormat* fmt = udat_open(static_cast<UDateFormatStyle>(timeStyle), static_cast<UDateFormatStyle>(dateStyle),
                                 locale, tzID, tzIDLength, pattern, patternLength, &local);
    *status = static_cast<std::int32_t>(local);
    return fmt;
}

void Close(void* fmt) {
    udat_close(static_cast<UDateFormat*>(fmt));
}

std::int32_t CountSymbols(const void* fmt, std::int32_t type) {
    return udat_countSymbols(static_cast<const UDateFormat*>(fmt), static_cast<UDateFormatSymbolType>(type));
}

std::int32_t Format(const void* fmt, double dateToFormat, char16_t* result, std::int32_t resultLength,
                    FieldPositionData* position, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UFieldPosition hostPos{};
    UFieldPosition* posPtr = nullptr;
    if (position) {
        std::memcpy(&hostPos, position, sizeof(hostPos));
        posPtr = &hostPos;
    }
    const std::int32_t len = udat_format(static_cast<const UDateFormat*>(fmt), dateToFormat, result, resultLength,
                                         posPtr, &local);
    if (position) {
        std::memcpy(position, &hostPos, sizeof(hostPos));
    }
    *status = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t FormatForFields(const void* fmt, double dateToFormat, char16_t* result, std::int32_t resultLength,
                             void* fpositer, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t len = udat_formatForFields(static_cast<const UDateFormat*>(fmt), dateToFormat, result,
                                                  resultLength, static_cast<UFieldPositionIterator*>(fpositer), &local);
    *status = static_cast<std::int32_t>(local);
    return len;
}

const void* GetCalendar(const void* fmt) {
    return udat_getCalendar(static_cast<const UDateFormat*>(fmt));
}

std::int32_t GetSymbols(const void* fmt, std::int32_t type, std::int32_t index, char16_t* result,
                        std::int32_t resultLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t len = udat_getSymbols(static_cast<const UDateFormat*>(fmt),
                                             static_cast<UDateFormatSymbolType>(type), index, result, resultLength,
                                             &local);
    *status = static_cast<std::int32_t>(local);
    return len;
}

std::int32_t ToPattern(const void* fmt, std::int8_t localized, char16_t* result, std::int32_t resultLength,
                       std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t len = udat_toPattern(static_cast<const UDateFormat*>(fmt), localized != 0, result, resultLength,
                                            &local);
    *status = static_cast<std::int32_t>(local);
    return len;
}

}
