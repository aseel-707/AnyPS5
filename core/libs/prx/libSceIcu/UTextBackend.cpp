#include "prx/libSceIcu/UTextBackend.hpp"
#include "unicode/unistr.h"
#include "unicode/utext.h"
#include <cstdint>
#include <memory>
#include <new>

namespace Icu::UTextBackend {

struct Handle {
    UText* ut = nullptr;
    std::shared_ptr<icu::UnicodeString> ownedString;
};

namespace {

void ExportState(const UText* ut, ChunkState* state) {
    if (!ut || !state) return;
    state->providerProperties = ut->providerProperties;
    state->chunkNativeLimit = ut->chunkNativeLimit;
    state->nativeIndexingLimit = ut->nativeIndexingLimit;
    state->chunkNativeStart = ut->chunkNativeStart;
    state->chunkOffset = ut->chunkOffset;
    state->chunkLength = ut->chunkLength;
    state->chunkContents = ut->chunkContents;
}

void ImportState(UText* ut, const ChunkState& state) {
    if (!ut) return;
    ut->providerProperties = state.providerProperties;
    ut->chunkOffset = state.chunkOffset;
}

}

Handle* OpenUTF8(const char* source, std::int64_t length, ChunkState* state, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UText* ut = utext_openUTF8(nullptr, source, length, &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !ut) {
        if (ut) utext_close(ut);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{ut, nullptr};
    if (!handle) {
        utext_close(ut);
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    ExportState(ut, state);
    return handle;
}

Handle* OpenUChars(const char16_t* source, std::int64_t length, ChunkState* state, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    UText* ut = utext_openUChars(nullptr, source, length, &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !ut) {
        if (ut) utext_close(ut);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{ut, nullptr};
    if (!handle) {
        utext_close(ut);
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    ExportState(ut, state);
    return handle;
}

Handle* OpenConstUnicodeString(const char16_t* source, std::int32_t length, ChunkState* state, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    std::shared_ptr<icu::UnicodeString> alias;
    if (length > 0 && source != nullptr) {
        alias.reset(new icu::UnicodeString(false, source, length));
    } else {
        alias.reset(new icu::UnicodeString());
    }
    if (!alias) {
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    UText* ut = utext_openConstUnicodeString(nullptr, alias.get(), &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !ut) {
        if (ut) utext_close(ut);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{ut, std::move(alias)};
    if (!handle) {
        utext_close(ut);
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    ExportState(ut, state);
    return handle;
}

Handle* Clone(const Handle* source, const ChunkState& sourceState, bool deep, ChunkState* destState, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    if (!source || !source->ut) {
        *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        return nullptr;
    }
    ImportState(source->ut, sourceState);
    UText* cloned = utext_clone(nullptr, source->ut, deep ? true : false, false, &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !cloned) {
        if (cloned) utext_close(cloned);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{cloned, deep ? std::shared_ptr<icu::UnicodeString>{} : source->ownedString};
    if (!handle) {
        utext_close(cloned);
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    ExportState(cloned, destState);
    return handle;
}

const void* Context(const Handle* handle) {
    return (handle && handle->ut) ? handle->ut->context : nullptr;
}

std::int64_t NativeLength(Handle* handle, ChunkState* state) {
    ImportState(handle->ut, *state);
    const std::int64_t length = utext_nativeLength(handle->ut);
    ExportState(handle->ut, state);
    return length;
}

bool Access(Handle* handle, std::int64_t nativeIndex, bool forward, ChunkState* state) {
    ImportState(handle->ut, *state);
    const bool ok = handle->ut->pFuncs->access(handle->ut, nativeIndex, forward ? true : false) != 0;
    ExportState(handle->ut, state);
    return ok;
}

std::int32_t Extract(Handle* handle, std::int64_t start, std::int64_t limit, char16_t* dest, std::int32_t destCapacity,
                     ChunkState* state, std::int32_t* status) {
    ImportState(handle->ut, *state);
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t length = utext_extract(handle->ut, start, limit, dest, destCapacity, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
    return length;
}

std::int32_t Replace(Handle* handle, std::int64_t start, std::int64_t limit, const char16_t* replacement,
                     std::int32_t replacementLength, ChunkState* state, std::int32_t* status) {
    ImportState(handle->ut, *state);
    auto local = static_cast<UErrorCode>(*status);
    const std::int32_t delta = utext_replace(handle->ut, start, limit, replacement, replacementLength, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
    return delta;
}

void Copy(Handle* handle, std::int64_t start, std::int64_t limit, std::int64_t destIndex, bool move,
          ChunkState* state, std::int32_t* status) {
    ImportState(handle->ut, *state);
    auto local = static_cast<UErrorCode>(*status);
    utext_copy(handle->ut, start, limit, destIndex, move ? true : false, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
}

std::int64_t MapOffsetToNative(const Handle* handle, const ChunkState& state) {
    ImportState(handle->ut, state);
    return handle->ut->pFuncs->mapOffsetToNative(handle->ut);
}

std::int32_t MapNativeIndexToUTF16(const Handle* handle, const ChunkState& state, std::int64_t nativeIndex) {
    ImportState(handle->ut, state);
    return handle->ut->pFuncs->mapNativeIndexToUTF16(handle->ut, nativeIndex);
}

void Close(Handle* handle) {
    if (!handle) return;
    if (handle->ut) {
        utext_close(handle->ut);
        handle->ut = nullptr;
    }
    delete handle;
}

}
