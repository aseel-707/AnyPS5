#pragma once
#include <cstdint>

namespace Icu::NumberFormatterBackend {

void* OpenForSkeletonAndLocale(const char16_t* skeleton, std::int32_t skeletonLength, const char* locale,
                               std::int32_t* status);
void Close(void* formatter);
void* OpenResult(std::int32_t* status);
void CloseResult(void* result);
void FormatDouble(const void* formatter, double value, void* result, std::int32_t* status);
void FormatDecimal(const void* formatter, const char* value, std::int32_t valueLength, void* result,
                   std::int32_t* status);
std::int32_t ResultToString(const void* result, char16_t* buffer, std::int32_t bufferCapacity, std::int32_t* status);
void ResultGetAllFieldPositions(const void* result, void* fpositer, std::int32_t* status);

}
