#pragma once
#include <cstdint>

namespace Icu::BreakIteratorBackend {

struct ParseErrorData {
    std::int32_t line;
    std::int32_t offset;
    char16_t preContext[16];
    char16_t postContext[16];
};

void* Open(std::int32_t type, const char* locale, const char16_t* text, std::int32_t textLength, std::int32_t* status);
void* OpenRules(const char16_t* rules, std::int32_t rulesLength, const char16_t* text, std::int32_t textLength,
                ParseErrorData* parseError, std::int32_t* status);
void* OpenBinaryRules(const std::uint8_t* binaryRules, std::int32_t rulesLength, const char16_t* text,
                      std::int32_t textLength, std::int32_t* status);
void* SafeClone(const void* bi, std::int32_t* bufferSize, std::int32_t* status);
void Close(void* bi);
void SetText(void* bi, const char16_t* text, std::int32_t textLength, std::int32_t* status);
bool UsesTextBuffer(const void* bi, const char16_t* text);
void SetUText(void* bi, void* guestUText, std::int32_t* status, const char* caller);
void RefreshUText(void* bi, void* guestUText, std::int32_t* status, const char* caller);
std::int32_t Current(const void* bi);
std::int32_t Next(void* bi);
std::int32_t Previous(void* bi);
std::int32_t First(void* bi);
std::int32_t Last(void* bi);
std::int32_t Preceding(void* bi, std::int32_t offset);
std::int32_t Following(void* bi, std::int32_t offset);
std::int8_t IsBoundary(void* bi, std::int32_t offset);
std::int32_t GetRuleStatus(void* bi);
std::int32_t GetRuleStatusVec(void* bi, std::int32_t* fillInVec, std::int32_t capacity, std::int32_t* status);
const char* GetLocaleByType(const void* bi, std::int32_t type, std::int32_t* status);
std::int32_t GetBinaryRules(void* bi, std::uint8_t* binaryRules, std::int32_t rulesCapacity, std::int32_t* status);
std::int32_t CountAvailable();
const char* GetAvailable(std::int32_t index);

}
