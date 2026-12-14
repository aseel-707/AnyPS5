#include "prx/libSceIcu/StringSearchBackend.hpp"
#include "prx/libSceIcu/BreakIteratorBackend.hpp"
#include "unicode/ubrk.h"
#include "unicode/usearch.h"
#include <cstdint>

namespace Icu::StringSearchBackend {

void* Open(const char16_t* pattern, std::int32_t patternLength, const char16_t* text, std::int32_t textLength,
           const char* locale, void* breakIterator, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    UStringSearch* search = usearch_open(pattern, patternLength, text, textLength, locale,
                                         static_cast<UBreakIterator*>(breakIterator), &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
    return search;
}

void Close(void* search) {
    usearch_close(static_cast<UStringSearch*>(search));
}

void* GetCollator(const void* search) {
    return usearch_getCollator(static_cast<const UStringSearch*>(search));
}

std::int32_t GetMatchedLength(const void* search) {
    return usearch_getMatchedLength(static_cast<const UStringSearch*>(search));
}

std::int32_t Next(void* search, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t pos = usearch_next(static_cast<UStringSearch*>(search), &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
    return pos;
}

void Reset(void* search) {
    BreakIteratorBackend::FaultScope faultScope;
    usearch_reset(static_cast<UStringSearch*>(search));
    faultScope.ThrowIfPending();
}

void SetAttribute(void* search, std::int32_t attribute, std::int32_t value, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    usearch_setAttribute(static_cast<UStringSearch*>(search), static_cast<USearchAttribute>(attribute),
                         static_cast<USearchAttributeValue>(value), &local);
    *status = static_cast<std::int32_t>(local);
}

void SetBreakIterator(void* search, void* breakIterator, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    usearch_setBreakIterator(static_cast<UStringSearch*>(search), static_cast<UBreakIterator*>(breakIterator),
                             &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
}

void SetOffset(void* search, std::int32_t position, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    usearch_setOffset(static_cast<UStringSearch*>(search), position, &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
}

void SetPattern(void* search, const char16_t* pattern, std::int32_t patternLength, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    usearch_setPattern(static_cast<UStringSearch*>(search), pattern, patternLength, &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
}

void SetText(void* search, const char16_t* text, std::int32_t textLength, std::int32_t* status) {
    BreakIteratorBackend::FaultScope faultScope;
    auto local = static_cast<UErrorCode>(*status);
    usearch_setText(static_cast<UStringSearch*>(search), text, textLength, &local);
    *status = static_cast<std::int32_t>(local);
    faultScope.ThrowIfPending();
}

}
