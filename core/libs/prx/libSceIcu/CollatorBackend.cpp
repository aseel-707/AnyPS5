#include "prx/libSceIcu/CollatorBackend.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ucol.h"
#include "unicode/uiter.h"
#include <cstdint>

namespace Icu::CollatorBackend {

namespace {

using HostCharIterator = ::UCharIterator;
using HostCharIteratorOrigin = ::UCharIteratorOrigin;

template<typename Fn>
Fn RequireCallback(Fn fn) {
    if (!fn || !GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(fn))) {
        GuestFault_nid_no_patch("ucol_strcollIter_nid_postfix");
    }
    return fn;
}

GuestIteratorBridge* BridgeOf(HostCharIterator* iter) {
    return static_cast<GuestIteratorBridge*>(const_cast<void*>(iter->context));
}

const GuestIteratorBridge* BridgeOf(const HostCharIterator* iter) {
    return static_cast<const GuestIteratorBridge*>(iter->context);
}

std::int32_t U_CALLCONV BridgeGetIndex(HostCharIterator* iter, HostCharIteratorOrigin origin) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->getIndex)(bridge->guest, static_cast<std::int32_t>(origin));
}

std::int32_t U_CALLCONV BridgeMove(HostCharIterator* iter, std::int32_t delta, HostCharIteratorOrigin origin) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->move)(bridge->guest, delta, static_cast<std::int32_t>(origin));
}

UBool U_CALLCONV BridgeHasNext(HostCharIterator* iter) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->hasNext)(bridge->guest) != 0;
}

UBool U_CALLCONV BridgeHasPrevious(HostCharIterator* iter) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->hasPrevious)(bridge->guest) != 0;
}

std::int32_t U_CALLCONV BridgeCurrent(HostCharIterator* iter) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->current)(bridge->guest);
}

std::int32_t U_CALLCONV BridgeNext(HostCharIterator* iter) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->next)(bridge->guest);
}

std::int32_t U_CALLCONV BridgePrevious(HostCharIterator* iter) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->previous)(bridge->guest);
}

std::int32_t U_CALLCONV BridgeReserved(HostCharIterator* iter, std::int32_t something) {
    auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->reservedFn)(bridge->guest, something);
}

std::uint32_t U_CALLCONV BridgeGetState(const HostCharIterator* iter) {
    const auto* bridge = BridgeOf(iter);
    return RequireCallback(bridge->getState)(bridge->guest);
}

void U_CALLCONV BridgeSetState(HostCharIterator* iter, std::uint32_t state, UErrorCode* status) {
    auto* bridge = BridgeOf(iter);
    std::int32_t localStatus = status ? static_cast<std::int32_t>(*status) : 0;
    RequireCallback(bridge->setState)(bridge->guest, state, status ? &localStatus : nullptr);
    if (status) *status = static_cast<UErrorCode>(localStatus);
}

HostCharIterator MakeHostIterator(GuestIteratorBridge* bridge) {
    HostCharIterator host{};
    host.context = bridge;
    host.length = bridge->length;
    host.start = bridge->start;
    host.index = bridge->index;
    host.limit = bridge->limit;
    host.reservedField = bridge->reservedField;
    host.getIndex = BridgeGetIndex;
    host.move = BridgeMove;
    host.hasNext = BridgeHasNext;
    host.hasPrevious = BridgeHasPrevious;
    host.current = BridgeCurrent;
    host.next = BridgeNext;
    host.previous = BridgePrevious;
    host.reservedFn = BridgeReserved;
    host.getState = BridgeGetState;
    host.setState = BridgeSetState;
    return host;
}

} // namespace

void* Open(const char* locale, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UCollator* coll = ucol_open(locale, &local);
    *status = static_cast<std::int32_t>(local);
    return coll;
}

void Close(void* coll) {
    ucol_close(static_cast<UCollator*>(coll));
}

std::int32_t GetAttribute(const void* coll, std::int32_t attr, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto value = ucol_getAttribute(static_cast<const UCollator*>(coll), static_cast<UColAttribute>(attr), &local);
    *status = static_cast<std::int32_t>(local);
    return static_cast<std::int32_t>(value);
}

void SetAttribute(void* coll, std::int32_t attr, std::int32_t value, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    ucol_setAttribute(static_cast<UCollator*>(coll), static_cast<UColAttribute>(attr),
                      static_cast<UColAttributeValue>(value), &local);
    *status = static_cast<std::int32_t>(local);
}

std::int32_t GetStrength(const void* coll) {
    return static_cast<std::int32_t>(ucol_getStrength(static_cast<const UCollator*>(coll)));
}

void SetStrength(void* coll, std::int32_t strength) {
    ucol_setStrength(static_cast<UCollator*>(coll), static_cast<UCollationStrength>(strength));
}

std::int32_t Strcoll(const void* coll, const char16_t* source, std::int32_t sourceLength,
                     const char16_t* target, std::int32_t targetLength) {
    return static_cast<std::int32_t>(
        ucol_strcoll(static_cast<const UCollator*>(coll), source, sourceLength, target, targetLength));
}

std::int32_t StrcollUTF8(const void* coll, const char* source, std::int32_t sourceLength,
                         const char* target, std::int32_t targetLength, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto result = ucol_strcollUTF8(static_cast<const UCollator*>(coll), source, sourceLength,
                                         target, targetLength, &local);
    *status = static_cast<std::int32_t>(local);
    return static_cast<std::int32_t>(result);
}

std::int32_t StrcollIter(const void* coll, GuestIteratorBridge* source, GuestIteratorBridge* target,
                         std::int32_t* status) {
    auto hostSource = MakeHostIterator(source);
    auto local = static_cast<UErrorCode>(*status);
    if (source->guest == target->guest) {
        const auto result = ucol_strcollIter(static_cast<const UCollator*>(coll), &hostSource, &hostSource, &local);
        *status = static_cast<std::int32_t>(local);
        return static_cast<std::int32_t>(result);
    }
    auto hostTarget = MakeHostIterator(target);
    const auto result = ucol_strcollIter(static_cast<const UCollator*>(coll), &hostSource, &hostTarget, &local);
    *status = static_cast<std::int32_t>(local);
    return static_cast<std::int32_t>(result);
}

std::int32_t GetReorderCodes(const void* coll, std::int32_t* dest, std::int32_t destCapacity,
                             std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const auto count = ucol_getReorderCodes(static_cast<const UCollator*>(coll), dest, destCapacity, &local);
    *status = static_cast<std::int32_t>(local);
    return count;
}

const char16_t* GetRules(const void* coll, std::int32_t* length) {
    return ucol_getRules(static_cast<const UCollator*>(coll), length);
}

USet* GetTailoredSet(const void* coll, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    USet* set = ucol_getTailoredSet(static_cast<const UCollator*>(coll), &local);
    *status = static_cast<std::int32_t>(local);
    return set;
}

void GetContractionsAndExpansions(const void* coll, USet* contractions, USet* expansions,
                                  bool addPrefixes, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    ucol_getContractionsAndExpansions(static_cast<const UCollator*>(coll), contractions, expansions,
                                      addPrefixes ? 1 : 0, &local);
    *status = static_cast<std::int32_t>(local);
}

UEnumeration* GetKeywordValues(const char* keyword, std::int32_t* status, const char* caller) {
    return Icu::OpenHostEnumeration(
        status,
        [keyword](UErrorCode* local) { return ucol_getKeywordValues(keyword, local); },
        caller);
}

UEnumeration* GetKeywordValuesForLocale(const char* key, const char* locale, bool commonlyUsed,
                                        std::int32_t* status, const char* caller) {
    return Icu::OpenHostEnumeration(
        status,
        [key, locale, commonlyUsed](UErrorCode* local) {
            return ucol_getKeywordValuesForLocale(key, locale, commonlyUsed ? 1 : 0, local);
        },
        caller);
}

} // namespace Icu::CollatorBackend
