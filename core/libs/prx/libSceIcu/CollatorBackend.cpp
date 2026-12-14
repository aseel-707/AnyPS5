#include "prx/libSceIcu/CollatorBackend.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "unicode/ucol.h"
#include "unicode/uiter.h"
#include "unicode/uniset.h"
#include <cstdint>
#include <exception>

namespace Icu::CollatorBackend {

namespace {

using HostCharIterator = ::UCharIterator;
using HostCharIteratorOrigin = ::UCharIteratorOrigin;

bool IsRepresentableAttribute(std::int32_t attr) noexcept {
    return attr >= UCOL_FRENCH_COLLATION && attr <= UCOL_ATTRIBUTE_COUNT;
}

bool IsRepresentableAttributeValue(std::int32_t value) noexcept {
    return value >= UCOL_DEFAULT && value <= UCOL_ATTRIBUTE_VALUE_COUNT;
}

GuestIteratorBridge* BridgeOf(HostCharIterator* iter) noexcept {
    return static_cast<GuestIteratorBridge*>(const_cast<void*>(iter->context));
}

GuestIteratorBridge* BridgeOf(const HostCharIterator* iter) noexcept {
    return static_cast<GuestIteratorBridge*>(const_cast<void*>(iter->context));
}

bool HasPendingException(const GuestIteratorBridge* bridge) noexcept {
    return bridge->pendingException && *bridge->pendingException;
}

void CaptureException(GuestIteratorBridge* bridge) noexcept {
    if (bridge->pendingException && !*bridge->pendingException) {
        *bridge->pendingException = std::current_exception();
    }
}

std::int32_t U_CALLCONV BridgeGetIndex(HostCharIterator* iter, HostCharIteratorOrigin origin) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->getIndex(bridge->state, static_cast<std::int32_t>(origin));
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

std::int32_t U_CALLCONV BridgeMove(HostCharIterator* iter, std::int32_t delta, HostCharIteratorOrigin origin) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->move(bridge->state, delta, static_cast<std::int32_t>(origin));
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

UBool U_CALLCONV BridgeHasNext(HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return 0;
    try {
        return bridge->ops->hasNext(bridge->state) != 0;
    } catch (...) {
        CaptureException(bridge);
        return 0;
    }
}

UBool U_CALLCONV BridgeHasPrevious(HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return 0;
    try {
        return bridge->ops->hasPrevious(bridge->state) != 0;
    } catch (...) {
        CaptureException(bridge);
        return 0;
    }
}

std::int32_t U_CALLCONV BridgeCurrent(HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->current(bridge->state);
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

std::int32_t U_CALLCONV BridgeNext(HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->next(bridge->state);
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

std::int32_t U_CALLCONV BridgePrevious(HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->previous(bridge->state);
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

std::int32_t U_CALLCONV BridgeReserved(HostCharIterator* iter, std::int32_t something) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return -1;
    try {
        return bridge->ops->reservedFn(bridge->state, something);
    } catch (...) {
        CaptureException(bridge);
        return -1;
    }
}

std::uint32_t U_CALLCONV BridgeGetState(const HostCharIterator* iter) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return 0xffffffffu;
    try {
        return bridge->ops->getState(bridge->state);
    } catch (...) {
        CaptureException(bridge);
        return 0xffffffffu;
    }
}

void U_CALLCONV BridgeSetState(HostCharIterator* iter, std::uint32_t state, UErrorCode* status) noexcept {
    auto* bridge = BridgeOf(iter);
    if (HasPendingException(bridge)) return;
    try {
        std::int32_t localStatus = status ? static_cast<std::int32_t>(*status) : 0;
        bridge->ops->setState(bridge->state, state, status ? &localStatus : nullptr);
        if (status) *status = static_cast<UErrorCode>(localStatus);
    } catch (...) {
        CaptureException(bridge);
    }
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

void* Clone(const void* coll, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UCollator* cloned = ucol_clone(static_cast<const UCollator*>(coll), &local);
    *status = static_cast<std::int32_t>(local);
    return cloned;
}

void Close(void* coll) {
    ucol_close(static_cast<UCollator*>(coll));
}

std::int32_t GetAttribute(const void* coll, std::int32_t attr, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    if (U_SUCCESS(local) && !IsRepresentableAttribute(attr)) {
        *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        return static_cast<std::int32_t>(UCOL_DEFAULT);
    }
    const auto value = ucol_getAttribute(static_cast<const UCollator*>(coll), static_cast<UColAttribute>(attr), &local);
    *status = static_cast<std::int32_t>(local);
    return static_cast<std::int32_t>(value);
}

void SetAttribute(void* coll, std::int32_t attr, std::int32_t value, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    if (U_SUCCESS(local) && (!IsRepresentableAttribute(attr) || !IsRepresentableAttributeValue(value))) {
        *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        return;
    }
    ucol_setAttribute(static_cast<UCollator*>(coll), static_cast<UColAttribute>(attr),
                      static_cast<UColAttributeValue>(value), &local);
    *status = static_cast<std::int32_t>(local);
}

std::int32_t GetStrength(const void* coll) {
    return static_cast<std::int32_t>(ucol_getStrength(static_cast<const UCollator*>(coll)));
}

void SetStrength(void* coll, std::int32_t strength) {
    if (!IsRepresentableAttributeValue(strength)) return;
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
    std::exception_ptr pending;
    source->pendingException = &pending;
    target->pendingException = &pending;
    auto hostSource = MakeHostIterator(source);
    auto local = static_cast<UErrorCode>(*status);
    UCollationResult result = UCOL_EQUAL;
    if (source->guest == target->guest) {
        result = ucol_strcollIter(static_cast<const UCollator*>(coll), &hostSource, &hostSource, &local);
    } else {
        auto hostTarget = MakeHostIterator(target);
        result = ucol_strcollIter(static_cast<const UCollator*>(coll), &hostSource, &hostTarget, &local);
    }
    source->pendingException = nullptr;
    target->pendingException = nullptr;
    if (pending) std::rethrow_exception(pending);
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
    if (U_SUCCESS(local)) {
        const bool contractionsBogus = contractions && icu::UnicodeSet::fromUSet(contractions)->isBogus();
        const bool expansionsBogus = expansions && icu::UnicodeSet::fromUSet(expansions)->isBogus();
        if (contractionsBogus || expansionsBogus) local = U_MEMORY_ALLOCATION_ERROR;
    }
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
