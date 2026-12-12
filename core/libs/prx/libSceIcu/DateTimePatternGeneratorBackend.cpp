#include "prx/libSceIcu/DateTimePatternGeneratorBackend.hpp"
#include "unicode/udatpg.h"
#include <cstdint>

namespace Icu::DateTimePatternGeneratorBackend {

void* Open(const char* locale, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UDateTimePatternGenerator* generator = udatpg_open(locale, &local);
    *status = static_cast<std::int32_t>(local);
    return generator;
}

void Close(void* generator) {
    udatpg_close(static_cast<UDateTimePatternGenerator*>(generator));
}

std::int32_t GetBestPattern(void* generator, const char16_t* skeleton, std::int32_t length,
                            char16_t* bestPattern, std::int32_t capacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t result = udatpg_getBestPattern(
        static_cast<UDateTimePatternGenerator*>(generator), skeleton, length, bestPattern, capacity, &local);
    *status = static_cast<std::int32_t>(local);
    return result;
}

std::int32_t GetBestPatternWithOptions(void* generator, const char16_t* skeleton, std::int32_t length,
                                       std::int32_t options, char16_t* bestPattern, std::int32_t capacity,
                                       std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t result = udatpg_getBestPatternWithOptions(
        static_cast<UDateTimePatternGenerator*>(generator),
        skeleton,
        length,
        static_cast<UDateTimePatternMatchOptions>(options),
        bestPattern,
        capacity,
        &local);
    *status = static_cast<std::int32_t>(local);
    return result;
}

std::int32_t GetFieldDisplayName(const void* generator, std::int32_t field, std::int32_t width,
                                 char16_t* fieldName, std::int32_t capacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    if (U_FAILURE(local)) return -1;
    if (field < 0 || field >= UDATPG_FIELD_COUNT || width < UDATPG_WIDE || width > UDATPG_NARROW) {
        *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        return -1;
    }
    const std::int32_t result = udatpg_getFieldDisplayName(
        static_cast<const UDateTimePatternGenerator*>(generator),
        static_cast<UDateTimePatternField>(field),
        static_cast<UDateTimePGDisplayWidth>(width),
        fieldName,
        capacity,
        &local);
    *status = static_cast<std::int32_t>(local);
    return result;
}

std::int32_t GetSkeleton(void* generator, const char16_t* pattern, std::int32_t length,
                         char16_t* skeleton, std::int32_t capacity, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t result = udatpg_getSkeleton(
        static_cast<UDateTimePatternGenerator*>(generator), pattern, length, skeleton, capacity, &local);
    *status = static_cast<std::int32_t>(local);
    return result;
}

}
