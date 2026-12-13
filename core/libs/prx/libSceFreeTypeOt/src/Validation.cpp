#include "prx/libSceFreeTypeOt/include/Validation.hpp"
#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GX_VALIDATE_H
#include FT_MODULE_H
#include FT_OPENTYPE_VALIDATE_H

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
#include <mutex>
#include <shared_mutex>
#endif

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
extern "C" {
extern const FT_Module_Class otv_module_class;
extern const FT_Module_Class gxv_module_class;
}
#endif

namespace {

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const int saved = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = saved;
    return ok;
}

bool CopyOut(void* destination, const void* source, std::size_t bytes) {
    const int saved = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = saved;
    return ok;
}

bool Writable(void* destination, std::size_t bytes) {
    if (bytes == 0) return true;
    const int saved = errno;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(destination, bytes);
        ok = guard.Open() && GuestWritable_nid_no_patch(destination, bytes);
    }
    errno = saved;
    return ok;
}

FreeType::GuestFace* ResolveFace(FreeType::GuestFaceRec* face, const char* function) {
    void* internal = nullptr;
    if (!CopyIn(&internal, &face->internal, sizeof(internal)) || !internal) GuestFault_nid_no_patch(function);
    auto* owner = static_cast<FreeType::GuestFace*>(internal);
    FreeType::GuestLibrary* library = nullptr;
    if (!CopyIn(&library, &owner->library, sizeof(library)) || !library ||
        !FreeTypeIsRegisteredLibrary_nid_no_patch(library)) {
        GuestFault_nid_no_patch(function);
    }
    for (const auto& entry : library->faces) {
        if (entry.get() == owner && &entry->rec == face && entry->host && library->host) {
            return owner;
        }
    }
    GuestFault_nid_no_patch(function);
}

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
std::shared_mutex g_validatorModuleMutex;

FT_Error EnsureValidatorModule(FT_Library library, const char* name, const FT_Module_Class* moduleClass,
                               std::shared_lock<std::shared_mutex>& readLock) {
    if (!library || !moduleClass) return FT_Err_Invalid_Library_Handle;
    readLock = std::shared_lock(g_validatorModuleMutex);
    if (FT_Get_Module(library, name)) return FT_Err_Ok;
    readLock.unlock();
    {
        const std::unique_lock writeLock(g_validatorModuleMutex);
        if (!FT_Get_Module(library, name)) {
            if (const FT_Error error = FT_Add_Module(library, moduleClass); error != FT_Err_Ok) {
                return error;
            }
        }
    }
    readLock = std::shared_lock(g_validatorModuleMutex);
    return FT_Err_Ok;
}
#endif

template <std::size_t Count, void (*FreeTable)(FT_Face, FT_Bytes)>
class ValidatedTableGuard {
public:
    ValidatedTableGuard(FT_Face face, const std::array<FT_Bytes, Count>& tables) : face(face), tables(tables) {}

    ValidatedTableGuard(const ValidatedTableGuard&) = delete;
    ValidatedTableGuard& operator=(const ValidatedTableGuard&) = delete;

    ~ValidatedTableGuard() {
        if (!owned) return;
        for (const FT_Bytes table : tables) {
            if (table) FreeTable(face, table);
        }
    }

    void Release() { owned = false; }

private:
    FT_Face face = nullptr;
    std::array<FT_Bytes, Count> tables{};
    bool owned = true;
};

void TryZeroGuestPointer(const std::uint8_t** destination) noexcept {
    const std::uint8_t* zero = nullptr;
    try {
        (void)CopyOut(destination, &zero, sizeof(zero));
    } catch (...) {
    }
}

void RetractOpenTypeOutputs(const std::array<const std::uint8_t**, 5>& destinations, std::size_t count) noexcept {
    for (std::size_t index = 0; index < count; ++index) {
        TryZeroGuestPointer(destinations[index]);
    }
}

void RetractGxOutputs(const std::uint8_t** tables, std::uint32_t count) noexcept {
    for (std::uint32_t index = 0; index < count; ++index) {
        TryZeroGuestPointer(tables + index);
    }
}

void ZeroGuestPointers(const std::uint8_t** tables, std::uint32_t count, const char* function) {
    constexpr std::uint32_t Chunk = 64;
    const std::array<const std::uint8_t*, Chunk> zeros{};
    std::uint32_t offset = 0;
    while (offset < count) {
        const std::uint32_t step = std::min<std::uint32_t>(Chunk, count - offset);
        if (!CopyOut(tables + offset, zeros.data(), static_cast<std::size_t>(step) * sizeof(const std::uint8_t*))) {
            GuestFault_nid_no_patch(function);
        }
        offset += step;
    }
}

}

extern "C" {

int APS5_VABI FT_OpenType_Validate_nid_postfix(FreeType::GuestFaceRec* face, std::uint32_t validationFlags,
                                               const std::uint8_t** baseTable, const std::uint8_t** gdefTable,
                                               const std::uint8_t** gposTable, const std::uint8_t** gsubTable,
                                               const std::uint8_t** jstfTable) {
    if (!face) return FT_Err_Invalid_Face_Handle;
    if (!baseTable || !gdefTable || !gposTable || !gsubTable || !jstfTable) return FT_Err_Invalid_Argument;
    FreeType::GuestFace* owner = ResolveFace(face, __func__);
    if (!Writable(baseTable, sizeof(*baseTable)) || !Writable(gdefTable, sizeof(*gdefTable)) ||
        !Writable(gposTable, sizeof(*gposTable)) || !Writable(gsubTable, sizeof(*gsubTable)) ||
        !Writable(jstfTable, sizeof(*jstfTable))) {
        GuestFault_nid_no_patch(__func__);
    }
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    std::shared_lock<std::shared_mutex> moduleLock;
    if (const FT_Error moduleError = EnsureValidatorModule(owner->library->host, "otvalid", &otv_module_class, moduleLock);
        moduleError != FT_Err_Ok) {
        return moduleError;
    }
#endif
    FT_Bytes base = nullptr;
    FT_Bytes gdef = nullptr;
    FT_Bytes gpos = nullptr;
    FT_Bytes gsub = nullptr;
    FT_Bytes jstf = nullptr;
    const FT_Error error = FT_OpenType_Validate(owner->host, validationFlags, &base, &gdef, &gpos, &gsub, &jstf);
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    moduleLock.unlock();
#endif
    if (error != FT_Err_Ok) return error;
    const std::array<const std::uint8_t**, 5> destinations{baseTable, gdefTable, gposTable, gsubTable, jstfTable};
    const std::array<FT_Bytes, 5> values{base, gdef, gpos, gsub, jstf};
    ValidatedTableGuard<5, FT_OpenType_Free> guard(owner->host, values);
    bool copyFailed = false;
    std::size_t written = 0;
    try {
        for (; written < destinations.size(); ++written) {
            const std::uint8_t* entry = values[written];
            if (!CopyOut(destinations[written], &entry, sizeof(entry))) {
                copyFailed = true;
                break;
            }
        }
    } catch (...) {
        RetractOpenTypeOutputs(destinations, written);
        throw;
    }
    if (copyFailed) {
        RetractOpenTypeOutputs(destinations, written);
        GuestFault_nid_no_patch(__func__);
    }
    guard.Release();
    return FT_Err_Ok;
}

void APS5_VABI FT_OpenType_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table) {
    if (!face) return;
    FreeType::GuestFace* owner = ResolveFace(face, __func__);
    FT_OpenType_Free(owner->host, table);
}

int APS5_VABI FT_TrueTypeGX_Validate_nid_postfix(FreeType::GuestFaceRec* face, std::uint32_t validationFlags,
                                                 const std::uint8_t** tables, std::uint32_t tableLength) {
    if (!face) return FT_Err_Invalid_Face_Handle;
    if (!tables) return FT_Err_Invalid_Argument;
    FreeType::GuestFace* owner = ResolveFace(face, __func__);
    if (tableLength > std::numeric_limits<std::size_t>::max() / sizeof(const std::uint8_t*)) {
        GuestFault_nid_no_patch(__func__);
    }
    const std::size_t totalBytes = static_cast<std::size_t>(tableLength) * sizeof(const std::uint8_t*);
    if (!Writable(tables, totalBytes)) GuestFault_nid_no_patch(__func__);
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    std::shared_lock<std::shared_mutex> moduleLock;
    if (const FT_Error moduleError = EnsureValidatorModule(owner->library->host, "gxvalid", &gxv_module_class, moduleLock);
        moduleError != FT_Err_Ok) {
        return moduleError;
    }
    const bool hasGxValid = FT_Get_Module(owner->library->host, "gxvalid") != nullptr;
    moduleLock.unlock();
#else
    const bool hasGxValid = FT_Get_Module(owner->library->host, "gxvalid") != nullptr;
#endif
    if (tableLength > 0 && hasGxValid) {
        ZeroGuestPointers(tables, tableLength, __func__);
    }
    std::array<FT_Bytes, FT_VALIDATE_GX_LENGTH> hostTables{};
    const std::uint32_t boundedLength = std::min<std::uint32_t>(tableLength, FT_VALIDATE_GX_LENGTH);
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    moduleLock.lock();
#endif
    const FT_Error error = FT_TrueTypeGX_Validate(owner->host, validationFlags, hostTables.data(), boundedLength);
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    moduleLock.unlock();
#endif
    if (error != FT_Err_Ok) return error;
    ValidatedTableGuard<FT_VALIDATE_GX_LENGTH, FT_TrueTypeGX_Free> guard(owner->host, hostTables);
    std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH> staged{};
    for (std::uint32_t index = 0; index < boundedLength; ++index) {
        staged[index] = hostTables[index];
    }
    bool copyFailed = false;
    if (boundedLength > 0) {
        try {
            if (!CopyOut(tables, staged.data(), static_cast<std::size_t>(boundedLength) * sizeof(const std::uint8_t*))) {
                copyFailed = true;
            }
        } catch (...) {
            RetractGxOutputs(tables, boundedLength);
            throw;
        }
    }
    if (copyFailed) {
        RetractGxOutputs(tables, boundedLength);
        GuestFault_nid_no_patch(__func__);
    }
    guard.Release();
    return FT_Err_Ok;
}

void APS5_VABI FT_TrueTypeGX_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table) {
    if (!face) return;
    FreeType::GuestFace* owner = ResolveFace(face, __func__);
    FT_TrueTypeGX_Free(owner->host, table);
}

}
