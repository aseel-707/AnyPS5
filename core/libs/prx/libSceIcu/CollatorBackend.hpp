#pragma once
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdint>
#include <exception>

struct UEnumeration;
struct USet;

namespace Icu::CollatorBackend {

struct GuestIteratorBridge {
    using GetIndexFn = std::int32_t (APS5_VABI *)(void*, std::int32_t);
    using MoveFn = std::int32_t (APS5_VABI *)(void*, std::int32_t, std::int32_t);
    using HasNextFn = std::int8_t (APS5_VABI *)(void*);
    using HasPreviousFn = std::int8_t (APS5_VABI *)(void*);
    using CurrentFn = std::int32_t (APS5_VABI *)(void*);
    using NextFn = std::int32_t (APS5_VABI *)(void*);
    using PreviousFn = std::int32_t (APS5_VABI *)(void*);
    using ReservedFn = std::int32_t (APS5_VABI *)(void*, std::int32_t);
    using GetStateFn = std::uint32_t (APS5_VABI *)(const void*);
    using SetStateFn = void (APS5_VABI *)(void*, std::uint32_t, std::int32_t*);

    void* guest;
    std::int32_t length;
    std::int32_t start;
    std::int32_t index;
    std::int32_t limit;
    std::int32_t reservedField;
    GetIndexFn getIndex;
    MoveFn move;
    HasNextFn hasNext;
    HasPreviousFn hasPrevious;
    CurrentFn current;
    NextFn next;
    PreviousFn previous;
    ReservedFn reservedFn;
    GetStateFn getState;
    SetStateFn setState;
    std::uint32_t validatedMask = 0;
    std::exception_ptr* pendingException = nullptr;
};

void* Open(const char* locale, std::int32_t* status);
void* Clone(const void* coll, std::int32_t* status);
void Close(void* coll);
std::int32_t GetAttribute(const void* coll, std::int32_t attr, std::int32_t* status);
void SetAttribute(void* coll, std::int32_t attr, std::int32_t value, std::int32_t* status);
std::int32_t GetStrength(const void* coll);
void SetStrength(void* coll, std::int32_t strength);
std::int32_t Strcoll(const void* coll, const char16_t* source, std::int32_t sourceLength,
                     const char16_t* target, std::int32_t targetLength);
std::int32_t StrcollUTF8(const void* coll, const char* source, std::int32_t sourceLength,
                         const char* target, std::int32_t targetLength, std::int32_t* status);
std::int32_t StrcollIter(const void* coll, GuestIteratorBridge* source, GuestIteratorBridge* target,
                         std::int32_t* status);
std::int32_t GetReorderCodes(const void* coll, std::int32_t* dest, std::int32_t destCapacity,
                             std::int32_t* status);
const char16_t* GetRules(const void* coll, std::int32_t* length);
USet* GetTailoredSet(const void* coll, std::int32_t* status);
void GetContractionsAndExpansions(const void* coll, USet* contractions, USet* expansions,
                                  bool addPrefixes, std::int32_t* status);
UEnumeration* GetKeywordValues(const char* keyword, std::int32_t* status, const char* caller);
UEnumeration* GetKeywordValuesForLocale(const char* key, const char* locale, bool commonlyUsed,
                                        std::int32_t* status, const char* caller);

} // namespace Icu::CollatorBackend
