#include "prx/libfreetype/include/Gzip.hpp"
#include "prx/libc/include/General.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GZIP_H
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {

struct GuestMemoryContext {
    FreeType::GuestMemoryRec* guest;
    FreeType::GuestMemoryRec record;
    std::vector<bool> allocated;
};

struct ReplayContext {
    const std::vector<bool>* allocated;
    std::size_t next;
};

GuestMemoryContext* ContextOf(FT_Memory memory) {
    return static_cast<GuestMemoryContext*>(memory->user);
}

void* Allocate(FT_Memory memory, long size) {
    auto* context = ContextOf(memory);
    if (!context->record.alloc) return nullptr;
    void* block = context->record.alloc(context->guest, size);
    context->allocated.push_back(block != nullptr);
    return block;
}

void Release(FT_Memory memory, void* block) {
    auto* context = ContextOf(memory);
    if (!context->record.free) return;
    context->record.free(context->guest, block);
}

void* Reallocate(FT_Memory memory, long current, long size, void* block) {
    auto* context = ContextOf(memory);
    if (!context->record.realloc) return nullptr;
    return context->record.realloc(context->guest, current, size, block);
}

void* ReplayAllocate(FT_Memory memory, long size) {
    auto* replay = static_cast<ReplayContext*>(memory->user);
    const std::size_t index = replay->next++;
    if (index < replay->allocated->size() && !(*replay->allocated)[index]) return nullptr;
    return std::malloc(static_cast<std::size_t>(size));
}

void HostRelease(FT_Memory, void* block) {
    std::free(block);
}

void* HostReallocate(FT_Memory, long, long size, void* block) {
    return std::realloc(block, static_cast<std::size_t>(size));
}

std::size_t BytesProduced(const std::vector<std::uint8_t>& produced, FT_Error error, const std::vector<bool>& allocated, FT_ULong capacity,
                          const FT_Byte* input, FT_ULong inputLength) {
    std::vector<std::uint8_t> repeated(produced.size(), 0xff);
    ReplayContext replay{&allocated, 0};
    FT_MemoryRec_ host{&replay, ReplayAllocate, HostRelease, HostReallocate};
    FT_ULong length = capacity;
    if (FT_Gzip_Uncompress(&host, repeated.data(), &length, input, inputLength) != error)
        throw std::logic_error("FT_Gzip_Uncompress: the replayed decompression ended differently");
    return static_cast<std::size_t>(std::mismatch(produced.begin(), produced.end(), repeated.begin()).first - produced.begin());
}

bool CopyGuestInChunks(const void* guestAddress, std::size_t bytes, std::vector<std::uint8_t>& hostBuffer) {
    constexpr std::size_t Chunk = 0x1000;
    if (!GuestReadable_nid_no_patch(guestAddress, bytes)) return false;
    for (std::size_t offset = 0; offset < bytes;) {
        const std::size_t size = std::min(Chunk, bytes - offset);
        hostBuffer.resize(offset + size);
        if (!GuestCopyIn_nid_no_patch(hostBuffer.data() + offset, static_cast<const std::uint8_t*>(guestAddress) + offset, size)) return false;
        offset += size;
    }
    return true;
}

}

extern "C" {

std::int32_t APS5_VABI FT_Gzip_Uncompress_nid_postfix(FreeType::GuestMemoryRec* memory, std::uint8_t* output, std::uint64_t* outputLength, const std::uint8_t* input, std::uint64_t inputLength) {
    if (!memory || !outputLength || !output) return FT_Err_Invalid_Argument;
    std::uint64_t requestedLength = 0;
    if (!GuestCopyIn_nid_no_patch(&requestedLength, outputLength, sizeof(requestedLength))) return FT_Err_Invalid_Argument;
    if (requestedLength > std::numeric_limits<FT_ULong>::max() || inputLength > std::numeric_limits<FT_ULong>::max()) return FT_Err_Invalid_Argument;
    FreeType::GuestMemoryRec guestMemory{};
    if (!GuestCopyIn_nid_no_patch(&guestMemory, memory, sizeof(guestMemory))) return FT_Err_Invalid_Argument;
    if (input) {
        if (!GuestWritable_nid_no_patch(outputLength, sizeof(requestedLength))) return FT_Err_Invalid_Argument;
        if (requestedLength > 0 && !GuestWritable_nid_no_patch(output, static_cast<std::size_t>(requestedLength))) return FT_Err_Invalid_Argument;
    }
    std::vector<std::uint8_t> hostInput;
    std::vector<std::uint8_t> hostOutput;
    try {
        if (input && inputLength > 0) {
            if (!CopyGuestInChunks(input, static_cast<std::size_t>(inputLength), hostInput)) return FT_Err_Invalid_Argument;
        }
        hostOutput.resize(requestedLength ? static_cast<std::size_t>(requestedLength) : 1);
    } catch (const std::bad_alloc&) {
        return FT_Err_Out_Of_Memory;
    }
    const FT_Byte* nativeInput = input ? hostInput.data() : nullptr;
    GuestMemoryContext context{memory, guestMemory, {}};
    FT_MemoryRec_ host{&context, Allocate, Release, Reallocate};
    FT_ULong length = static_cast<FT_ULong>(requestedLength);
    const FT_Error error = FT_Gzip_Uncompress(&host, hostOutput.data(), &length, nativeInput, static_cast<FT_ULong>(inputLength));
    if (error == FT_Err_Array_Too_Large || error == FT_Err_Invalid_Table || error == FT_Err_Out_Of_Memory) {
        const std::size_t produced = BytesProduced(hostOutput, error, context.allocated, static_cast<FT_ULong>(requestedLength), nativeInput,
                                                   static_cast<FT_ULong>(inputLength));
        if (produced > 0 && !GuestCopyOut_nid_no_patch(output, hostOutput.data(), produced)) return FT_Err_Invalid_Argument;
    }
    if (error != FT_Err_Ok || !input) return error;
    const std::uint64_t writtenLength = length;
    if (!GuestWritable_nid_no_patch(outputLength, sizeof(writtenLength)) ||
        (writtenLength > 0 && !GuestWritable_nid_no_patch(output, static_cast<std::size_t>(writtenLength)))) {
        return FT_Err_Invalid_Argument;
    }
    if (writtenLength > 0 && !GuestCopyOut_nid_no_patch(output, hostOutput.data(), static_cast<std::size_t>(writtenLength))) {
        return FT_Err_Invalid_Argument;
    }
    if (!GuestCopyOut_nid_no_patch(outputLength, &writtenLength, sizeof(writtenLength))) return FT_Err_Invalid_Argument;
    return FT_Err_Ok;
}

}
