#pragma once
#include <cstdint>

namespace Icu::DateTimePatternGeneratorBackend {

void* Open(const char* locale, std::int32_t* status);
void Close(void* generator);
std::int32_t GetBestPattern(void* generator, const char16_t* skeleton, std::int32_t length,
                            char16_t* bestPattern, std::int32_t capacity, std::int32_t* status);
std::int32_t GetBestPatternWithOptions(void* generator, const char16_t* skeleton, std::int32_t length,
                                       std::int32_t options, char16_t* bestPattern, std::int32_t capacity,
                                       std::int32_t* status);
std::int32_t GetFieldDisplayName(const void* generator, std::int32_t field, std::int32_t width,
                                 char16_t* fieldName, std::int32_t capacity, std::int32_t* status);
std::int32_t GetSkeleton(void* generator, const char16_t* pattern, std::int32_t length,
                         char16_t* skeleton, std::int32_t capacity, std::int32_t* status);

}
