#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

namespace {

constexpr std::int32_t IllegalArgumentError = 1;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t UnsupportedError = 16;

bool Failed(const UEnumeration* enumeration, std::int32_t* status) {
    if (!enumeration) return true;
    if (!status) APS5_INVALID_ARG_EX;
    return *status > 0;
}

template <typename TChar>
struct StringsEnumeration {
    UEnumeration base{};
    const TChar* const* strings = nullptr;
    std::int32_t count = 0;
    std::int32_t index = 0;
    std::string narrowScratch;
    std::u16string wideScratch;
};

template <typename TChar>
void APS5_VABI CloseStrings_nid_no_patch(UEnumeration* enumeration) {
    delete reinterpret_cast<StringsEnumeration<TChar>*>(enumeration);
}

template <typename TChar>
std::int32_t APS5_VABI CountStrings_nid_no_patch(UEnumeration* enumeration, std::int32_t*) {
    return reinterpret_cast<StringsEnumeration<TChar>*>(enumeration)->count;
}

template <typename TChar>
void APS5_VABI ResetStrings_nid_no_patch(UEnumeration* enumeration, std::int32_t*) {
    reinterpret_cast<StringsEnumeration<TChar>*>(enumeration)->index = 0;
}

const char* APS5_VABI NextCharString_nid_no_patch(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t*) {
    auto* state = reinterpret_cast<StringsEnumeration<char>*>(enumeration);
    if (state->index >= state->count) return nullptr;
    const char* item = state->strings[state->index++];
    if (resultLength) *resultLength = item ? static_cast<std::int32_t>(std::strlen(item)) : 0;
    return item;
}

const char16_t* APS5_VABI UnextCharString_nid_no_patch(UEnumeration* enumeration, std::int32_t* resultLength,
                                                       std::int32_t* status) {
    auto* state = reinterpret_cast<StringsEnumeration<char>*>(enumeration);
    std::int32_t length = 0;
    const char* item = NextCharString_nid_no_patch(enumeration, &length, status);
    if (!item) return nullptr;
    state->wideScratch.resize(static_cast<std::size_t>(length));
    for (std::int32_t i = 0; i < length; ++i) {
        state->wideScratch[static_cast<std::size_t>(i)] = static_cast<char16_t>(static_cast<unsigned char>(item[i]));
    }
    if (resultLength) *resultLength = length;
    return state->wideScratch.c_str();
}

const char16_t* APS5_VABI NextUCharString_nid_no_patch(UEnumeration* enumeration, std::int32_t* resultLength, std::int32_t*) {
    auto* state = reinterpret_cast<StringsEnumeration<char16_t>*>(enumeration);
    if (state->index >= state->count) return nullptr;
    const char16_t* item = state->strings[state->index++];
    if (resultLength) *resultLength = item ? static_cast<std::int32_t>(std::char_traits<char16_t>::length(item)) : 0;
    return item;
}

const char* APS5_VABI NextNarrowUCharString_nid_no_patch(UEnumeration* enumeration, std::int32_t* resultLength,
                                                         std::int32_t* status) {
    auto* state = reinterpret_cast<StringsEnumeration<char16_t>*>(enumeration);
    std::int32_t length = 0;
    const char16_t* item = NextUCharString_nid_no_patch(enumeration, &length, status);
    if (!item) return nullptr;
    state->narrowScratch.resize(static_cast<std::size_t>(length));
    for (std::int32_t i = 0; i < length; ++i) {
        state->narrowScratch[static_cast<std::size_t>(i)] = static_cast<char>(item[i] & 0xFFu);
    }
    if (resultLength) *resultLength = length;
    return state->narrowScratch.c_str();
}

} // namespace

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

const char16_t* APS5_VABI uenum_unextDefault_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength,
                                                         std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    std::int32_t length = 0;
    const char* bytes = uenum_next_nid_postfix(enumeration, &length, status);
    if (*status > 0 || !bytes) return nullptr;
    const std::size_t units = static_cast<std::size_t>(length) + 1;
    auto* buffer = static_cast<char16_t*>(malloc_nid_postfix(units * sizeof(char16_t)));
    if (!buffer) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    for (std::int32_t i = 0; i < length; ++i) {
        buffer[i] = static_cast<char16_t>(static_cast<unsigned char>(bytes[i]));
    }
    buffer[length] = 0;
    if (enumeration->baseContext) free_nid_postfix(enumeration->baseContext);
    enumeration->baseContext = buffer;
    if (resultLength) *resultLength = length;
    return buffer;
}

const char* APS5_VABI uenum_nextDefault_nid_postfix(UEnumeration* enumeration, std::int32_t* resultLength,
                                                    std::int32_t* status) {
    if (Failed(enumeration, status)) return nullptr;
    std::int32_t length = 0;
    const char16_t* units = uenum_unext_nid_postfix(enumeration, &length, status);
    if (*status > 0 || !units) return nullptr;
    auto* buffer = static_cast<char*>(malloc_nid_postfix(static_cast<std::size_t>(length) + 1));
    if (!buffer) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    for (std::int32_t i = 0; i < length; ++i) {
        buffer[i] = static_cast<char>(units[i] & 0xFFu);
    }
    buffer[length] = '\0';
    if (enumeration->baseContext) free_nid_postfix(enumeration->baseContext);
    enumeration->baseContext = buffer;
    if (resultLength) *resultLength = length;
    return buffer;
}

UEnumeration* APS5_VABI uenum_openCharStringsEnumeration_nid_postfix(const char* const* strings, std::int32_t count,
                                                                     std::int32_t* status) {
    if (!status) APS5_INVALID_ARG_EX;
    if (*status > 0) return nullptr;
    if (count < 0 || (count > 0 && !strings)) {
        *status = IllegalArgumentError;
        return nullptr;
    }
    auto* state = new (std::nothrow) StringsEnumeration<char>();
    if (!state) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    state->base.baseContext = nullptr;
    state->base.context = state;
    state->base.close = CloseStrings_nid_no_patch<char>;
    state->base.count = CountStrings_nid_no_patch<char>;
    state->base.uNext = UnextCharString_nid_no_patch;
    state->base.next = NextCharString_nid_no_patch;
    state->base.reset = ResetStrings_nid_no_patch<char>;
    state->strings = strings;
    state->count = count;
    state->index = 0;
    return &state->base;
}

UEnumeration* APS5_VABI uenum_openUCharStringsEnumeration_nid_postfix(const char16_t* const* strings, std::int32_t count,
                                                                      std::int32_t* status) {
    if (!status) APS5_INVALID_ARG_EX;
    if (*status > 0) return nullptr;
    if (count < 0 || (count > 0 && !strings)) {
        *status = IllegalArgumentError;
        return nullptr;
    }
    auto* state = new (std::nothrow) StringsEnumeration<char16_t>();
    if (!state) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    state->base.baseContext = nullptr;
    state->base.context = state;
    state->base.close = CloseStrings_nid_no_patch<char16_t>;
    state->base.count = CountStrings_nid_no_patch<char16_t>;
    state->base.uNext = NextUCharString_nid_no_patch;
    state->base.next = NextNarrowUCharString_nid_no_patch;
    state->base.reset = ResetStrings_nid_no_patch<char16_t>;
    state->strings = strings;
    state->count = count;
    state->index = 0;
    return &state->base;
}

}
