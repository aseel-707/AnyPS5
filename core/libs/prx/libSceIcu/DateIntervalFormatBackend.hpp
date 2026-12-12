#pragma once
#include <cstdint>

namespace Icu::DateIntervalFormatBackend {

void* Open(const char* locale, const char16_t* skeleton, std::int32_t skeletonLength,
           const char16_t* tzId, std::int32_t tzIdLength, std::int32_t* status);
void Close(void* formatter);
void* OpenResult(std::int32_t* status);
void CloseResult(void* result);
const void* ResultAsValue(const void* result, std::int32_t* status);
void FormatToResult(const void* formatter, double fromDate, double toDate, void* result, std::int32_t* status);

}
