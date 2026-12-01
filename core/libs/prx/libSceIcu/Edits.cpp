// Derived from icu4c/source/common/edits.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): Edits and Edits::Iterator.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/edits.cpp
//
// The upstream file's notice, verbatim:
//   © 2017 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
// SPDX-License-Identifier: Unicode-DFS-2016

#include "prx/libSceIcu/Edits.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utypes.h"
#include <climits>
#include <cstdint>
#include <cstring>

namespace {

constexpr std::int32_t MaxUnchangedLength = 0x1000;
constexpr std::int32_t MaxUnchanged = MaxUnchangedLength - 1;
constexpr std::int32_t MaxShortChangeOldLength = 6;
constexpr std::int32_t MaxShortChangeNewLength = 7;
constexpr std::int32_t ShortChangeNumMask = 0x1ff;
constexpr std::int32_t MaxShortChange = 0x6fff;
constexpr std::int32_t LengthIn1Trail = 61;
constexpr std::int32_t LengthIn2Trail = 62;
constexpr std::int32_t GrownCapacity = 2000;

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

std::int32_t LastUnit(const Icu::Edits* edits) {
    return edits->length > 0 ? edits->array[edits->length - 1] : 0xffff;
}

void SetLastUnit(Icu::Edits* edits, std::int32_t last) {
    edits->array[edits->length - 1] = static_cast<std::uint16_t>(last);
}

bool Failed(std::int32_t errorCode) {
    return errorCode > U_ZERO_ERROR;
}

struct OptionalEditsCopy {
    Icu::Edits value{};
    bool active = false;

    const Icu::Edits* Copy(const Icu::Edits* source) {
        value.array = value.stackArray;
        value.capacity = Icu::EditsStackCapacity;
        value.length = 0;
        value.delta = 0;
        value.numChanges = 0;
        value.errorCode = U_ZERO_ERROR;
        active = true;
        _ZN6icu_685EditsaSERKS0__nid_postfix(&value, source);
        return &value;
    }

    ~OptionalEditsCopy() {
        if (active) {
            _ZN6icu_685Edits12releaseArrayEv_nid_postfix(&value);
        }
    }
};

} // namespace

extern "C" {

void APS5_VABI _ZN6icu_685EditsD1Ev_nid_postfix(Icu::Edits* self) {
    _ZN6icu_685Edits12releaseArrayEv_nid_postfix(self);
}

void APS5_VABI _ZN6icu_685EditsD2Ev_nid_postfix(Icu::Edits* self) {
    _ZN6icu_685Edits12releaseArrayEv_nid_postfix(self);
}

void APS5_VABI _ZN6icu_685Edits12releaseArrayEv_nid_postfix(Icu::Edits* self) {
    Required(self);
    if (self->array != self->stackArray) {
        IcuReleaseMemory_nid_no_patch(self->array);
    }
}

Icu::Edits* APS5_VABI _ZN6icu_685Edits9copyArrayERKS0__nid_postfix(Icu::Edits* self, const Icu::Edits* other) {
    Required(self);
    Required(other);
    if (Failed(self->errorCode)) {
        self->length = self->delta = self->numChanges = 0;
        return self;
    }
    if (self->length > self->capacity) {
        auto* newArray = static_cast<std::uint16_t*>(
            uprv_malloc_nid_postfix(static_cast<std::size_t>(self->length) * sizeof(std::uint16_t)));
        if (newArray == nullptr) {
            self->length = self->delta = self->numChanges = 0;
            self->errorCode = U_MEMORY_ALLOCATION_ERROR;
            return self;
        }
        _ZN6icu_685Edits12releaseArrayEv_nid_postfix(self);
        self->array = newArray;
        self->capacity = self->length;
    }
    if (self->length > 0) {
        std::memcpy(self->array, other->array, static_cast<std::size_t>(self->length) * sizeof(std::uint16_t));
    }
    return self;
}

Icu::Edits* APS5_VABI _ZN6icu_685Edits9moveArrayERS0__nid_postfix(Icu::Edits* self, Icu::Edits* src) {
    Required(self);
    Required(src);
    if (Failed(self->errorCode)) {
        self->length = self->delta = self->numChanges = 0;
        return self;
    }
    _ZN6icu_685Edits12releaseArrayEv_nid_postfix(self);
    if (self->length > Icu::EditsStackCapacity) {
        self->array = src->array;
        self->capacity = src->capacity;
        src->array = src->stackArray;
        src->capacity = Icu::EditsStackCapacity;
        _ZN6icu_685Edits5resetEv_nid_postfix(src);
        return self;
    }
    self->array = self->stackArray;
    self->capacity = Icu::EditsStackCapacity;
    if (self->length > 0) {
        std::memcpy(self->array, src->array, static_cast<std::size_t>(self->length) * sizeof(std::uint16_t));
    }
    return self;
}

Icu::Edits* APS5_VABI _ZN6icu_685EditsaSERKS0__nid_postfix(Icu::Edits* self, const Icu::Edits* other) {
    Required(self);
    Required(other);
    if (self == other) {
        return self;
    }
    self->length = other->length;
    self->delta = other->delta;
    self->numChanges = other->numChanges;
    self->errorCode = other->errorCode;
    return _ZN6icu_685Edits9copyArrayERKS0__nid_postfix(self, other);
}

Icu::Edits* APS5_VABI _ZN6icu_685EditsaSEOS0__nid_postfix(Icu::Edits* self, Icu::Edits* src) {
    Required(self);
    Required(src);
    if (self == src) {
        return self;
    }
    self->length = src->length;
    self->delta = src->delta;
    self->numChanges = src->numChanges;
    self->errorCode = src->errorCode;
    return _ZN6icu_685Edits9moveArrayERS0__nid_postfix(self, src);
}

void APS5_VABI _ZN6icu_685Edits5resetEv_nid_postfix(Icu::Edits* self) {
    Required(self);
    self->length = self->delta = self->numChanges = 0;
    self->errorCode = U_ZERO_ERROR;
}

void APS5_VABI _ZN6icu_685Edits12addUnchangedEi_nid_postfix(Icu::Edits* self, std::int32_t unchangedLength) {
    Required(self);
    if (Failed(self->errorCode) || unchangedLength == 0) {
        return;
    }
    if (unchangedLength < 0) {
        self->errorCode = U_ILLEGAL_ARGUMENT_ERROR;
        return;
    }
    std::int32_t last = LastUnit(self);
    if (last < MaxUnchanged) {
        std::int32_t remaining = MaxUnchanged - last;
        if (remaining >= unchangedLength) {
            SetLastUnit(self, last + unchangedLength);
            return;
        }
        SetLastUnit(self, MaxUnchanged);
        unchangedLength -= remaining;
    }
    while (unchangedLength >= MaxUnchangedLength) {
        _ZN6icu_685Edits6appendEi_nid_postfix(self, MaxUnchanged);
        unchangedLength -= MaxUnchangedLength;
    }
    if (unchangedLength > 0) {
        _ZN6icu_685Edits6appendEi_nid_postfix(self, unchangedLength - 1);
    }
}

void APS5_VABI _ZN6icu_685Edits10addReplaceEii_nid_postfix(Icu::Edits* self, std::int32_t oldLength, std::int32_t newLength) {
    Required(self);
    if (Failed(self->errorCode)) {
        return;
    }
    if (oldLength < 0 || newLength < 0) {
        self->errorCode = U_ILLEGAL_ARGUMENT_ERROR;
        return;
    }
    if (oldLength == 0 && newLength == 0) {
        return;
    }
    ++self->numChanges;
    std::int32_t newDelta = newLength - oldLength;
    if (newDelta != 0) {
        if ((newDelta > 0 && self->delta >= 0 && newDelta > (INT32_MAX - self->delta)) ||
                (newDelta < 0 && self->delta < 0 && newDelta < (INT32_MIN - self->delta))) {
            self->errorCode = U_INDEX_OUTOFBOUNDS_ERROR;
            return;
        }
        self->delta += newDelta;
    }
    if (0 < oldLength && oldLength <= MaxShortChangeOldLength && newLength <= MaxShortChangeNewLength) {
        std::int32_t u = (oldLength << 12) | (newLength << 9);
        std::int32_t last = LastUnit(self);
        if (MaxUnchanged < last && last < MaxShortChange &&
                (last & ~ShortChangeNumMask) == u &&
                (last & ShortChangeNumMask) < ShortChangeNumMask) {
            SetLastUnit(self, last + 1);
            return;
        }
        _ZN6icu_685Edits6appendEi_nid_postfix(self, u);
        return;
    }
    std::int32_t head = 0x7000;
    if (oldLength < LengthIn1Trail && newLength < LengthIn1Trail) {
        head |= oldLength << 6;
        head |= newLength;
        _ZN6icu_685Edits6appendEi_nid_postfix(self, head);
    } else if ((self->capacity - self->length) >= 5 || _ZN6icu_685Edits9growArrayEv_nid_postfix(self)) {
        std::int32_t limit = self->length + 1;
        if (oldLength < LengthIn1Trail) {
            head |= oldLength << 6;
        } else if (oldLength <= 0x7fff) {
            head |= LengthIn1Trail << 6;
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | oldLength);
        } else {
            head |= (LengthIn2Trail + (oldLength >> 30)) << 6;
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | (oldLength >> 15));
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | oldLength);
        }
        if (newLength < LengthIn1Trail) {
            head |= newLength;
        } else if (newLength <= 0x7fff) {
            head |= LengthIn1Trail;
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | newLength);
        } else {
            head |= LengthIn2Trail + (newLength >> 30);
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | (newLength >> 15));
            self->array[limit++] = static_cast<std::uint16_t>(0x8000 | newLength);
        }
        self->array[self->length] = static_cast<std::uint16_t>(head);
        self->length = limit;
    }
}

void APS5_VABI _ZN6icu_685Edits6appendEi_nid_postfix(Icu::Edits* self, std::int32_t r) {
    Required(self);
    if (self->length < self->capacity || _ZN6icu_685Edits9growArrayEv_nid_postfix(self)) {
        self->array[self->length++] = static_cast<std::uint16_t>(r);
    }
}

std::int8_t APS5_VABI _ZN6icu_685Edits9growArrayEv_nid_postfix(Icu::Edits* self) {
    Required(self);
    std::int32_t newCapacity = 0;
    if (self->array == self->stackArray) {
        newCapacity = GrownCapacity;
    } else if (self->capacity == INT32_MAX) {
        self->errorCode = U_INDEX_OUTOFBOUNDS_ERROR;
        return 0;
    } else if (self->capacity >= (INT32_MAX / 2)) {
        newCapacity = INT32_MAX;
    } else {
        newCapacity = 2 * self->capacity;
    }
    if ((newCapacity - self->capacity) < 5) {
        self->errorCode = U_INDEX_OUTOFBOUNDS_ERROR;
        return 0;
    }
    auto* newArray = static_cast<std::uint16_t*>(
        uprv_malloc_nid_postfix(static_cast<std::size_t>(newCapacity) * sizeof(std::uint16_t)));
    if (newArray == nullptr) {
        self->errorCode = U_MEMORY_ALLOCATION_ERROR;
        return 0;
    }
    std::memcpy(newArray, self->array, static_cast<std::size_t>(self->length) * sizeof(std::uint16_t));
    _ZN6icu_685Edits12releaseArrayEv_nid_postfix(self);
    self->array = newArray;
    self->capacity = newCapacity;
    return 1;
}

std::int8_t APS5_VABI _ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(const Icu::Edits* self, std::int32_t* outErrorCode) {
    Required(self);
    Required(outErrorCode);
    if (Failed(*outErrorCode)) {
        return 1;
    }
    if (!Failed(self->errorCode)) {
        return 0;
    }
    *outErrorCode = self->errorCode;
    return 1;
}

Icu::Edits* APS5_VABI _ZN6icu_685Edits14mergeAndAppendERKS0_S2_R10UErrorCode_nid_postfix(
    Icu::Edits* self, const Icu::Edits* ab, const Icu::Edits* bc, std::int32_t* errorCode) {
    Required(self);
    Required(ab);
    Required(bc);
    Required(errorCode);
    if (_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(self, errorCode)) {
        return self;
    }
    OptionalEditsCopy abCopy;
    OptionalEditsCopy bcCopy;
    const Icu::Edits* abSrc = (ab == self) ? abCopy.Copy(ab) : ab;
    const Icu::Edits* bcSrc = (bc == self) ? ((ab == self) ? abSrc : bcCopy.Copy(bc)) : bc;

    Icu::EditsIterator abIter{};
    Icu::EditsIterator bcIter{};
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(&abIter, abSrc->array, abSrc->length, 0, 0);
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(&bcIter, bcSrc->array, bcSrc->length, 0, 0);
    std::int8_t abHasNext = 1;
    std::int8_t bcHasNext = 1;
    std::int32_t aLength = 0;
    std::int32_t abBLength = 0;
    std::int32_t bcBLength = 0;
    std::int32_t cLength = 0;
    std::int32_t pendingALength = 0;
    std::int32_t pendingCLength = 0;
    for (;;) {
        if (bcBLength == 0) {
            if (bcHasNext && (bcHasNext = _ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&bcIter, bcIter.onlyChanges, errorCode)) != 0) {
                bcBLength = bcIter.oldLength;
                cLength = bcIter.newLength;
                if (bcBLength == 0) {
                    if (abBLength == 0 || !abIter.changed) {
                        _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength, pendingCLength + cLength);
                        pendingALength = pendingCLength = 0;
                    } else {
                        pendingCLength += cLength;
                    }
                    continue;
                }
            }
        }
        if (abBLength == 0) {
            if (abHasNext && (abHasNext = _ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(&abIter, abIter.onlyChanges, errorCode)) != 0) {
                aLength = abIter.oldLength;
                abBLength = abIter.newLength;
                if (abBLength == 0) {
                    if (bcBLength == bcIter.oldLength || !bcIter.changed) {
                        _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength + aLength, pendingCLength);
                        pendingALength = pendingCLength = 0;
                    } else {
                        pendingALength += aLength;
                    }
                    continue;
                }
            } else if (bcBLength == 0) {
                break;
            } else {
                if (!_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(self, errorCode)) {
                    *errorCode = U_ILLEGAL_ARGUMENT_ERROR;
                }
                return self;
            }
        }
        if (bcBLength == 0) {
            if (!_ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(self, errorCode)) {
                *errorCode = U_ILLEGAL_ARGUMENT_ERROR;
            }
            return self;
        }
        if (!abIter.changed && !bcIter.changed) {
            if (pendingALength != 0 || pendingCLength != 0) {
                _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength, pendingCLength);
                pendingALength = pendingCLength = 0;
            }
            std::int32_t unchangedLength = aLength <= cLength ? aLength : cLength;
            _ZN6icu_685Edits12addUnchangedEi_nid_postfix(self, unchangedLength);
            abBLength = aLength -= unchangedLength;
            bcBLength = cLength -= unchangedLength;
            continue;
        }
        if (!abIter.changed && bcIter.changed) {
            if (abBLength >= bcBLength) {
                _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength + bcBLength, pendingCLength + cLength);
                pendingALength = pendingCLength = 0;
                aLength = abBLength -= bcBLength;
                bcBLength = 0;
                continue;
            }
        } else if (abIter.changed && !bcIter.changed) {
            if (abBLength <= bcBLength) {
                _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength + aLength, pendingCLength + abBLength);
                pendingALength = pendingCLength = 0;
                cLength = bcBLength -= abBLength;
                abBLength = 0;
                continue;
            }
        } else {
            if (abBLength == bcBLength) {
                _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength + aLength, pendingCLength + cLength);
                pendingALength = pendingCLength = 0;
                abBLength = bcBLength = 0;
                continue;
            }
        }
        pendingALength += aLength;
        pendingCLength += cLength;
        if (abBLength < bcBLength) {
            bcBLength -= abBLength;
            cLength = abBLength = 0;
        } else {
            abBLength -= bcBLength;
            aLength = bcBLength = 0;
        }
    }
    if (pendingALength != 0 || pendingCLength != 0) {
        _ZN6icu_685Edits10addReplaceEii_nid_postfix(self, pendingALength, pendingCLength);
    }
    _ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(self, errorCode);
    return self;
}

void APS5_VABI _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(
    Icu::EditsIterator* self, const std::uint16_t* a, std::int32_t len, std::int8_t oc, std::int8_t crs) {
    Required(self);
    if (len < 0 || (len > 0 && a == nullptr)) APS5_INVALID_ARG_EX;
    self->array = a;
    self->index = 0;
    self->length = len;
    self->remaining = 0;
    self->onlyChanges = oc;
    self->coarse = crs;
    self->dir = 0;
    self->changed = 0;
    self->oldLength = 0;
    self->newLength = 0;
    self->srcIndex = 0;
    self->replIndex = 0;
    self->destIndex = 0;
}

void APS5_VABI _ZN6icu_685Edits8IteratorC2EPKtiaa_nid_postfix(
    Icu::EditsIterator* self, const std::uint16_t* a, std::int32_t len, std::int8_t oc, std::int8_t crs) {
    _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(self, a, len, oc, crs);
}

std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(Icu::EditsIterator* self, std::int32_t head) {
    Required(self);
    if (head < LengthIn1Trail) {
        return head;
    }
    if (head < LengthIn2Trail) {
        if (self->index < self->length) {
            return self->array[self->index++] & 0x7fff;
        }
        return 0;
    }
    if ((self->index + 2) <= self->length) {
        std::int32_t len = ((head & 1) << 30) |
            (static_cast<std::int32_t>(self->array[self->index] & 0x7fff) << 15) |
            (self->array[self->index + 1] & 0x7fff);
        self->index += 2;
        return len;
    }
    self->index = self->length;
    return 0;
}

void APS5_VABI _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(Icu::EditsIterator* self) {
    Required(self);
    self->srcIndex += self->oldLength;
    if (self->changed) {
        self->replIndex += self->newLength;
    }
    self->destIndex += self->newLength;
}

void APS5_VABI _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(Icu::EditsIterator* self) {
    Required(self);
    self->srcIndex -= self->oldLength;
    if (self->changed) {
        self->replIndex -= self->newLength;
    }
    self->destIndex -= self->newLength;
}

std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(Icu::EditsIterator* self) {
    Required(self);
    self->dir = 0;
    self->changed = 0;
    self->oldLength = self->newLength = 0;
    return 0;
}

std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(
    Icu::EditsIterator* self, std::int8_t onlyChanges, std::int32_t* errorCode) {
    Required(self);
    Required(errorCode);
    if (Failed(*errorCode)) {
        return 0;
    }
    if (self->dir > 0) {
        _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(self);
    } else {
        if (self->dir < 0) {
            if (self->remaining > 0) {
                ++self->index;
                self->dir = 1;
                return 1;
            }
        }
        self->dir = 1;
    }
    if (self->remaining >= 1) {
        if (self->remaining > 1) {
            --self->remaining;
            return 1;
        }
        self->remaining = 0;
    }
    if (self->index >= self->length) {
        return _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(self);
    }
    std::int32_t u = self->array[self->index++];
    if (u <= MaxUnchanged) {
        self->changed = 0;
        self->oldLength = u + 1;
        while (self->index < self->length && (u = self->array[self->index]) <= MaxUnchanged) {
            ++self->index;
            self->oldLength += u + 1;
        }
        self->newLength = self->oldLength;
        if (onlyChanges) {
            _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(self);
            if (self->index >= self->length) {
                return _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(self);
            }
            ++self->index;
        } else {
            return 1;
        }
    }
    self->changed = 1;
    if (u <= MaxShortChange) {
        std::int32_t oldLen = u >> 12;
        std::int32_t newLen = (u >> 9) & MaxShortChangeNewLength;
        std::int32_t num = (u & ShortChangeNumMask) + 1;
        if (self->coarse) {
            self->oldLength = num * oldLen;
            self->newLength = num * newLen;
        } else {
            self->oldLength = oldLen;
            self->newLength = newLen;
            if (num > 1) {
                self->remaining = num;
            }
            return 1;
        }
    } else {
        self->oldLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, (u >> 6) & 0x3f);
        self->newLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, u & 0x3f);
        if (!self->coarse) {
            return 1;
        }
    }
    while (self->index < self->length && (u = self->array[self->index]) > MaxUnchanged) {
        ++self->index;
        if (u <= MaxShortChange) {
            std::int32_t num = (u & ShortChangeNumMask) + 1;
            self->oldLength += (u >> 12) * num;
            self->newLength += ((u >> 9) & MaxShortChangeNewLength) * num;
        } else {
            self->oldLength += _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, (u >> 6) & 0x3f);
            self->newLength += _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, u & 0x3f);
        }
    }
    return 1;
}

std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator8previousER10UErrorCode_nid_postfix(
    Icu::EditsIterator* self, std::int32_t* errorCode) {
    Required(self);
    Required(errorCode);
    if (Failed(*errorCode)) {
        return 0;
    }
    if (self->dir >= 0) {
        if (self->dir > 0) {
            if (self->remaining > 0) {
                --self->index;
                self->dir = -1;
                return 1;
            }
            _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(self);
        }
        self->dir = -1;
    }
    if (self->remaining > 0) {
        std::int32_t u = self->array[self->index];
        if (MaxUnchanged < u && u <= MaxShortChange && self->remaining <= (u & ShortChangeNumMask)) {
            ++self->remaining;
            _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(self);
            return 1;
        }
        self->remaining = 0;
    }
    if (self->index <= 0) {
        return _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(self);
    }
    std::int32_t u = self->array[--self->index];
    if (u <= MaxUnchanged) {
        self->changed = 0;
        self->oldLength = u + 1;
        while (self->index > 0 && (u = self->array[self->index - 1]) <= MaxUnchanged) {
            --self->index;
            self->oldLength += u + 1;
        }
        self->newLength = self->oldLength;
        _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(self);
        return 1;
    }
    self->changed = 1;
    if (u <= MaxShortChange) {
        std::int32_t oldLen = u >> 12;
        std::int32_t newLen = (u >> 9) & MaxShortChangeNewLength;
        std::int32_t num = (u & ShortChangeNumMask) + 1;
        if (self->coarse) {
            self->oldLength = num * oldLen;
            self->newLength = num * newLen;
        } else {
            self->oldLength = oldLen;
            self->newLength = newLen;
            if (num > 1) {
                self->remaining = 1;
            }
            _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(self);
            return 1;
        }
    } else {
        if (u <= 0x7fff) {
            self->oldLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, (u >> 6) & 0x3f);
            self->newLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, u & 0x3f);
        } else {
            while (self->index > 0 && (u = self->array[--self->index]) > 0x7fff) {}
            if (u > 0x7fff) {
                return _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(self);
            }
            std::int32_t headIndex = self->index++;
            self->oldLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, (u >> 6) & 0x3f);
            self->newLength = _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, u & 0x3f);
            self->index = headIndex;
        }
        if (!self->coarse) {
            _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(self);
            return 1;
        }
    }
    while (self->index > 0 && (u = self->array[self->index - 1]) > MaxUnchanged) {
        --self->index;
        if (u <= MaxShortChange) {
            std::int32_t num = (u & ShortChangeNumMask) + 1;
            self->oldLength += (u >> 12) * num;
            self->newLength += ((u >> 9) & MaxShortChangeNewLength) * num;
        } else if (u <= 0x7fff) {
            std::int32_t headIndex = self->index++;
            self->oldLength += _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, (u >> 6) & 0x3f);
            self->newLength += _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(self, u & 0x3f);
            self->index = headIndex;
        }
    }
    _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(self);
    return 1;
}

std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator9findIndexEiaR10UErrorCode_nid_postfix(
    Icu::EditsIterator* self, std::int32_t i, std::int8_t findSource, std::int32_t* errorCode) {
    Required(self);
    Required(errorCode);
    if (Failed(*errorCode) || i < 0) {
        return -1;
    }
    std::int32_t spanStart = findSource ? self->srcIndex : self->destIndex;
    std::int32_t spanLength = findSource ? self->oldLength : self->newLength;
    if (i < spanStart) {
        if (i >= (spanStart / 2)) {
            for (;;) {
                if (!_ZN6icu_685Edits8Iterator8previousER10UErrorCode_nid_postfix(self, errorCode)) {
                    return -1;
                }
                spanStart = findSource ? self->srcIndex : self->destIndex;
                if (i >= spanStart) {
                    return 0;
                }
                if (self->remaining > 0) {
                    spanLength = findSource ? self->oldLength : self->newLength;
                    std::int32_t u = self->array[self->index];
                    std::int32_t num = (u & ShortChangeNumMask) + 1 - self->remaining;
                    std::int32_t len = num * spanLength;
                    if (i >= (spanStart - len)) {
                        std::int32_t n = ((spanStart - i - 1) / spanLength) + 1;
                        self->srcIndex -= n * self->oldLength;
                        self->replIndex -= n * self->newLength;
                        self->destIndex -= n * self->newLength;
                        self->remaining += n;
                        return 0;
                    }
                    self->srcIndex -= num * self->oldLength;
                    self->replIndex -= num * self->newLength;
                    self->destIndex -= num * self->newLength;
                    self->remaining = 0;
                }
            }
        }
        self->dir = 0;
        self->index = self->remaining = self->oldLength = self->newLength = 0;
        self->srcIndex = self->replIndex = self->destIndex = 0;
    } else if (i < (spanStart + spanLength)) {
        return 0;
    }
    while (_ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(self, 0, errorCode)) {
        spanStart = findSource ? self->srcIndex : self->destIndex;
        spanLength = findSource ? self->oldLength : self->newLength;
        if (i < (spanStart + spanLength)) {
            return 0;
        }
        if (self->remaining > 1) {
            std::int32_t len = self->remaining * spanLength;
            if (i < (spanStart + len)) {
                std::int32_t n = (i - spanStart) / spanLength;
                self->srcIndex += n * self->oldLength;
                self->replIndex += n * self->newLength;
                self->destIndex += n * self->newLength;
                self->remaining -= n;
                return 0;
            }
            self->oldLength *= self->remaining;
            self->newLength *= self->remaining;
            self->remaining = 0;
        }
    }
    return 1;
}

std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(
    Icu::EditsIterator* self, std::int32_t i, std::int32_t* errorCode) {
    std::int32_t where = _ZN6icu_685Edits8Iterator9findIndexEiaR10UErrorCode_nid_postfix(self, i, 1, errorCode);
    if (where < 0) {
        return 0;
    }
    if (where > 0 || i == self->srcIndex) {
        return self->destIndex;
    }
    if (self->changed) {
        return self->destIndex + self->newLength;
    }
    return self->destIndex + (i - self->srcIndex);
}

std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator31sourceIndexFromDestinationIndexEiR10UErrorCode_nid_postfix(
    Icu::EditsIterator* self, std::int32_t i, std::int32_t* errorCode) {
    std::int32_t where = _ZN6icu_685Edits8Iterator9findIndexEiaR10UErrorCode_nid_postfix(self, i, 0, errorCode);
    if (where < 0) {
        return 0;
    }
    if (where > 0 || i == self->destIndex) {
        return self->srcIndex;
    }
    if (self->changed) {
        return self->srcIndex + self->oldLength;
    }
    return self->srcIndex + (i - self->destIndex);
}

}
