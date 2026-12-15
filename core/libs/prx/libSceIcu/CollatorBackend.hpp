#pragma once
#include <cstdint>
#include <exception>

struct UEnumeration;
struct USet;

namespace Icu::CollatorBackend {

struct GuestIteratorOps {
    std::int32_t (*getIndex)(void* state, std::int32_t origin);
    std::int32_t (*move)(void* state, std::int32_t delta, std::int32_t origin);
    std::int8_t (*hasNext)(void* state);
    std::int8_t (*hasPrevious)(void* state);
    std::int32_t (*current)(void* state);
    std::int32_t (*next)(void* state);
    std::int32_t (*previous)(void* state);
    std::int32_t (*reservedFn)(void* state, std::int32_t something);
    std::uint32_t (*getState)(void* state);
    void (*setState)(void* state, std::uint32_t stateValue, std::int32_t* status);
};

struct GuestIteratorBridge {
    const void* guest;
    void* state;
    const GuestIteratorOps* ops;
    std::int32_t length;
    std::int32_t start;
    std::int32_t index;
    std::int32_t limit;
    std::int32_t reservedField;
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
