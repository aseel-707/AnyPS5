#ifndef CORE_LIBS_PRX_LIBSCEFREETYPE_INCLUDE_GUESTOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEFREETYPE_INCLUDE_GUESTOBJECTS_HPP

#include "prx/libSceFreeType/include/GuestFreeType.hpp"
#include "prx/libSceFreeType/include/GuestList.hpp"
#include "prx/libSceFreeType/include/GuestSfntTables.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYSTEM_H

#include <algorithm>
#include <bit>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace FreeType {

struct GuestFace;

constexpr bool InGlyphFormatRange(std::uint32_t format) {
    constexpr std::uint32_t largest = std::max({static_cast<std::uint32_t>(FT_GLYPH_FORMAT_NONE), static_cast<std::uint32_t>(FT_GLYPH_FORMAT_COMPOSITE),
                                                static_cast<std::uint32_t>(FT_GLYPH_FORMAT_BITMAP), static_cast<std::uint32_t>(FT_GLYPH_FORMAT_OUTLINE),
                                                static_cast<std::uint32_t>(FT_GLYPH_FORMAT_PLOTTER), static_cast<std::uint32_t>(FT_GLYPH_FORMAT_SVG)});
    return std::bit_width(format) <= std::bit_width(largest);
}

enum class MemoryRecordBorrow : std::uint8_t {
    NotOwned,
    Borrowed,
    Released,
};

extern "C" MemoryRecordBorrow FreeTypeBorrowMemoryRecord_nid_no_patch(GuestMemoryRec* memory);
extern "C" void FreeTypeReleaseMemoryRecord_nid_no_patch(GuestMemoryRec* memory);
extern "C" void* FreeTypeAllocLibraryObject_nid_no_patch(std::size_t size);
extern "C" void FreeTypeFreeLibraryObject_nid_no_patch(void* library, std::size_t size) noexcept;
extern "C" bool FreeTypeIsLibraryObjectPoolAddress_nid_no_patch(const void* library);

struct GuestLibrary {
    FT_Library host = nullptr;
    std::list<std::unique_ptr<GuestFace>> faces;
    std::uint64_t references = 1;
    GuestMemoryRec* guestMemory = nullptr;
    GuestMemoryRec* borrowedMemory = nullptr;
    std::unique_ptr<FT_MemoryRec_> memory;
    std::mutex facesMutex;
    std::shared_mutex moduleMutex;

    ~GuestLibrary() {
        if (borrowedMemory) FreeTypeReleaseMemoryRecord_nid_no_patch(borrowedMemory);
    }

    static void* operator new(std::size_t size) {
        if (void* object = FreeTypeAllocLibraryObject_nid_no_patch(size)) return object;
        throw std::bad_alloc();
    }

    static void operator delete(void* library) noexcept {
        FreeTypeFreeLibraryObject_nid_no_patch(library, sizeof(GuestLibrary));
    }

    static void operator delete(void* library, std::size_t size) noexcept {
        FreeTypeFreeLibraryObject_nid_no_patch(library, size);
    }
};

extern "C" void UnregisterBitmap_nid_no_patch(const GuestBitmap* bitmap);

struct GuestSize {
    GuestSizeRec rec{};
    FT_Size host = nullptr;
};

struct RasterTargetSpan {
    unsigned char* begin = nullptr;
    std::size_t bytes = 0;
};

RasterTargetSpan RasterTargetSpan_nid_no_patch(const GuestBitmap& target);

struct GuestStreamBridge {
    GuestStreamRec* guest = nullptr;
    FT_StreamRec_ host{};
    bool closed = false;
};

extern "C" void FreeTypeSyncCharmaps_nid_no_patch(GuestFace& face);

struct CharmapRemoval;

struct CharMapMemory {
    GuestMemoryRec guest{};
    FT_Memory host = nullptr;
};

struct GuestFace {
    GuestFaceRec rec{};
    GuestGlyphSlotRec slot{};
    GuestSizeRec size{};
    GuestLibrary* library = nullptr;
    FT_Face host = nullptr;
    bool finalized = false;
    FT_Size initialSize = nullptr;
    bool sizeInitialized = false;
    std::list<GuestSize> sizes;
    std::vector<unsigned char> bytes;
    std::vector<GuestBitmapSize> fixedSizes;
    std::map<FT_CharMap, GuestCMap> charmaps;
    CharMapMemory charmapMemory{};
    CharmapRemoval* charmapRemoval = nullptr;
    const GuestCMapClass* nativeCharmapClass = nullptr;
    std::map<FT_CharMap, GuestCharMapRec*> customCharmaps;
    std::vector<GuestCharMapRec*> charmapPointers;
    std::vector<GuestVector> outlinePoints;
    GuestSfntTables sfntTables{};
    std::unique_ptr<GuestStreamBridge> stream;
    std::mutex validatedTablesMutex;
    std::unordered_map<const std::uint8_t*, std::uint8_t> validatedTables;
    std::uint64_t pinCount = 0;

    ~GuestFace() { UnregisterBitmap_nid_no_patch(&slot.bitmap); }
};

void RegisterBitmap_nid_no_patch(GuestFace& face);
extern "C" int FreeTypeNewGlyph_nid_no_patch(GuestLibrary* library, std::uint32_t format, GuestGlyphRec** target);
extern "C" int FreeTypeNewCacheManager_nid_no_patch(GuestLibrary* library, std::uint32_t maxFaces, std::uint32_t maxSizes,
                                                  std::uint64_t maxBytes, GuestFaceRequester requester, void* reqData, void** target, const char* function);
bool RegisterCacheLibrary_nid_no_patch(GuestLibrary* library);
bool DestroyCacheManagers_nid_no_patch(GuestLibrary* library);

GuestFace* FaceOf(const GuestFaceRec* face);
GuestFace* FaceOf(const GuestGlyphSlotRec* slot);
void SyncFace(GuestFace& face);
void SyncFaceMetrics(GuestFace& face);
void SyncSize(GuestFace& face);
void SyncSizePointer_nid_no_patch(GuestFace& face);
void SyncSizeRecord_nid_no_patch(GuestFace& face, GuestSizeRec& rec, FT_Size host);
void SyncSlot(GuestFace& face);

}

extern "C" void FreeTypeSyncFace_nid_no_patch(FreeType::GuestFaceRec* face);
extern "C" FT_GlyphSlot FreeTypeGlyphSlotHost_nid_no_patch(FreeType::GuestGlyphSlotRec* slot);
extern "C" void FreeTypeSyncGlyphSlot_nid_no_patch(FreeType::GuestGlyphSlotRec* slot);
extern "C" bool FreeTypeSyncBitmap_nid_no_patch(FreeType::GuestBitmap* guest, const FT_Bitmap& bitmap);
extern "C" bool FreeTypeIsRegisteredLibrary_nid_no_patch(const FreeType::GuestLibrary* library);
extern "C" bool FreeTypeWithRegisteredLibrary_nid_no_patch(const FreeType::GuestLibrary* library,
                                                           bool (*callback)(FT_Library, void*),
                                                           void* context);
extern "C" bool FreeTypeIsRegisteredLibraryWithHost_nid_no_patch(const FreeType::GuestLibrary* library, FT_Library host);
extern "C" bool FreeTypePinLibrary_nid_no_patch(FreeType::GuestLibrary* library, FT_Library* outHostLibrary);
extern "C" int FreeTypeReferenceRegisteredLibrary_nid_no_patch(FreeType::GuestLibrary* library, bool* outHandled);
extern "C" int FreeTypeReleaseLibrary_nid_no_patch(FreeType::GuestLibrary* library, bool allowCustomMemory);
extern "C" void FreeTypeUnpinLibrary_nid_no_patch(FreeType::GuestLibrary* library);
extern "C" bool FreeTypePinFace_nid_no_patch(FreeType::GuestFaceRec* face, FreeType::GuestFace** outFace,
                                             FT_Face* outHostFace, FT_Library* outHostLibrary);
extern "C" void FreeTypeUnpinFace_nid_no_patch(FreeType::GuestLibrary* library, FreeType::GuestFace* owner, FT_Face hostFace);
extern "C" void FreeTypeSyncSize_nid_no_patch(FreeType::GuestFaceRec* face);

#endif
