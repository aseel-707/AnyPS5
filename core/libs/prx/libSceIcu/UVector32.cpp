// Derived from icu4c/source/common/uvectr32.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): UVector32.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uvectr32.cpp
//
// The upstream file's notice, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 1999-2015, International Business Machines Corporation and
//   others. All Rights Reserved.

#include "prx/libSceIcu/UVector32.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utypes.h"
#include <algorithm>
#include <climits>
#include <cstdint>

namespace {

constexpr std::int32_t DefaultCapacity = 8;
char UVector32ClassId = 0;

struct UVector32Vtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::UVector32*);
    void (APS5_VABI* deletingDestructor)(Icu::UVector32*);
    void* (APS5_VABI* getDynamicClassID)(const Icu::UVector32*);
};

const UVector32Vtable UVector32VtableInstance{
    0,
    nullptr,
    &_ZN6icu_689UVector32D1Ev_nid_postfix,
    &_ZN6icu_689UVector32D0Ev_nid_postfix,
    &_ZNK6icu_689UVector3217getDynamicClassIDEv_nid_postfix,
};

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

bool EnsureCapacity(Icu::UVector32* self, std::int32_t minimumCapacity, std::int32_t* status) {
    if (minimumCapacity >= 0 && self->capacity >= minimumCapacity) {
        return true;
    }
    return _ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(self, minimumCapacity, status) != 0;
}

} // namespace

extern "C" {

void* APS5_VABI _ZN6icu_689UVector3216getStaticClassIDEv_nid_postfix() {
    return &UVector32ClassId;
}

void* APS5_VABI _ZNK6icu_689UVector3217getDynamicClassIDEv_nid_postfix(const Icu::UVector32*) {
    return _ZN6icu_689UVector3216getStaticClassIDEv_nid_postfix();
}

void APS5_VABI _ZN6icu_689UVector32C1ER10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t* status) {
    Required(self);
    Required(status);
    self->vtable = &UVector32VtableInstance.completeDestructor;
    self->count = 0;
    self->capacity = 0;
    self->maxCapacity = 0;
    self->elements = nullptr;
    _ZN6icu_689UVector325_initEiR10UErrorCode_nid_postfix(self, DefaultCapacity, status);
}

void APS5_VABI _ZN6icu_689UVector32C2ER10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t* status) {
    _ZN6icu_689UVector32C1ER10UErrorCode_nid_postfix(self, status);
}

void APS5_VABI _ZN6icu_689UVector32C1EiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    self->vtable = &UVector32VtableInstance.completeDestructor;
    self->count = 0;
    self->capacity = 0;
    self->maxCapacity = 0;
    self->elements = nullptr;
    _ZN6icu_689UVector325_initEiR10UErrorCode_nid_postfix(self, initialCapacity, status);
}

void APS5_VABI _ZN6icu_689UVector32C2EiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_689UVector32C1EiR10UErrorCode_nid_postfix(self, initialCapacity, status);
}

void APS5_VABI _ZN6icu_689UVector325_initEiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    if (initialCapacity < 1) {
        initialCapacity = DefaultCapacity;
    }
    if (self->maxCapacity > 0 && self->maxCapacity < initialCapacity) {
        initialCapacity = self->maxCapacity;
    }
    if (initialCapacity > static_cast<std::int32_t>(INT32_MAX / sizeof(std::int32_t))) {
        initialCapacity = std::min(DefaultCapacity, self->maxCapacity);
    }
    self->elements = static_cast<std::int32_t*>(
        uprv_malloc_nid_postfix(sizeof(std::int32_t) * static_cast<std::size_t>(initialCapacity)));
    if (self->elements == nullptr) {
        *status = U_MEMORY_ALLOCATION_ERROR;
    } else {
        self->capacity = initialCapacity;
    }
}

void APS5_VABI _ZN6icu_689UVector32D2Ev_nid_postfix(Icu::UVector32* self) {
    Required(self);
    self->vtable = &UVector32VtableInstance.completeDestructor;
    if (self->elements != nullptr) {
        IcuReleaseMemory_nid_no_patch(self->elements);
        self->elements = nullptr;
    }
    _ZN6icu_687UObjectD2Ev_nid_postfix(reinterpret_cast<Icu::UObject*>(self));
}

void APS5_VABI _ZN6icu_689UVector32D1Ev_nid_postfix(Icu::UVector32* self) {
    _ZN6icu_689UVector32D2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_689UVector32D0Ev_nid_postfix(Icu::UVector32* self) {
    _ZN6icu_689UVector32D1Ev_nid_postfix(self);
    _ZN6icu_687UMemorydlEPv_nid_postfix(self);
}

void APS5_VABI _ZN6icu_689UVector326assignERKS0_R10UErrorCode_nid_postfix(
    Icu::UVector32* self, const Icu::UVector32* other, std::int32_t* status) {
    Required(self);
    Required(other);
    Required(status);
    if (self == other) {
        return;
    }
    if (EnsureCapacity(self, other->count, status)) {
        _ZN6icu_689UVector327setSizeEi_nid_postfix(self, other->count);
        for (std::int32_t i = 0; i < other->count; ++i) {
            self->elements[i] = other->elements[i];
        }
    }
}

bool APS5_VABI _ZN6icu_689UVector32eqERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    if (self->count != other->count) {
        return false;
    }
    for (std::int32_t i = 0; i < self->count; ++i) {
        if (self->elements[i] != other->elements[i]) {
            return false;
        }
    }
    return true;
}

std::int8_t APS5_VABI _ZNK6icu_689UVector326equalsERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    if (self->count != other->count) {
        return 0;
    }
    for (std::int32_t i = 0; i < self->count; ++i) {
        if (self->elements[i] != other->elements[i]) {
            return 0;
        }
    }
    return 1;
}

void APS5_VABI _ZN6icu_689UVector3212setElementAtEii_nid_postfix(Icu::UVector32* self, std::int32_t elem, std::int32_t index) {
    Required(self);
    if (0 <= index && index < self->count) {
        self->elements[index] = elem;
    }
}

void APS5_VABI _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(
    Icu::UVector32* self, std::int32_t elem, std::int32_t index, std::int32_t* status) {
    Required(self);
    Required(status);
    if (0 <= index && index <= self->count) {
        if (self->count >= INT32_MAX) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
            return;
        }
        if (EnsureCapacity(self, self->count + 1, status)) {
            for (std::int32_t i = self->count; i > index; --i) {
                self->elements[i] = self->elements[i - 1];
            }
            self->elements[index] = elem;
            ++self->count;
        }
    }
}

std::int32_t APS5_VABI _ZNK6icu_689UVector327indexOfEii_nid_postfix(const Icu::UVector32* self, std::int32_t key, std::int32_t startIndex) {
    Required(self);
    if (startIndex < 0) {
        startIndex = 0;
    }
    for (std::int32_t i = startIndex; i < self->count; ++i) {
        if (key == self->elements[i]) {
            return i;
        }
    }
    return -1;
}

std::int8_t APS5_VABI _ZNK6icu_689UVector3211containsAllERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    for (std::int32_t i = 0; i < other->count; ++i) {
        if (_ZNK6icu_689UVector327indexOfEii_nid_postfix(self, other->elements[i], 0) < 0) {
            return 0;
        }
    }
    return 1;
}

std::int8_t APS5_VABI _ZNK6icu_689UVector3212containsNoneERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    for (std::int32_t i = 0; i < other->count; ++i) {
        if (_ZNK6icu_689UVector327indexOfEii_nid_postfix(self, other->elements[i], 0) >= 0) {
            return 0;
        }
    }
    return 1;
}

std::int8_t APS5_VABI _ZN6icu_689UVector329removeAllERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    std::int8_t changed = 0;
    for (std::int32_t i = 0; i < other->count; ++i) {
        std::int32_t j = _ZNK6icu_689UVector327indexOfEii_nid_postfix(self, other->elements[i], 0);
        if (j >= 0) {
            _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(self, j);
            changed = 1;
        }
    }
    return changed;
}

std::int8_t APS5_VABI _ZN6icu_689UVector329retainAllERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other) {
    Required(self);
    Required(other);
    std::int8_t changed = 0;
    for (std::int32_t j = self->count - 1; j >= 0; --j) {
        std::int32_t i = _ZNK6icu_689UVector327indexOfEii_nid_postfix(other, self->elements[j], 0);
        if (i < 0) {
            _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(self, j);
            changed = 1;
        }
    }
    return changed;
}

void APS5_VABI _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(Icu::UVector32* self, std::int32_t index) {
    Required(self);
    if (0 <= index && index < self->count) {
        for (std::int32_t i = index; i < self->count - 1; ++i) {
            self->elements[i] = self->elements[i + 1];
        }
        --self->count;
    }
}

void APS5_VABI _ZN6icu_689UVector3217removeAllElementsEv_nid_postfix(Icu::UVector32* self) {
    Required(self);
    self->count = 0;
}

std::int8_t APS5_VABI _ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(
    Icu::UVector32* self, std::int32_t minimumCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    if (*status > U_ZERO_ERROR) {
        return 0;
    }
    if (minimumCapacity < 0) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return 0;
    }
    if (self->capacity >= minimumCapacity) {
        return 1;
    }
    if (self->maxCapacity > 0 && minimumCapacity > self->maxCapacity) {
        *status = U_BUFFER_OVERFLOW_ERROR;
        return 0;
    }
    if (self->capacity > (INT32_MAX - 1) / 2) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return 0;
    }
    std::int32_t newCap = self->capacity * 2;
    if (newCap < minimumCapacity) {
        newCap = minimumCapacity;
    }
    if (self->maxCapacity > 0 && newCap > self->maxCapacity) {
        newCap = self->maxCapacity;
    }
    if (newCap > static_cast<std::int32_t>(INT32_MAX / sizeof(std::int32_t))) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return 0;
    }
    auto* newElems = static_cast<std::int32_t*>(
        uprv_realloc_nid_postfix(self->elements, sizeof(std::int32_t) * static_cast<std::size_t>(newCap)));
    if (newElems == nullptr) {
        *status = U_MEMORY_ALLOCATION_ERROR;
        return 0;
    }
    self->elements = newElems;
    self->capacity = newCap;
    return 1;
}

void APS5_VABI _ZN6icu_689UVector3214setMaxCapacityEi_nid_postfix(Icu::UVector32* self, std::int32_t limit) {
    Required(self);
    if (limit < 0) {
        limit = 0;
    }
    if (limit > static_cast<std::int32_t>(INT32_MAX / sizeof(std::int32_t))) {
        return;
    }
    self->maxCapacity = limit;
    if (self->capacity <= self->maxCapacity || self->maxCapacity == 0) {
        return;
    }
    auto* newElems = static_cast<std::int32_t*>(
        uprv_realloc_nid_postfix(self->elements, sizeof(std::int32_t) * static_cast<std::size_t>(self->maxCapacity)));
    if (newElems == nullptr) {
        return;
    }
    self->elements = newElems;
    self->capacity = self->maxCapacity;
    if (self->count > self->capacity) {
        self->count = self->capacity;
    }
}

void APS5_VABI _ZN6icu_689UVector327setSizeEi_nid_postfix(Icu::UVector32* self, std::int32_t newSize) {
    Required(self);
    if (newSize < 0) {
        return;
    }
    if (newSize > self->count) {
        std::int32_t ec = U_ZERO_ERROR;
        if (!EnsureCapacity(self, newSize, &ec)) {
            return;
        }
        for (std::int32_t i = self->count; i < newSize; ++i) {
            self->elements[i] = 0;
        }
    }
    self->count = newSize;
}

void APS5_VABI _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(
    Icu::UVector32* self, std::int32_t tok, std::int32_t* status) {
    Required(self);
    Required(status);
    std::int32_t min = 0;
    std::int32_t max = self->count;
    while (min != max) {
        std::int32_t probe = min + (max - min) / 2;
        if (self->elements[probe] > tok) {
            max = probe;
        } else {
            min = probe + 1;
        }
    }
    if (self->count >= INT32_MAX) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return;
    }
    if (EnsureCapacity(self, self->count + 1, status)) {
        for (std::int32_t i = self->count; i > min; --i) {
            self->elements[i] = self->elements[i - 1];
        }
        self->elements[min] = tok;
        ++self->count;
    }
}

}
