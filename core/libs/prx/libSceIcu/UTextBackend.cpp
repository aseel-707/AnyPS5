#include "prx/libSceIcu/UTextBackend.hpp"
#include "unicode/unistr.h"
#include "unicode/utext.h"
#include <climits>
#include <cstdint>
#include <memory>
#include <new>
#include <string>

namespace Icu::UTextBackend {

struct Handle {
    UText* ut = nullptr;
    ProviderKind kind = ProviderKind::Utf8;
    std::shared_ptr<icu::UnicodeString> ownedString;
    std::shared_ptr<std::string> ownedUtf8;
    std::shared_ptr<std::u16string> ownedUChars;
};

namespace {

constexpr std::int32_t WritableBit = 1 << UTEXT_PROVIDER_WRITABLE;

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

bool ValidateChunkBounds(const UText* ut, const ChunkState& state) {
    if (!ut) return false;
    if (state.chunkOffset < 0 || state.chunkOffset > ut->chunkLength) return false;
    if (state.chunkLength != ut->chunkLength) return false;
    if (state.chunkNativeStart != ut->chunkNativeStart) return false;
    if (state.chunkNativeLimit != ut->chunkNativeLimit) return false;
    if (state.nativeIndexingLimit != ut->nativeIndexingLimit) return false;
    if (state.chunkContents != ut->chunkContents) return false;
    return true;
}

bool RefreshOwnedChunk(const Handle* handle) {
    if (!handle || !handle->ut) return false;
    if (handle->kind != ProviderKind::ConstUnicodeString || !handle->ownedString) return false;
    const char16_t* liveBuf = handle->ownedString->getBuffer();
    const std::int32_t liveLen = handle->ownedString->length();
    if (handle->ut->chunkContents == liveBuf && handle->ut->chunkLength == liveLen &&
        handle->ut->chunkNativeLimit == liveLen && handle->ut->nativeIndexingLimit == liveLen) {
        return false;
    }
    handle->ut->chunkContents = liveBuf;
    handle->ut->chunkLength = liveLen;
    handle->ut->chunkNativeStart = 0;
    handle->ut->chunkNativeLimit = liveLen;
    handle->ut->nativeIndexingLimit = liveLen;
    if (handle->ut->chunkOffset > liveLen) {
        handle->ut->chunkOffset = liveLen;
    }
    if (handle->ut->chunkOffset < 0) {
        handle->ut->chunkOffset = 0;
    }
    return true;
}

bool ValidateAndImportCursor(const Handle* handle, const ChunkState& state) {
    if (!handle || !ValidateChunkBounds(handle->ut, state)) return false;
    handle->ut->chunkOffset = state.chunkOffset;
    return true;
}

bool ValidateImportAndRefresh(Handle* handle, const ChunkState& state) {
    if (!ValidateAndImportCursor(handle, state)) return false;
    RefreshOwnedChunk(handle);
    return true;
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
    auto* handle = new (std::nothrow) Handle{ut, ProviderKind::Utf8, nullptr, nullptr, nullptr};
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
    auto* handle = new (std::nothrow) Handle{ut, ProviderKind::UChars, nullptr, nullptr, nullptr};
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
    try {
        if (length > 0 && source != nullptr) {
            alias = std::make_shared<icu::UnicodeString>(false, source, length);
        } else {
            alias = std::make_shared<icu::UnicodeString>();
        }
    } catch (const std::bad_alloc&) {
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    if (!alias || alias->isBogus()) {
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    UText* ut = utext_openConstUnicodeString(nullptr, alias.get(), &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !ut) {
        if (ut) utext_close(ut);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{ut, ProviderKind::ConstUnicodeString, std::move(alias), nullptr, nullptr};
    if (!handle) {
        utext_close(ut);
        *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
        return nullptr;
    }
    ExportState(ut, state);
    return handle;
}

Handle* Clone(const Handle* source, const ChunkState& sourceState, bool deep, ChunkState* destState, std::int32_t* status,
              bool* validState) {
    if (validState) *validState = true;
    auto local = static_cast<UErrorCode>(*status);
    if (!source || !source->ut) {
        if (validState) *validState = false;
        *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        return nullptr;
    }
    if (!ValidateAndImportCursor(source, sourceState)) {
        if (validState) *validState = false;
        return nullptr;
    }
    RefreshOwnedChunk(source);
    if (deep && source->kind == ProviderKind::Utf8) {
        const std::int64_t nativeLen = utext_nativeLength(source->ut);
        if (nativeLen < 0 || nativeLen > INT32_MAX) {
            *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
            return nullptr;
        }
        const std::int64_t currentIndex = utext_getNativeIndex(source->ut);
        std::shared_ptr<std::string> ownedUtf8;
        try {
            ownedUtf8 = std::make_shared<std::string>();
            if (nativeLen > 0) {
                const auto* srcPtr = static_cast<const char*>(source->ut->context);
                if (!srcPtr) {
                    *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
                    return nullptr;
                }
                ownedUtf8->assign(srcPtr, static_cast<std::size_t>(nativeLen));
            }
        } catch (const std::bad_alloc&) {
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        UText* cloned = utext_openUTF8(nullptr, ownedUtf8->c_str(), nativeLen, &local);
        *status = static_cast<std::int32_t>(local);
        if (U_FAILURE(local) || !cloned) {
            if (cloned) utext_close(cloned);
            return nullptr;
        }
        utext_setNativeIndex(cloned, currentIndex);
        auto* handle = new (std::nothrow) Handle{cloned, ProviderKind::Utf8, nullptr, std::move(ownedUtf8), nullptr};
        if (!handle) {
            utext_close(cloned);
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        ExportState(cloned, destState);
        return handle;
    }
    if (deep && source->kind == ProviderKind::UChars) {
        const std::int64_t nativeLen = utext_nativeLength(source->ut);
        if (nativeLen < 0 || nativeLen > INT32_MAX) {
            *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
            return nullptr;
        }
        const std::int64_t currentIndex = utext_getNativeIndex(source->ut);
        std::shared_ptr<std::u16string> ownedUChars;
        try {
            ownedUChars = std::make_shared<std::u16string>();
            if (nativeLen > 0) {
                const auto* srcPtr = static_cast<const char16_t*>(source->ut->context);
                if (!srcPtr) {
                    *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
                    return nullptr;
                }
                ownedUChars->assign(srcPtr, static_cast<std::size_t>(nativeLen));
            }
        } catch (const std::bad_alloc&) {
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        UText* cloned = utext_openUChars(nullptr, ownedUChars->c_str(), nativeLen, &local);
        *status = static_cast<std::int32_t>(local);
        if (U_FAILURE(local) || !cloned) {
            if (cloned) utext_close(cloned);
            return nullptr;
        }
        utext_setNativeIndex(cloned, currentIndex);
        auto* handle = new (std::nothrow) Handle{cloned, ProviderKind::UChars, nullptr, nullptr, std::move(ownedUChars)};
        if (!handle) {
            utext_close(cloned);
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        ExportState(cloned, destState);
        return handle;
    }
    if (deep && source->kind == ProviderKind::ConstUnicodeString) {
        const auto* srcString = static_cast<const icu::UnicodeString*>(source->ut->context);
        if (!srcString) {
            *status = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
            return nullptr;
        }
        const std::int64_t currentIndex = utext_getNativeIndex(source->ut);
        std::shared_ptr<icu::UnicodeString> ownedString;
        try {
            ownedString = std::make_shared<icu::UnicodeString>(*srcString);
        } catch (const std::bad_alloc&) {
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        if (!ownedString || ownedString->isBogus()) {
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        UText* cloned = utext_openUnicodeString(nullptr, ownedString.get(), &local);
        *status = static_cast<std::int32_t>(local);
        if (U_FAILURE(local) || !cloned) {
            if (cloned) utext_close(cloned);
            return nullptr;
        }
        utext_setNativeIndex(cloned, currentIndex);
        auto* handle = new (std::nothrow) Handle{cloned, ProviderKind::ConstUnicodeString, std::move(ownedString), nullptr, nullptr};
        if (!handle) {
            utext_close(cloned);
            *status = static_cast<std::int32_t>(U_MEMORY_ALLOCATION_ERROR);
            return nullptr;
        }
        ExportState(cloned, destState);
        return handle;
    }
    UText* cloned = utext_clone(nullptr, source->ut, false, false, &local);
    *status = static_cast<std::int32_t>(local);
    if (U_FAILURE(local) || !cloned) {
        if (cloned) utext_close(cloned);
        return nullptr;
    }
    auto* handle = new (std::nothrow) Handle{
        cloned,
        source->kind,
        source->ownedString,
        source->ownedUtf8,
        source->ownedUChars,
    };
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

ProviderKind Kind(const Handle* handle) {
    return handle ? handle->kind : ProviderKind::Utf8;
}

std::int32_t ProviderProperties(const Handle* handle) {
    return (handle && handle->ut) ? handle->ut->providerProperties : 0;
}

bool IsWritable(const Handle* handle) {
    return handle && handle->ut && (handle->ut->providerProperties & WritableBit) != 0;
}

void Freeze(Handle* handle, ChunkState* state) {
    if (!handle || !handle->ut) return;
    handle->ut->providerProperties &= ~WritableBit;
    ExportState(handle->ut, state);
}

bool ValidateCursor(const Handle* handle, const ChunkState& state) {
    return handle && ValidateChunkBounds(handle->ut, state);
}

bool ValidateAndRefreshCursor(Handle* handle, ChunkState* state, bool* refreshed) {
    if (refreshed) *refreshed = false;
    if (!handle || !state || !ValidateChunkBounds(handle->ut, *state)) return false;
    handle->ut->chunkOffset = state->chunkOffset;
    if (RefreshOwnedChunk(handle)) {
        ExportState(handle->ut, state);
        if (refreshed) *refreshed = true;
    }
    return true;
}

bool NativeLength(Handle* handle, ChunkState* state, std::int64_t* length) {
    if (!handle || !state || !length || !ValidateImportAndRefresh(handle, *state)) return false;
    *length = utext_nativeLength(handle->ut);
    ExportState(handle->ut, state);
    return true;
}

bool Access(Handle* handle, std::int64_t nativeIndex, bool forward, ChunkState* state, bool* accessed) {
    if (!handle || !state || !accessed || !ValidateImportAndRefresh(handle, *state)) return false;
    *accessed = handle->ut->pFuncs->access(handle->ut, nativeIndex, forward ? true : false) != 0;
    ExportState(handle->ut, state);
    return true;
}

bool Extract(Handle* handle, std::int64_t start, std::int64_t limit, char16_t* dest, std::int32_t destCapacity,
             ChunkState* state, std::int32_t* status, std::int32_t* extracted) {
    if (!handle || !state || !status || !extracted || !ValidateImportAndRefresh(handle, *state)) return false;
    auto local = static_cast<UErrorCode>(*status);
    *extracted = utext_extract(handle->ut, start, limit, dest, destCapacity, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
    return true;
}

bool Replace(Handle* handle, std::int64_t start, std::int64_t limit, const char16_t* replacement,
             std::int32_t replacementLength, ChunkState* state, std::int32_t* status, std::int32_t* delta) {
    if (!handle || !state || !status || !delta || !ValidateImportAndRefresh(handle, *state)) return false;
    if (!IsWritable(handle)) {
        *status = static_cast<std::int32_t>(U_NO_WRITE_PERMISSION);
        *delta = 0;
        ExportState(handle->ut, state);
        return true;
    }
    auto local = static_cast<UErrorCode>(*status);
    *delta = utext_replace(handle->ut, start, limit, replacement, replacementLength, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
    return true;
}

bool Copy(Handle* handle, std::int64_t start, std::int64_t limit, std::int64_t destIndex, bool move,
          ChunkState* state, std::int32_t* status) {
    if (!handle || !state || !status || !ValidateImportAndRefresh(handle, *state)) return false;
    if (!IsWritable(handle)) {
        *status = static_cast<std::int32_t>(U_NO_WRITE_PERMISSION);
        ExportState(handle->ut, state);
        return true;
    }
    auto local = static_cast<UErrorCode>(*status);
    utext_copy(handle->ut, start, limit, destIndex, move ? true : false, &local);
    *status = static_cast<std::int32_t>(local);
    ExportState(handle->ut, state);
    return true;
}

bool MapOffsetToNative(const Handle* handle, const ChunkState& state, std::int64_t* nativeIndex) {
    if (!handle || !handle->ut || !nativeIndex) return false;
    if (!ValidateAndImportCursor(handle, state)) return false;
    if (handle->ut->chunkOffset <= handle->ut->nativeIndexingLimit ||
        handle->ut->chunkOffset > handle->ut->chunkLength) {
        return false;
    }
    if (!handle->ut->pFuncs || !handle->ut->pFuncs->mapOffsetToNative) return false;
    *nativeIndex = handle->ut->pFuncs->mapOffsetToNative(handle->ut);
    return true;
}

bool MapNativeIndexToUTF16(const Handle* handle, const ChunkState& state, std::int64_t nativeIndex, std::int32_t* offset) {
    if (!handle || !handle->ut || !offset) return false;
    if (!ValidateAndImportCursor(handle, state)) return false;
    if (nativeIndex < handle->ut->chunkNativeStart + handle->ut->nativeIndexingLimit ||
        nativeIndex > handle->ut->chunkNativeLimit ||
        nativeIndex > INT32_MAX) {
        return false;
    }
    if (!handle->ut->pFuncs || !handle->ut->pFuncs->mapNativeIndexToUTF16) return false;
    *offset = handle->ut->pFuncs->mapNativeIndexToUTF16(handle->ut, nativeIndex);
    return true;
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
