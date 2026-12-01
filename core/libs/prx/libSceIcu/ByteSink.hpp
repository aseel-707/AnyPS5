#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

struct ConstChar16Ptr {
    const char16_t* pointer;
};

static_assert(sizeof(ConstChar16Ptr) == 8);
static_assert(alignof(ConstChar16Ptr) == 8);

struct ByteSink {
    const void* vtable;
};

static_assert(offsetof(ByteSink, vtable) == 0);
static_assert(sizeof(ByteSink) == 8);
static_assert(alignof(ByteSink) == 8);

struct CheckedArrayByteSink {
    const void* vtable;
    char* outbuf;
    std::int32_t capacity;
    std::int32_t size;
    std::int32_t appended;
    std::int8_t overflowed;
};

static_assert(offsetof(CheckedArrayByteSink, vtable) == 0);
static_assert(offsetof(CheckedArrayByteSink, outbuf) == 8);
static_assert(offsetof(CheckedArrayByteSink, capacity) == 16);
static_assert(offsetof(CheckedArrayByteSink, size) == 20);
static_assert(offsetof(CheckedArrayByteSink, appended) == 24);
static_assert(offsetof(CheckedArrayByteSink, overflowed) == 28);
static_assert(sizeof(CheckedArrayByteSink) == 32);
static_assert(alignof(CheckedArrayByteSink) == 8);

struct Appendable {
    const void* vtable;
};

static_assert(offsetof(Appendable, vtable) == 0);
static_assert(sizeof(Appendable) == 8);
static_assert(alignof(Appendable) == 8);

} // namespace Icu

extern "C" {

void APS5_VABI _ZN6icu_688ByteSinkD0Ev_nid_postfix(Icu::ByteSink* self);
void APS5_VABI _ZN6icu_688ByteSinkD1Ev_nid_postfix(Icu::ByteSink* self);
void APS5_VABI _ZN6icu_688ByteSinkD2Ev_nid_postfix(Icu::ByteSink* self);
char* APS5_VABI _ZN6icu_688ByteSink15GetAppendBufferEiiPciPi_nid_postfix(
    Icu::ByteSink* self, std::int32_t minCapacity, std::int32_t desiredCapacityHint,
    char* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity);
void APS5_VABI _ZN6icu_688ByteSink5FlushEv_nid_postfix(Icu::ByteSink* self);

void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkC1EPci_nid_postfix(Icu::CheckedArrayByteSink* self, char* outbuf, std::int32_t capacity);
void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkC2EPci_nid_postfix(Icu::CheckedArrayByteSink* self, char* outbuf, std::int32_t capacity);
void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD0Ev_nid_postfix(Icu::CheckedArrayByteSink* self);
void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD1Ev_nid_postfix(Icu::CheckedArrayByteSink* self);
void APS5_VABI _ZN6icu_6820CheckedArrayByteSinkD2Ev_nid_postfix(Icu::CheckedArrayByteSink* self);
Icu::CheckedArrayByteSink* APS5_VABI _ZN6icu_6820CheckedArrayByteSink5ResetEv_nid_postfix(Icu::CheckedArrayByteSink* self);
void APS5_VABI _ZN6icu_6820CheckedArrayByteSink6AppendEPKci_nid_postfix(Icu::CheckedArrayByteSink* self, const char* bytes, std::int32_t n);
char* APS5_VABI _ZN6icu_6820CheckedArrayByteSink15GetAppendBufferEiiPciPi_nid_postfix(
    Icu::CheckedArrayByteSink* self, std::int32_t minCapacity, std::int32_t desiredCapacityHint,
    char* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity);

void APS5_VABI _ZN6icu_6810AppendableD0Ev_nid_postfix(Icu::Appendable* self);
void APS5_VABI _ZN6icu_6810AppendableD1Ev_nid_postfix(Icu::Appendable* self);
void APS5_VABI _ZN6icu_6810AppendableD2Ev_nid_postfix(Icu::Appendable* self);
std::int8_t APS5_VABI _ZN6icu_6810Appendable15appendCodePointEi_nid_postfix(Icu::Appendable* self, std::int32_t c);
std::int8_t APS5_VABI _ZN6icu_6810Appendable12appendStringEPKDsi_nid_postfix(Icu::Appendable* self, const char16_t* s, std::int32_t length);
std::int8_t APS5_VABI _ZN6icu_6810Appendable21reserveAppendCapacityEi_nid_postfix(Icu::Appendable* self, std::int32_t appendCapacity);
char16_t* APS5_VABI _ZN6icu_6810Appendable15getAppendBufferEiiPDsiPi_nid_postfix(
    Icu::Appendable* self, std::int32_t minCapacity, std::int32_t desiredCapacityHint,
    char16_t* scratch, std::int32_t scratchCapacity, std::int32_t* resultCapacity);

}
