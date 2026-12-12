#pragma once
#include <cstdint>

namespace Icu::DateFormatBackend {

struct FieldPositionData {
    std::int32_t field;
    std::int32_t beginIndex;
    std::int32_t endIndex;
};

void* Open(std::int32_t timeStyle, std::int32_t dateStyle, const char* locale, const char16_t* tzID,
           std::int32_t tzIDLength, const char16_t* pattern, std::int32_t patternLength, std::int32_t* status);
void Close(void* fmt);
std::int32_t CountSymbols(const void* fmt, std::int32_t type);
std::int32_t Format(const void* fmt, double dateToFormat, char16_t* result, std::int32_t resultLength,
                    FieldPositionData* position, std::int32_t* status);
std::int32_t FormatForFields(const void* fmt, double dateToFormat, char16_t* result, std::int32_t resultLength,
                             void* fpositer, std::int32_t* status);
const void* GetCalendar(const void* fmt);
std::int32_t GetSymbols(const void* fmt, std::int32_t type, std::int32_t index, char16_t* result,
                        std::int32_t resultLength, std::int32_t* status);
std::int32_t ToPattern(const void* fmt, std::int8_t localized, char16_t* result, std::int32_t resultLength,
                       std::int32_t* status);

}
