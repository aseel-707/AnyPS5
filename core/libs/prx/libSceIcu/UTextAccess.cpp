// Derived from icu4c/source/common/utext.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): the UText
// framework, the UChar string provider and the accessors below.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/utext.cpp
//
// The upstream file's notice, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//
//   Copyright (C) 2005-2016, International Business Machines
//   Corporation and others.  All Rights Reserved.

#include "prx/libSceIcu/UTextAccess.hpp"
#include "prx/libSceIcu/include/InventoryExports.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libSceIcu/TerminateBuffer.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utf16.h"
#include <string>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

#undef utext_close
#undef utext_setup

static_assert(sizeof(UText) == 144);
static_assert(offsetof(UText, magic) == 0);
static_assert(offsetof(UText, flags) == 4);
static_assert(offsetof(UText, extraSize) == 24);
static_assert(offsetof(UText, chunkNativeStart) == 32);
static_assert(offsetof(UText, chunkContents) == 48);
static_assert(offsetof(UText, pFuncs) == 56);
static_assert(offsetof(UText, pExtra) == 64);
static_assert(offsetof(UText, context) == 72);
static_assert(offsetof(UText, a) == 112);
static_assert(offsetof(UTextFuncs, clone) == 16);
static_assert(offsetof(UTextFuncs, nativeLength) == 24);
static_assert(offsetof(UTextFuncs, access) == 32);
static_assert(offsetof(UTextFuncs, extract) == 40);
static_assert(offsetof(UTextFuncs, replace) == 48);
static_assert(offsetof(UTextFuncs, copy) == 56);
static_assert(offsetof(UTextFuncs, mapOffsetToNative) == 64);
static_assert(offsetof(UTextFuncs, mapNativeIndexToUTF16) == 72);
static_assert(offsetof(UTextFuncs, close) == 80);

namespace {

constexpr std::uint32_t Magic = 0x345ad82c;
constexpr std::int32_t ProviderOwnsText = 1 << 5;
constexpr std::int32_t MemoryAllocationError = 7;
bool Failed(const std::int32_t* status) {
    return status == nullptr || *status > 0;
}

std::int32_t Pin(std::int64_t& index, std::int64_t limit) {
    if (index < 0) {
        index = 0;
    } else if (index > limit) {
        index = limit;
    }
    return static_cast<std::int32_t>(index);
}

void AdjustPointer(UText* destination, const void** pointer, const UText* source) {
    auto* target = reinterpret_cast<char*>(const_cast<void*>(*pointer));
    auto* destinationBase = reinterpret_cast<char*>(destination);
    auto* sourceBase = reinterpret_cast<const char*>(source);
    if (target >= reinterpret_cast<const char*>(source->pExtra) &&
        target < reinterpret_cast<const char*>(source->pExtra) + source->extraSize) {
        *pointer = reinterpret_cast<char*>(destination->pExtra) +
            (target - reinterpret_cast<const char*>(source->pExtra));
    } else if (target >= sourceBase && target < sourceBase + source->sizeOfStruct) {
        *pointer = destinationBase + (target - sourceBase);
    }
}

UText* ShallowClone(UText* destination, const UText* source, std::int32_t* status) {
    if (Failed(status)) return nullptr;
    const std::int32_t extraSize = source->extraSize;
    destination = utext_setup(destination, extraSize, status);
    if (Failed(status)) return destination;
    void* destinationExtra = destination->pExtra;
    const std::int32_t flags = destination->flags;
    std::int32_t copySize = source->sizeOfStruct;
    if (copySize > destination->sizeOfStruct) copySize = destination->sizeOfStruct;
    std::memcpy(destination, source, static_cast<std::size_t>(copySize));
    destination->pExtra = static_cast<UText*>(destinationExtra);
    destination->flags = flags;
    if (extraSize > 0 && source->pExtra != nullptr) {
        std::memcpy(destination->pExtra, source->pExtra, static_cast<std::size_t>(extraSize));
    }
    AdjustPointer(destination, &destination->context, source);
    AdjustPointer(destination, &destination->p, source);
    AdjustPointer(destination, &destination->q, source);
    AdjustPointer(destination, &destination->r, source);
    AdjustPointer(destination, reinterpret_cast<const void**>(&destination->chunkContents), source);
    destination->providerProperties &= ~ProviderOwnsText;
    return destination;
}

struct IteratorPrefix {
    const void* const* table;
    std::int32_t length;
    std::int32_t position;
    std::int32_t start;
    std::int32_t end;
};

static_assert(sizeof(IteratorPrefix) == 24);

IteratorPrefix ReadIterator(const void* iterator) {
    IteratorPrefix prefix{};
    if (!GuestCopyIn_nid_no_patch(&prefix, iterator, sizeof(prefix)) || !prefix.table) APS5_INVALID_ARG_EX;
    return prefix;
}

template <class Function>
Function IteratorMember(const IteratorPrefix& iterator, std::size_t slot) {
    Function member = nullptr;
    if (!GuestCopyIn_nid_no_patch(&member, iterator.table + slot, sizeof(member)) || !member) APS5_INVALID_ARG_EX;
    return member;
}

void ReleaseIterator(const void* iterator) {
    using Destroy = void (APS5_VABI*)(void*);
    if (iterator) IteratorMember<Destroy>(ReadIterator(iterator), 1)(const_cast<void*>(iterator));
}

void APS5_VABI IteratorClose(UText* text) {
    const auto* owned = text->r;
    text->r = nullptr;
    ReleaseIterator(owned);
}

std::int64_t APS5_VABI IteratorLength(UText* text) {
    return text->a;
}

constexpr std::int32_t IteratorChunk = 16;

std::int8_t APS5_VABI IteratorAccess(UText* text, std::int64_t index, std::int8_t forward) {
    using Seek = char16_t (APS5_VABI*)(void*, std::int32_t);
    using Next = char16_t (APS5_VABI*)(void*);
    std::int64_t clipped = static_cast<std::int32_t>(index);
    const auto position = Pin(clipped, text->a);
    const auto required = position > 0 && (!forward || position == text->a) ? position - 1 : position;
    const auto start = required - required % IteratorChunk;
    if (text->chunkNativeStart != start) {
        auto* iterator = const_cast<void*>(text->context);
        const auto prefix = ReadIterator(iterator);
        const auto seek = IteratorMember<Seek>(prefix, 15);
        const auto next = IteratorMember<Next>(prefix, 5);
        auto* buffer = reinterpret_cast<char16_t*>(text->pExtra);
        if (buffer == text->chunkContents) buffer += IteratorChunk;
        seek(iterator, start);
        const auto remaining = text->a - start;
        for (std::int32_t i = 0; i < IteratorChunk; ++i) {
            buffer[i] = next(iterator);
            if (i > remaining) break;
        }
        text->chunkContents = buffer;
        text->chunkLength = static_cast<std::int32_t>(remaining < IteratorChunk ? remaining : IteratorChunk);
        text->chunkNativeStart = start;
        text->chunkNativeLimit = text->chunkNativeStart + text->chunkLength;
        text->nativeIndexingLimit = text->chunkLength;
    }
    text->chunkOffset = position - start;
    return forward ? text->chunkOffset < text->chunkLength : text->chunkOffset > 0;
}

std::int32_t APS5_VABI IteratorExtract(UText* text, std::int64_t start, std::int64_t limit, char16_t* out,
                                      std::int32_t capacity, std::int32_t* status) {
    if (Failed(status)) return 0;
    if (capacity < 0 || (!out && capacity) || start > limit) {
        *status = Icu::IllegalArgument;
        return 0;
    }
    using Seek = std::int32_t (APS5_VABI*)(void*, std::int32_t);
    using Next = std::int32_t (APS5_VABI*)(void*);
    auto* iterator = const_cast<void*>(text->context);
    const auto prefix = ReadIterator(iterator);
    const auto end = Pin(limit, text->a);
    IteratorMember<Seek>(prefix, 16)(iterator, Pin(start, text->a));
    std::int64_t pos = ReadIterator(iterator).position;
    if (pos < 0 || pos > text->a) APS5_INVALID_ARG_EX;
    const auto next = IteratorMember<Next>(prefix, 6);
    auto copied = pos;
    std::u16string prefixUnits;
    std::int32_t needed = 0;
    while (pos < end) {
        const auto cp = next(iterator);
        if (static_cast<std::uint32_t>(cp) > 0x10ffffu) APS5_INVALID_ARG_EX;
        const auto size = U16_LENGTH(cp);
        if (size > text->a - pos) APS5_INVALID_ARG_EX;
        pos += size;
        if (size > capacity - needed) {
            needed += size;
            *status = Icu::BufferOverflow;
            continue;
        }
        char16_t units[2];
        std::int32_t count = 0;
        U16_APPEND_UNSAFE(units, count, cp);
        prefixUnits.append(units, count);
        needed += count;
        copied = pos;
    }
    IteratorAccess(text, copied, true);
    if (!prefixUnits.empty() && !GuestCopyOut_nid_no_patch(out, prefixUnits.data(), prefixUnits.size() * sizeof(*out))) {
        APS5_INVALID_ARG_EX;
    }
    u_terminateUChars_nid_postfix(out, capacity, needed, status);
    return needed;
}

UText* APS5_VABI IteratorClone(UText* destination, const UText* source, std::int8_t deep, std::int32_t* status) {
    if (Failed(status)) return nullptr;
    if (deep) {
        *status = Icu::UnsupportedError;
        return nullptr;
    }
    if (destination) {
        if (!GuestWritable_nid_no_patch(destination, sizeof(*destination))) APS5_INVALID_ARG_EX;
        if (destination->magic != Magic || destination->sizeOfStruct < static_cast<std::int32_t>(sizeof(UText))) {
            *status = Icu::IllegalArgument;
            return destination;
        }
    }
    using Clone = void* (APS5_VABI*)(const void*);
    auto* copy = IteratorMember<Clone>(ReadIterator(source->context), 8)(source->context);
    if (!copy) {
        *status = MemoryAllocationError;
        return nullptr;
    }
    UText* result = nullptr;
    try {
        UText staged{};
        alignas(std::max_align_t) char16_t chunks[2 * IteratorChunk]{};
        staged.magic = Magic;
        staged.sizeOfStruct = sizeof(staged);
        staged.extraSize = sizeof(chunks);
        staged.pExtra = reinterpret_cast<UText*>(chunks);
        utext_openCharacterIterator_nid_postfix(&staged, copy, status);
        if (!Failed(status)) {
            const auto index = destination == source ? 0 : utext_getNativeIndex_nid_postfix(source);
            utext_setNativeIndex_nid_postfix(&staged, index);
            staged.r = copy;
            result = ShallowClone(destination, &staged, status);
            if (!Failed(status)) return result;
        }
    } catch (...) {
        ReleaseIterator(copy);
        throw;
    }
    ReleaseIterator(copy);
    return result;
}

const UTextFuncs IteratorFunctions{
    sizeof(UTextFuncs), 0, 0, 0, IteratorClone, IteratorLength, IteratorAccess, IteratorExtract,
    nullptr, nullptr, nullptr, nullptr, IteratorClose, nullptr, nullptr, nullptr
};

}

extern "C" {

UText* APS5_VABI utext_openCharacterIterator_nid_postfix(UText* text, void* iterator, std::int32_t* status) {
    if (!status) return nullptr;
    std::int32_t incoming;
    if (!GuestCopyIn_nid_no_patch(&incoming, status, sizeof(incoming))) APS5_INVALID_ARG_EX;
    if (incoming > 0) return nullptr;
    if (!GuestWritable_nid_no_patch(status, sizeof(*status))) APS5_INVALID_ARG_EX;
    if (!iterator) {
        *status = Icu::IllegalArgument;
        return nullptr;
    }
    const auto prefix = ReadIterator(iterator);
    if (prefix.start > 0) {
        *status = Icu::UnsupportedError;
        return nullptr;
    }
    if (prefix.start < 0 || prefix.end < 0 || prefix.end > prefix.length) {
        *status = Icu::IllegalArgument;
        return nullptr;
    }
    if (text && !GuestWritable_nid_no_patch(text, sizeof(*text))) APS5_INVALID_ARG_EX;
    text = utext_setup(text, 2 * IteratorChunk * sizeof(char16_t), status);
    if (Failed(status)) return text;
    text->pFuncs = &IteratorFunctions;
    text->context = iterator;
    text->a = prefix.end;
    text->p = text->pExtra;
    text->q = reinterpret_cast<char16_t*>(text->pExtra) + IteratorChunk;
    text->b = text->c = -1;
    text->chunkContents = reinterpret_cast<char16_t*>(text->pExtra);
    text->chunkNativeStart = -1;
    text->chunkOffset = text->nativeIndexingLimit = 1;
    return text;
}

}
