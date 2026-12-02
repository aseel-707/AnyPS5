#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace {

constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t UnsupportedError = 16;
constexpr std::int32_t BufferPadding = 8;

struct UEnumBuffer {
    std::int32_t len;
    char data;
};

struct UCharStringEnumeration {
    UEnumeration uenum;
    std::int32_t index;
    std::int32_t count;
};

static_assert(offsetof(UCharStringEnumeration, uenum) == 0);

bool Failed(const UEnumeration* enumeration, std::int32_t* status) {
    if (!enumeration) return true;
    if (!status) APS5_INVALID_ARG_EX;
    return *status > 0;
}

void* GetBuffer(UEnumeration* enumeration, std::int32_t capacity) {
    if (enumeration->baseContext) {
        auto* buffer = static_cast<UEnumBuffer*>(enumeration->baseContext);
        if (buffer->len < capacity) {
            const std::int32_t newCapacity = capacity + BufferPadding;
            auto* grown = static_cast<UEnumBuffer*>(
                realloc_nid_postfix(enumeration->baseContext, sizeof(std::int32_t) + static_cast<std::size_t>(newCapacity)));
            if (!grown) return nullptr;
            grown->len = newCapacity;
            enumeration->baseContext = grown;
            return &grown->data;
        }
        return &buffer->data;
    }
    const std::int32_t newCapacity = capacity + BufferPadding;
    auto* buffer = static_cast<UEnumBuffer*>(malloc_nid_postfix(sizeof(std::int32_t) + static_cast<std::size_t>(newCapacity)));
    if (!buffer) return nullptr;
    buffer->len = newCapacity;
    enumeration->baseContext = buffer;
    return &buffer->data;
}

void APS5_VABI UCharStrEnumClose(UEnumeration* enumeration) {
    free_nid_postfix(enumeration);
}

std::int32_t APS5_VABI UCharStrEnumCount(UEnumeration* enumeration, std::int32_t*) {
    return reinterpret_cast<UCharStringEnumeration*>(enumeration)->count;
}

const char16_t* APS5_VABI UCharStrEnumUNext(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t*) {
    auto* e = reinterpret_cast<UCharStringEnumeration*>(enumeration);
    if (e->index >= e->count) return nullptr;
    const char16_t* result = static_cast<const char16_t* const*>(e->uenum.context)[e->index++];
    if (resultLength) {
        *resultLength = static_cast<std::int32_t>(std::char_traits<char16_t>::length(result));
    }
    return result;
}

const char* APS5_VABI UCharStrEnumNext(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t*) {
    auto* e = reinterpret_cast<UCharStringEnumeration*>(enumeration);
    if (e->index >= e->count) return nullptr;
    const char* result = static_cast<const char* const*>(e->uenum.context)[e->index++];
    if (resultLength) {
        *resultLength = static_cast<std::int32_t>(std::strlen(result));
    }
    return result;
}

void APS5_VABI UCharStrEnumReset(UEnumeration* enumeration, std::int32_t*) {
    reinterpret_cast<UCharStringEnumeration*>(enumeration)->index = 0;
}

constexpr UEnumeration CharStringsVTable{
    nullptr,
    nullptr,
    UCharStrEnumClose,
    UCharStrEnumCount,
    uenum_unextDefault_nid_postfix,
    UCharStrEnumNext,
    UCharStrEnumReset,
};

constexpr UEnumeration UCharStringsVTable{
    nullptr,
    nullptr,
    UCharStrEnumClose,
    UCharStrEnumCount,
    UCharStrEnumUNext,
    uenum_nextDefault_nid_postfix,
    UCharStrEnumReset,
};

UEnumeration* OpenStringsEnumeration(const void* strings, std::int32_t count, std::int32_t* status, const UEnumeration& vtable) {
    if (!status) APS5_INVALID_ARG_EX;
    if (*status > 0 || count < 0 || (count > 0 && !strings)) return nullptr;
    auto* result = static_cast<UCharStringEnumeration*>(malloc_nid_postfix(sizeof(UCharStringEnumeration)));
    if (!result) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    result->uenum = vtable;
    result->uenum.context = const_cast<void*>(strings);
    result->index = 0;
    result->count = count;
    return &result->uenum;
}

}

extern "C" {

void APS5_VABI uenum_close_nid_postfix(UEnumeration* enumeration) {
    if (!enumeration) return;
    if (!enumeration->close) {
        free_nid_postfix(enumeration);
        return;
    }
    if (enumeration->baseContext) free_nid_postfix(enumeration->baseContext);
    enumeration->close(enumeration);
}

std::int32_t APS5_VABI uenum_count_nid_postfix(UEnumeration* enumeration, std::int32_t* status) {
    if (Failed(enumeration, status)) return -1;
    if (enumeration->count) return enumeration->count(enumeration, status);
    *status = UnsupportedError;
    return -1;
}

const char16_t* APS5_VABI uenum_unext_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    if (enumeration->uNext) return enumeration->uNext(enumeration, resultLength, status);
    *status = UnsupportedError;
    return nullptr;
}

const char* APS5_VABI uenum_next_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    if (!enumeration->next) {
        *status = UnsupportedError;
        return nullptr;
    }
    std::int32_t ignoredLength = 0;
    return enumeration->next(enumeration, resultLength ? resultLength : &ignoredLength, status);
}

void APS5_VABI uenum_reset_nid_postfix(UEnumeration* enumeration, std::int32_t* status) {
    if (Failed(enumeration, status)) return;
    if (enumeration->reset) {
        enumeration->reset(enumeration, status);
        return;
    }
    *status = UnsupportedError;
}

const char16_t* APS5_VABI uenum_unextDefault_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    char16_t* ustr = nullptr;
    std::int32_t len = 0;
    if (enumeration->next) {
        const char* cstr = enumeration->next(enumeration, &len, status);
        if (cstr) {
            ustr = static_cast<char16_t*>(GetBuffer(enumeration, (len + 1) * static_cast<std::int32_t>(sizeof(char16_t))));
            if (!ustr) {
                *status = MemoryAllocationError;
            } else {
                u_charsToUChars_nid_postfix(cstr, ustr, len + 1);
            }
        }
    } else {
        *status = UnsupportedError;
    }
    if (resultLength) {
        *resultLength = len;
    }
    return ustr;
}

const char* APS5_VABI uenum_nextDefault_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    if (!enumeration->uNext) {
        *status = UnsupportedError;
        return nullptr;
    }
    std::int32_t len = 0;
    std::int32_t* lengthPtr = resultLength ? resultLength : &len;
    const char16_t* tempUCharVal = enumeration->uNext(enumeration, lengthPtr, status);
    if (!tempUCharVal) return nullptr;
    auto* tempCharVal = static_cast<char*>(GetBuffer(enumeration, (*lengthPtr + 1) * static_cast<std::int32_t>(sizeof(char))));
    if (!tempCharVal) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    u_UCharsToChars_nid_postfix(tempUCharVal, tempCharVal, *lengthPtr + 1);
    return tempCharVal;
}

UEnumeration* APS5_VABI uenum_openCharStringsEnumeration_nid_postfix(const char* const* strings, std::int32_t count, std::int32_t* status) {
    return OpenStringsEnumeration(strings, count, status, CharStringsVTable);
}

UEnumeration* APS5_VABI uenum_openUCharStringsEnumeration_nid_postfix(const char16_t* const* strings, std::int32_t count, std::int32_t* status) {
    return OpenStringsEnumeration(strings, count, status, UCharStringsVTable);
}

}
