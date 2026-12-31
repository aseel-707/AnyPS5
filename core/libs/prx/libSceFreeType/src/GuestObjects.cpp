#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libSceFreeType/include/MemoryRecord.hpp"
#include "prx/libc/include/General.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

std::size_t OsPageSize() {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwPageSize ? static_cast<std::size_t>(info.dwPageSize) : 4096u;
#else
    const long raw = sysconf(_SC_PAGESIZE);
    return raw > 0 ? static_cast<std::size_t>(raw) : 4096u;
#endif
}

std::size_t RoundUpToPage(std::size_t bytes) {
    const std::size_t page = OsPageSize();
    const std::size_t minimum = bytes == 0 ? page : bytes;
    const std::size_t remainder = minimum % page;
    return remainder == 0 ? minimum : minimum + (page - remainder);
}

class NonReusedPagePool {
public:
    void* Allocate(std::size_t bytes) {
        const std::size_t slotBytes = RoundUpToPage(bytes);
        std::lock_guard lock(mutex_);
        if (chunks_.empty() || chunks_.back().bytes - chunks_.back().offset < slotBytes) {
            constexpr std::size_t kDefaultChunkBytes = 16u * 1024u * 1024u;
            const std::size_t chunkBytes = RoundUpToPage(slotBytes > kDefaultChunkBytes ? slotBytes : kDefaultChunkBytes);
            void* reserved = ReserveChunk(chunkBytes);
            if (!reserved) return nullptr;
            try {
                chunks_.push_back(Chunk{reinterpret_cast<std::uintptr_t>(reserved), chunkBytes, 0});
            } catch (const std::bad_alloc&) {
                ReleaseChunk(reserved, chunkBytes);
                return nullptr;
            }
        }
        auto& chunk = chunks_.back();
        void* slot = reinterpret_cast<void*>(chunk.base + chunk.offset);
        if (!CommitSlot(slot, slotBytes)) return nullptr;
        chunk.offset += slotBytes;
        return slot;
    }

    void Retire(void* ptr, std::size_t bytes) noexcept {
        if (!ptr) return;
        const std::size_t slotBytes = RoundUpToPage(bytes);
#ifdef _WIN32
        VirtualFree(ptr, slotBytes, MEM_DECOMMIT);
#else
        madvise(ptr, slotBytes, MADV_DONTNEED);
        mprotect(ptr, slotBytes, PROT_NONE);
#endif
    }

    bool Contains(const void* ptr) const {
        if (!ptr) return false;
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        std::lock_guard lock(mutex_);
        for (const auto& chunk : chunks_) {
            if (addr >= chunk.base && addr < chunk.base + chunk.offset) return true;
        }
        return false;
    }

private:
    struct Chunk {
        std::uintptr_t base = 0;
        std::size_t bytes = 0;
        std::size_t offset = 0;
    };

    static void* ReserveChunk(std::size_t bytes) {
#ifdef _WIN32
        return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
#else
        void* region = mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        return region == MAP_FAILED ? nullptr : region;
#endif
    }

    static void ReleaseChunk(void* ptr, std::size_t bytes) noexcept {
#ifdef _WIN32
        static_cast<void>(bytes);
        VirtualFree(ptr, 0, MEM_RELEASE);
#else
        munmap(ptr, bytes);
#endif
    }

    static bool CommitSlot(void* ptr, std::size_t bytes) {
#ifdef _WIN32
        return VirtualAlloc(ptr, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
        return mprotect(ptr, bytes, PROT_READ | PROT_WRITE) == 0;
#endif
    }

    mutable std::mutex mutex_;
    std::vector<Chunk> chunks_;
};

NonReusedPagePool memoryRecordPool;
NonReusedPagePool libraryObjectPool;

FreeType::GuestMemoryRec* AllocateMemoryRecordPage() {
    return static_cast<FreeType::GuestMemoryRec*>(memoryRecordPool.Allocate(sizeof(FreeType::GuestMemoryRec)));
}

void FreeMemoryRecordPage(FreeType::GuestMemoryRec* memory) {
    memoryRecordPool.Retire(memory, sizeof(FreeType::GuestMemoryRec));
}

struct OwnedMemoryRecord {
    std::uint64_t borrowers = 0;
    bool released = false;
};

std::mutex memoryRecordMutex;
std::unordered_map<FreeType::GuestMemoryRec*, OwnedMemoryRecord> memoryRecords;

void* APS5_VABI HostMemoryAlloc(FreeType::GuestMemoryRec*, std::int64_t size) {
    return std::malloc(static_cast<std::size_t>(size));
}

void APS5_VABI HostMemoryFree(FreeType::GuestMemoryRec*, void* block) {
    std::free(block);
}

void* APS5_VABI HostMemoryRealloc(FreeType::GuestMemoryRec*, std::int64_t, std::int64_t size, void* block) {
    return std::realloc(block, static_cast<std::size_t>(size));
}

void SyncCharmapPointers(FreeType::GuestFace& face) {
    auto& rec = face.rec;
    const auto host = face.host;
    face.charmapPointers.resize(static_cast<std::size_t>(host->num_charmaps));
    rec.charmap = nullptr;
    for (std::size_t index = 0; index < face.charmapPointers.size(); ++index) {
        const FT_CharMap charmap = host->charmaps[index];
        const auto custom = face.customCharmaps.find(charmap);
        FreeType::GuestCharMapRec* guest = nullptr;
        if (custom == face.customCharmaps.end()) {
            auto& builtin = face.charmaps[charmap];
            builtin.clazz = face.nativeCharmapClass;
            guest = &builtin.charmap;
        } else {
            guest = custom->second;
        }
        *guest = {&rec, static_cast<std::int32_t>(charmap->encoding), charmap->platform_id, charmap->encoding_id};
        face.charmapPointers[index] = guest;
        if (charmap == host->charmap) rec.charmap = guest;
    }
}

}

namespace FreeType {

GuestFace* FaceOf(const GuestFaceRec* face) {
    if (!face) return nullptr;
    const int savedErrno = errno;
    void* internal = nullptr;
    const bool ok = GuestCopyIn_nid_no_patch(&internal, &face->internal, sizeof(internal));
    errno = savedErrno;
    return ok ? static_cast<GuestFace*>(internal) : nullptr;
}

GuestFace* FaceOf(const GuestGlyphSlotRec* slot) {
    if (!slot) return nullptr;
    const int savedErrno = errno;
    void* internal = nullptr;
    const bool ok = GuestCopyIn_nid_no_patch(&internal, &slot->internal, sizeof(internal));
    errno = savedErrno;
    return ok ? static_cast<GuestFace*>(internal) : nullptr;
}

void SyncFaceMetrics(GuestFace& face) {
    const FT_Face host = face.host;
    auto& rec = face.rec;
    rec.face_flags = host->face_flags;
    rec.style_flags = host->style_flags;
    rec.bbox = {host->bbox.xMin, host->bbox.yMin, host->bbox.xMax, host->bbox.yMax};
    rec.units_per_EM = host->units_per_EM;
    rec.ascender = host->ascender;
    rec.descender = host->descender;
    rec.height = host->height;
    rec.max_advance_width = host->max_advance_width;
    rec.max_advance_height = host->max_advance_height;
    rec.underline_position = host->underline_position;
    rec.underline_thickness = host->underline_thickness;
}

void SyncFace(GuestFace& face) {
    RegisterBitmap_nid_no_patch(face);
    const FT_Face host = face.host;
    auto& rec = face.rec;
    rec.num_faces = host->num_faces;
    rec.face_index = host->face_index;
    rec.num_glyphs = host->num_glyphs;
    rec.family_name = host->family_name;
    rec.style_name = host->style_name;
    face.fixedSizes.resize(static_cast<std::size_t>(host->num_fixed_sizes));
    for (std::size_t index = 0; index < face.fixedSizes.size(); ++index) {
        const auto& size = host->available_sizes[index];
        face.fixedSizes[index] = {size.height, size.width, size.size, size.x_ppem, size.y_ppem};
    }
    rec.num_fixed_sizes = host->num_fixed_sizes;
    rec.available_sizes = face.fixedSizes.empty() ? nullptr : face.fixedSizes.data();
    SyncCharmapPointers(face);
    rec.num_charmaps = host->num_charmaps;
    rec.charmaps = face.charmapPointers.empty() ? nullptr : face.charmapPointers.data();
    SyncFaceMetrics(face);
    rec.glyph = host->glyph ? &face.slot : nullptr;
    rec.internal = &face;
    SyncSize(face);
    SyncSlot(face);
}

void SyncSizeRecord_nid_no_patch(GuestFace& face, GuestSizeRec& rec, FT_Size host) {
    rec.face = &face.rec;
    rec.internal = host;
    if (!host) {
        rec.metrics = {};
        return;
    }
    const auto& metrics = host->metrics;
    rec.metrics = {metrics.x_ppem, metrics.y_ppem, metrics.x_scale, metrics.y_scale, metrics.ascender, metrics.descender, metrics.height, metrics.max_advance};
}

void SyncSizePointer_nid_no_patch(GuestFace& face) {
    const FT_Size active = face.host->size;
    if (!active) {
        face.rec.size = nullptr;
        return;
    }
    if (active == face.initialSize) {
        face.rec.size = &face.size;
        return;
    }
    for (auto& size : face.sizes) {
        if (size.host != active) continue;
        face.rec.size = &size.rec;
        return;
    }
    throw std::runtime_error("FreeType: an active size created outside the guest bridge is not implemented");
}

void SyncSize(GuestFace& face) {
    if (!face.sizeInitialized) {
        face.initialSize = face.host->size;
        face.sizeInitialized = true;
        SyncSizeRecord_nid_no_patch(face, face.size, face.initialSize);
    }
    SyncSizePointer_nid_no_patch(face);
    if (face.rec.size) SyncSizeRecord_nid_no_patch(face, *face.rec.size, face.host->size);
}

void SyncSlot(GuestFace& face) {
    auto& slot = face.slot;
    slot.library = face.library;
    slot.face = &face.rec;
    slot.next = nullptr;
    slot.internal = &face;
    const FT_GlyphSlot host = face.host->glyph;
    if (!host) return;
    slot.glyph_index = host->glyph_index;
    const auto& metrics = host->metrics;
    slot.metrics = {metrics.width, metrics.height, metrics.horiBearingX, metrics.horiBearingY, metrics.horiAdvance, metrics.vertBearingX, metrics.vertBearingY, metrics.vertAdvance};
    slot.linearHoriAdvance = host->linearHoriAdvance;
    slot.linearVertAdvance = host->linearVertAdvance;
    slot.advance = {host->advance.x, host->advance.y};
    slot.format = static_cast<std::uint32_t>(host->format);
    const auto& bitmap = host->bitmap;
    slot.bitmap = {bitmap.rows, bitmap.width, bitmap.pitch, bitmap.buffer, bitmap.num_grays, bitmap.pixel_mode, bitmap.palette_mode, bitmap.palette};
    slot.bitmap_left = host->bitmap_left;
    slot.bitmap_top = host->bitmap_top;
    const auto& outline = host->outline;
    face.outlinePoints.resize(outline.n_points);
    for (std::size_t index = 0; index < face.outlinePoints.size(); ++index) face.outlinePoints[index] = {outline.points[index].x, outline.points[index].y};
    slot.outline = {outline.n_contours, outline.n_points, face.outlinePoints.empty() ? nullptr : face.outlinePoints.data(), outline.tags, outline.contours, outline.flags};
    slot.num_subglyphs = host->num_subglyphs;
    slot.subglyphs = nullptr;
    slot.control_data = host->control_data;
    slot.control_len = host->control_len;
    slot.lsb_delta = host->lsb_delta;
    slot.rsb_delta = host->rsb_delta;
    slot.other = host->other;
}

extern "C" void FreeTypeSyncCharmaps_nid_no_patch(GuestFace& face) {
    SyncCharmapPointers(face);
    auto& rec = face.rec;
    const auto host = face.host;
    rec.num_charmaps = host->num_charmaps;
    rec.charmaps = face.charmapPointers.empty() ? nullptr : face.charmapPointers.data();
}

}

extern "C" void FreeTypeSyncFace_nid_no_patch(FreeType::GuestFaceRec* face) {
    if (auto* owner = FreeType::FaceOf(face)) FreeType::SyncFace(*owner);
}

extern "C" FreeType::GuestMemoryRec* FreeTypeNewMemoryRecord_nid_no_patch() {
    const auto memory = AllocateMemoryRecordPage();
    if (!memory) return nullptr;
    *memory = {nullptr, HostMemoryAlloc, HostMemoryFree, HostMemoryRealloc};
    try {
        std::lock_guard lock(memoryRecordMutex);
        memoryRecords.try_emplace(memory);
    } catch (const std::bad_alloc&) {
        FreeMemoryRecordPage(memory);
        return nullptr;
    }
    return memory;
}

extern "C" void FreeTypeDoneMemoryRecord_nid_no_patch(FreeType::GuestMemoryRec* memory, const char* func) {
    if (!memory) return;
    bool shouldFree = false;
    bool fault = false;
    {
        std::lock_guard lock(memoryRecordMutex);
        const auto entry = memoryRecords.find(memory);
        if (entry == memoryRecords.end() || entry->second.released) {
            fault = true;
        } else {
            entry->second.released = true;
            if (entry->second.borrowers == 0) {
                memoryRecords.erase(entry);
                shouldFree = true;
            }
        }
    }
    if (fault) GuestFault_nid_no_patch(func);
    if (shouldFree) FreeMemoryRecordPage(memory);
}

extern "C" FreeType::MemoryRecordBorrow FreeTypeBorrowMemoryRecord_nid_no_patch(FreeType::GuestMemoryRec* memory) {
    if (!memory) return FreeType::MemoryRecordBorrow::NotOwned;
    std::lock_guard lock(memoryRecordMutex);
    const auto entry = memoryRecords.find(memory);
    if (entry == memoryRecords.end()) {
        return memoryRecordPool.Contains(memory) ? FreeType::MemoryRecordBorrow::Released : FreeType::MemoryRecordBorrow::NotOwned;
    }
    if (entry->second.released) return FreeType::MemoryRecordBorrow::Released;
    ++entry->second.borrowers;
    return FreeType::MemoryRecordBorrow::Borrowed;
}

extern "C" void FreeTypeReleaseMemoryRecord_nid_no_patch(FreeType::GuestMemoryRec* memory) {
    if (!memory) return;
    bool shouldFree = false;
    {
        std::lock_guard lock(memoryRecordMutex);
        const auto entry = memoryRecords.find(memory);
        if (entry != memoryRecords.end() && entry->second.borrowers > 0) {
            --entry->second.borrowers;
            if (entry->second.released && entry->second.borrowers == 0) {
                memoryRecords.erase(entry);
                shouldFree = true;
            }
        }
    }
    if (shouldFree) FreeMemoryRecordPage(memory);
}

extern "C" void* FreeTypeAllocLibraryObject_nid_no_patch(std::size_t size) {
    return libraryObjectPool.Allocate(size);
}

extern "C" void FreeTypeFreeLibraryObject_nid_no_patch(void* library, std::size_t size) noexcept {
    libraryObjectPool.Retire(library, size);
}

extern "C" bool FreeTypeIsLibraryObjectPoolAddress_nid_no_patch(const void* library) {
    return libraryObjectPool.Contains(library);
}

extern "C" void FreeTypeSyncSize_nid_no_patch(FreeType::GuestFaceRec* face) {
    if (auto* owner = FreeType::FaceOf(face)) FreeType::SyncSize(*owner);
}
