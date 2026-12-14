#pragma once
#include <cstdint>

namespace Icu::UTextBackend {

enum class ProviderKind : std::uint8_t {
    Utf8,
    UChars,
    ConstUnicodeString,
};

struct ChunkState {
    std::int32_t providerProperties = 0;
    std::int64_t chunkNativeLimit = 0;
    std::int32_t nativeIndexingLimit = 0;
    std::int64_t chunkNativeStart = 0;
    std::int32_t chunkOffset = 0;
    std::int32_t chunkLength = 0;
    const char16_t* chunkContents = nullptr;
};

struct Handle;

Handle* OpenUTF8(const char* source, std::int64_t length, ChunkState* state, std::int32_t* status);
Handle* OpenUChars(const char16_t* source, std::int64_t length, ChunkState* state, std::int32_t* status);
Handle* OpenConstUnicodeString(const char16_t* source, std::int32_t length, ChunkState* state, std::int32_t* status);
Handle* Clone(const Handle* source, const ChunkState& sourceState, bool deep, ChunkState* destState, std::int32_t* status,
              bool* validState);
const void* Context(const Handle* handle);
ProviderKind Kind(const Handle* handle);
std::int32_t ProviderProperties(const Handle* handle);
bool IsWritable(const Handle* handle);
void Freeze(Handle* handle, ChunkState* state);
bool ValidateCursor(const Handle* handle, const ChunkState& state);
bool ValidateAndRefreshCursor(Handle* handle, ChunkState* state, bool* refreshed);
bool NativeLength(Handle* handle, ChunkState* state, std::int64_t* length);
bool Access(Handle* handle, std::int64_t nativeIndex, bool forward, ChunkState* state, bool* accessed);
bool Extract(Handle* handle, std::int64_t start, std::int64_t limit, char16_t* dest, std::int32_t destCapacity,
             ChunkState* state, std::int32_t* status, std::int32_t* extracted);
bool Replace(Handle* handle, std::int64_t start, std::int64_t limit, const char16_t* replacement,
             std::int32_t replacementLength, ChunkState* state, std::int32_t* status, std::int32_t* delta);
bool Copy(Handle* handle, std::int64_t start, std::int64_t limit, std::int64_t destIndex, bool move,
          ChunkState* state, std::int32_t* status);
bool MapOffsetToNative(const Handle* handle, const ChunkState& state, std::int64_t* nativeIndex);
bool MapNativeIndexToUTF16(const Handle* handle, const ChunkState& state, std::int64_t nativeIndex, std::int32_t* offset);
void Close(Handle* handle);

}
