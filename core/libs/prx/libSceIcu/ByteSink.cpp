// Derived from icu4c/source/common/bytestream.cpp and appendable.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): ByteSink, CheckedArrayByteSink, and Appendable.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/bytestream.cpp
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/appendable.cpp
//
// The upstream files' notices, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 2009-2011, International Business Machines
//   Corporation and others. All Rights Reserved.
//   Copyright 2007 Google Inc. All Rights Reserved.
//   Copyright (C) 2011-2012, International Business Machines
//   Corporation and others.  All Rights Reserved.

#include "prx/libSceIcu/ByteSink.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <climits>
#include <cstdint>
#include <cstring>

namespace {

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

using AppendCodeUnitFn = std::int8_t (APS5_VABI*)(Icu::Appendable*, char16_t);
using PureVirtualAppendFn = void (APS5_VABI*)(Icu::ByteSink*, const char*, std::int32_t);
using AppendFlushFn = void (APS5_VABI*)(Icu::CheckedArrayByteSink*);
using AppendGetDynamicClassIdFn = void* (APS5_VABI*)(const Icu::Appendable*);

void APS5_VABI PureVirtualByteSinkAppend(Icu::ByteSink*, const char*, std::int32_t) {
    APS5_INVALID_ARG_EX;
}

std::int8_t APS5_VABI PureVirtualAppendCodeUnit(Icu::Appendable*, char16_t) {
    APS5_INVALID_ARG_EX;
    return 0;
}

void* APS5_VABI AppendableGetDynamicClassId(const Icu::Appendable*) {
    return nullptr;
}

void APS5_VABI CheckedArrayByteSinkFlush(Icu::CheckedArrayByteSink* self) {
    _ZN6icu_688ByteSink5FlushEv_nid_postfix(reinterpret_cast<Icu::ByteSink*>(self));
}

struct ByteSinkVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::ByteSink*);
    void (APS5_VABI* deletingDestructor)(Icu::ByteSink*);
    PureVirtualAppendFn append;
    char* (APS5_VABI* getAppendBuffer)(Icu::ByteSink*, std::int32_t, std::int32_t, char*, std::int32_t, std::int32_t*);
    void (APS5_VABI* flush)(Icu::ByteSink*);
};

struct CheckedArrayByteSinkVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::CheckedArrayByteSink*);
    void (APS5_VABI* deletingDestructor)(Icu::CheckedArrayByteSink*);
    void (APS5_VABI* append)(Icu::CheckedArrayByteSink*, const char*, std::int32_t);
    char* (APS5_VABI* getAppendBuffer)(Icu::CheckedArrayByteSink*, std::int32_t, std::int32_t, char*, std::int32_t, std::int32_t*);
    AppendFlushFn flush;
    Icu::CheckedArrayByteSink* (APS5_VABI* reset)(Icu::CheckedArrayByteSink*);
};

struct AppendableVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::Appendable*);
    void (APS5_VABI* deletingDestructor)(Icu::Appendable*);
    AppendGetDynamicClassIdFn getDynamicClassID;
    std::int8_t (APS5_VABI* appendCodeUnit)(Icu::Appendable*, char16_t);
    std::int8_t (APS5_VABI* appendCodePoint)(Icu::Appendable*, std::int32_t);
    std::int8_t (APS5_VABI* appendString)(Icu::Appendable*, const char16_t*, std::int32_t);
    std::int8_t (APS5_VABI* reserveAppendCapacity)(Icu::Appendable*, std::int32_t);
    char16_t* (APS5_VABI* getAppendBuffer)(Icu::Appendable*, std::int32_t, std::int32_t, char16_t*, std::int32_t, std::int32_t*);
};

const ByteSinkVtable ByteSinkVtableInstance{
    0,
    nullptr,
    &_ZN6icu_688ByteSinkD1Ev_nid_postfix,
    &_ZN6icu_688ByteSinkD0Ev_nid_postfix,
    &PureVirtualByteSinkAppend,
    &_ZN6icu_688ByteSink15GetAppendBufferEiiPciPi_nid_postfix,
    &_ZN6icu_688ByteSink5FlushEv_nid_postfix,
};

const CheckedArrayByteSinkVtable CheckedArrayByteSinkVtableInstance{
    0,
    nullptr,
    &_ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix,
    &_ZN6icu_6820CheckedArrayByteSinkD0Ev_nid_postfix,
    &_ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix,
    &_ZN6icu_6820CheckedArrayByteSink15GetAppendBufferEiiPciPi_nid_postfix,
    &CheckedArrayByteSinkFlush,
    &_ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix,
};

const AppendableVtable AppendableVtableInstance{
    0,
    nullptr,
    &_ZN6icu_6810AppendableD1Ev_nid_postfix,
    &_ZN6icu_6810AppendableD0Ev_nid_postfix,
    &AppendableGetDynamicClassId,
    &PureVirtualAppendCodeUnit,
    &_ZN6icu_6810Appendable15appendCodePointEi_nid_postfix,
    &_ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix,
    &_ZN6icu_6810Appendable21reserveAppendCapacityEi_nid_postfix,
    &_ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix,
};

template <typename Fn>
Fn ReadVtableSlot(const void* object, std::size_t slotIndex) {
    std::uintptr_t vtable = 0;
    if (!GuestCopyIn_nid_no_patch(&vtable, object, sizeof(vtable)) || vtable == 0) APS5_INVALID_ARG_EX;
    Fn fn = nullptr;
    const auto* slot = reinterpret_cast<const void*>(vtable + slotIndex * sizeof(Fn));
    if (!GuestCopyIn_nid_no_patch(&fn, slot, sizeof(fn)) || !fn) APS5_INVALID_ARG_EX;
    return fn;
}

} // namespace

extern "C" {

void APS5_VABI _ZN6icu_688ByteSinkD2Ev_nid_postfix(Icu::ByteSink* self) {
    Required(self);
    self->vtable = &ByteSinkVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_688ByteSinkD1Ev_nid_postfix(Icu::ByteSink* self) {
    _ZN6icu_688ByteSinkD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_688ByteSinkD0Ev_nid_postfix(Icu::ByteSink* self) {
    _ZN6icu_688ByteSinkD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

char* APS5_VABI _ZN6icu_688ByteSink15GetAppendBufferEiiPciPi_nid_postfix(
    Icu::ByteSink* self, std::int32_t minCapacity, std::int32_t,
    char* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity) {
    Required(self);
    Required(resultCapacity);
    if (minCapacity < 1 || scratchCapacity < minCapacity) {
        *resultCapacity = 0;
        return nullptr;
    }
    Required(scratch);
    *resultCapacity = scratchCapacity;
    return scratch;
}

void APS5_VABI _ZN6icu_688ByteSink5FlushEv_nid_postfix(Icu::ByteSink* self) {
    Required(self);
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkC1EPci_nid_postfix(
    Icu::CheckedArrayByteSink* self, char* outbuf, std::int32_t capacity) {
    Required(self);
    self->vtable = &CheckedArrayByteSinkVtableInstance.completeDestructor;
    self->outbuf = outbuf;
    self->capacity = capacity < 0 ? 0 : capacity;
    self->size = 0;
    self->appended = 0;
    self->overflowed = 0;
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkC2EPci_nid_postfix(
    Icu::CheckedArrayByteSink* self, char* outbuf, std::int32_t capacity) {
    _ZN6icu_6820CheckedArrayByteSinkC1EPci_nid_postfix(self, outbuf, capacity);
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD2Ev_nid_postfix(Icu::CheckedArrayByteSink* self) {
    Required(self);
    self->vtable = &CheckedArrayByteSinkVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix(Icu::CheckedArrayByteSink* self) {
    _ZN6icu_6820CheckedArrayByteSinkD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD0Ev_nid_postfix(Icu::CheckedArrayByteSink* self) {
    _ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

Icu::CheckedArrayByteSink* APS5_VABI _ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(Icu::CheckedArrayByteSink* self) {
    Required(self);
    self->size = 0;
    self->appended = 0;
    self->overflowed = 0;
    return self;
}

void APS5_VABI _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(
    Icu::CheckedArrayByteSink* self, const char* bytes, std::int32_t n) {
    Required(self);
    if (n <= 0) {
        return;
    }
    if (n > (INT32_MAX - self->appended)) {
        self->appended = INT32_MAX;
        self->overflowed = 1;
        return;
    }
    self->appended += n;
    std::int32_t available = self->capacity - self->size;
    if (available < 0) {
        available = 0;
    }
    if (n > available) {
        n = available;
        self->overflowed = 1;
    }
    if (n > 0) {
        Required(bytes);
        Required(self->outbuf);
        if (bytes != (self->outbuf + self->size)) {
            std::memmove(self->outbuf + self->size, bytes, static_cast<std::size_t>(n));
        }
        self->size += n;
    }
}

char* APS5_VABI _ZN6icu_6820CheckedArrayByteSink15GetAppendBufferEiiPciPi_nid_postfix(
    Icu::CheckedArrayByteSink* self, std::int32_t minCapacity, std::int32_t,
    char* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity) {
    Required(self);
    Required(resultCapacity);
    if (minCapacity < 1 || scratchCapacity < minCapacity) {
        *resultCapacity = 0;
        return nullptr;
    }
    std::int32_t available = self->capacity - self->size;
    if (available >= minCapacity && self->outbuf != nullptr) {
        *resultCapacity = available;
        return self->outbuf + self->size;
    }
    Required(scratch);
    *resultCapacity = scratchCapacity;
    return scratch;
}

void APS5_VABI _ZN6icu_6810AppendableD2Ev_nid_postfix(Icu::Appendable* self) {
    Required(self);
    self->vtable = &AppendableVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_6810AppendableD1Ev_nid_postfix(Icu::Appendable* self) {
    _ZN6icu_6810AppendableD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6810AppendableD0Ev_nid_postfix(Icu::Appendable* self) {
    _ZN6icu_6810AppendableD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

std::int8_t APS5_VABI _ZN6icu_6810Appendable15appendCodePointEi_nid_postfix(Icu::Appendable* self, std::int32_t c) {
    Required(self);
    auto appendUnit = ReadVtableSlot<AppendCodeUnitFn>(self, 3);
    if (c <= 0xffff) {
        return appendUnit(self, static_cast<char16_t>(c));
    }
    if (!appendUnit(self, static_cast<char16_t>((c >> 10) + 0xd7c0))) {
        return 0;
    }
    return appendUnit(self, static_cast<char16_t>((c & 0x3ff) | 0xdc00));
}

std::int8_t APS5_VABI _ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix(
    Icu::Appendable* self, const char16_t* s, std::int32_t length) {
    Required(self);
    if (length == 0) {
        return 1;
    }
    Required(s);
    auto appendUnit = ReadVtableSlot<AppendCodeUnitFn>(self, 3);
    if (length < 0) {
        char16_t c = 0;
        while ((c = *s++) != 0) {
            if (!appendUnit(self, c)) {
                return 0;
            }
        }
    } else {
        const char16_t* limit = s + length;
        do {
            if (!appendUnit(self, *s++)) {
                return 0;
            }
        } while (s < limit);
    }
    return 1;
}

std::int8_t APS5_VABI _ZN6icu_6810Appendable21reserveAppendCapacityEi_nid_postfix(Icu::Appendable* self, std::int32_t) {
    Required(self);
    return 1;
}

char16_t* APS5_VABI _ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix(
    Icu::Appendable* self, std::int32_t minCapacity, std::int32_t,
    char16_t* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity) {
    Required(self);
    Required(resultCapacity);
    if (minCapacity < 1 || scratchCapacity < minCapacity) {
        *resultCapacity = 0;
        return nullptr;
    }
    Required(scratch);
    *resultCapacity = scratchCapacity;
    return scratch;
}

}
