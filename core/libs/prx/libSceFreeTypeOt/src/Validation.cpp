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
#include <mutex>
#include <shared_mutex>
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
#include <atomic>
#endif

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
extern "C" {
extern const FT_Module_Class otv_module_class;
extern const FT_Module_Class gxv_module_class;
}
#endif

namespace {

constexpr std::uint8_t ValidatorKindOpenType = 1;
constexpr std::uint8_t ValidatorKindTrueTypeGx = 2;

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

bool CrossesPageBoundary(const void* destination, std::size_t bytes) {
    if (bytes <= 1) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(destination);
    if (address % alignof(const std::uint8_t*) == 0 && bytes <= sizeof(const std::uint8_t*)) return false;
    return (address / 4096) != ((address + bytes - 1) / 4096);
}

bool HasOverlappingOutputs(const std::array<const std::uint8_t**, 5>& destinations) {
    constexpr std::uintptr_t width = sizeof(const std::uint8_t*);
    for (std::size_t i = 0; i < destinations.size(); ++i) {
        const auto startA = reinterpret_cast<std::uintptr_t>(destinations[i]);
        if (startA > std::numeric_limits<std::uintptr_t>::max() - width) return true;
        const auto endA = startA + width;
        for (std::size_t j = i + 1; j < destinations.size(); ++j) {
            const auto startB = reinterpret_cast<std::uintptr_t>(destinations[j]);
            if (startB > std::numeric_limits<std::uintptr_t>::max() - width) return true;
            const auto endB = startB + width;
            if (startA < endB && startB < endA) return true;
        }
    }
    return false;
}

class PinnedFaceGuard {
public:
    PinnedFaceGuard(FreeType::GuestFaceRec* face, const char* function) {
        if (!FreeTypePinFace_nid_no_patch(face, &owner, &hostFace, &hostLibrary)) {
            GuestFault_nid_no_patch(function);
        }
        library = owner->library;
    }

    PinnedFaceGuard(const PinnedFaceGuard&) = delete;
    PinnedFaceGuard& operator=(const PinnedFaceGuard&) = delete;

    ~PinnedFaceGuard() {
        FreeTypeUnpinFace_nid_no_patch(library, owner, hostFace);
    }

    FreeType::GuestFace* Owner() const { return owner; }
    FreeType::GuestLibrary* Library() const { return library; }
    FT_Face HostFace() const { return hostFace; }
    FT_Library HostLibrary() const { return hostLibrary; }

private:
    FreeType::GuestFace* owner = nullptr;
    FreeType::GuestLibrary* library = nullptr;
    FT_Face hostFace = nullptr;
    FT_Library hostLibrary = nullptr;
};

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
std::atomic<void (*)(const char*)> g_validatorInstallProbe{nullptr};

FT_Error EnsureValidatorModule(FreeType::GuestLibrary* guestLibrary, FT_Library library, const char* name,
                               const FT_Module_Class* moduleClass, std::shared_lock<std::shared_mutex>& readLock) {
    if (!guestLibrary || !library || !moduleClass) return FT_Err_Invalid_Library_Handle;
    if (auto* probe = g_validatorInstallProbe.load(std::memory_order_acquire)) probe(name);
    readLock = std::shared_lock(guestLibrary->moduleMutex);
    if (FT_Get_Module(library, name)) return FT_Err_Ok;
    readLock.unlock();
    {
        const std::unique_lock writeLock(guestLibrary->moduleMutex);
        if (!FT_Get_Module(library, name)) {
            if (const FT_Error error = FT_Add_Module(library, moduleClass); error != FT_Err_Ok) {
                return error;
            }
        }
    }
    readLock = std::shared_lock(guestLibrary->moduleMutex);
    return FT_Err_Ok;
}
#endif

template <std::size_t Count, void (*FreeTable)(FT_Face, FT_Bytes)>
class ValidatedTableGuard {
public:
    ValidatedTableGuard(FreeType::GuestFace* owner, FT_Face face, const std::array<FT_Bytes, Count>& tables)
        : owner(owner), face(face), tables(tables) {
        owned.fill(true);
    }

    ValidatedTableGuard(const ValidatedTableGuard&) = delete;
    ValidatedTableGuard& operator=(const ValidatedTableGuard&) = delete;

    void RegisterAll(std::uint8_t kind) {
        const std::lock_guard lock(owner->validatedTablesMutex);
        for (std::size_t index = 0; index < Count; ++index) {
            if (tables[index]) {
                owner->validatedTables[tables[index]] = kind;
            }
        }
        registered = true;
    }

    ~ValidatedTableGuard() {
        if (registered) {
            const std::lock_guard lock(owner->validatedTablesMutex);
            for (std::size_t index = 0; index < Count; ++index) {
                if (owned[index] && tables[index]) {
                    owner->validatedTables.erase(tables[index]);
                }
            }
        }
        for (std::size_t index = 0; index < Count; ++index) {
            if (owned[index] && tables[index]) FreeTable(face, tables[index]);
        }
    }

    void Release(std::size_t index) noexcept { owned[index] = false; }

private:
    FreeType::GuestFace* owner = nullptr;
    FT_Face face = nullptr;
    std::array<FT_Bytes, Count> tables{};
    std::array<bool, Count> owned{};
    bool registered = false;
};

bool ConsumeValidatedTable(FreeType::GuestFace* owner, const std::uint8_t* table, std::uint8_t expectedKind) {
    const std::lock_guard lock(owner->validatedTablesMutex);
    const auto entry = owner->validatedTables.find(table);
    if (entry == owner->validatedTables.end() || entry->second != expectedKind) return false;
    owner->validatedTables.erase(entry);
    return true;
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
    const std::array<const std::uint8_t**, 5> destinations{baseTable, gdefTable, gposTable, gsubTable, jstfTable};
    if (HasOverlappingOutputs(destinations)) return FT_Err_Invalid_Argument;
    const PinnedFaceGuard pinned(face, __func__);
    if (!Writable(baseTable, sizeof(*baseTable)) || !Writable(gdefTable, sizeof(*gdefTable)) ||
        !Writable(gposTable, sizeof(*gposTable)) || !Writable(gsubTable, sizeof(*gsubTable)) ||
        !Writable(jstfTable, sizeof(*jstfTable))) {
        GuestFault_nid_no_patch(__func__);
    }
    std::shared_lock<std::shared_mutex> moduleLock;
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    if (const FT_Error moduleError = EnsureValidatorModule(pinned.Library(), pinned.HostLibrary(), "otvalid", &otv_module_class, moduleLock);
        moduleError != FT_Err_Ok) {
        return moduleError;
    }
#else
    moduleLock = std::shared_lock(pinned.Library()->moduleMutex);
#endif
    FT_Bytes base = nullptr;
    FT_Bytes gdef = nullptr;
    FT_Bytes gpos = nullptr;
    FT_Bytes gsub = nullptr;
    FT_Bytes jstf = nullptr;
    const FT_Error error = FT_OpenType_Validate(pinned.HostFace(), validationFlags, &base, &gdef, &gpos, &gsub, &jstf);
    moduleLock.unlock();
    if (error != FT_Err_Ok) return error;
    const std::array<FT_Bytes, 5> values{base, gdef, gpos, gsub, jstf};
    ValidatedTableGuard<5, FT_OpenType_Free> guard(pinned.Owner(), pinned.HostFace(), values);
    if (!Writable(baseTable, sizeof(*baseTable)) || !Writable(gdefTable, sizeof(*gdefTable)) ||
        !Writable(gposTable, sizeof(*gposTable)) || !Writable(gsubTable, sizeof(*gsubTable)) ||
        !Writable(jstfTable, sizeof(*jstfTable))) {
        GuestFault_nid_no_patch(__func__);
    }
    guard.RegisterAll(ValidatorKindOpenType);
    for (std::size_t index = 0; index < destinations.size(); ++index) {
        const std::uint8_t* entry = values[index];
        const bool crossesPage = CrossesPageBoundary(destinations[index], sizeof(entry));
        bool copied = false;
        try {
            copied = CopyOut(destinations[index], &entry, sizeof(entry));
        } catch (...) {
            if (crossesPage) guard.Release(index);
            throw;
        }
        if (!copied) {
            if (crossesPage) guard.Release(index);
            GuestFault_nid_no_patch(__func__);
        }
        guard.Release(index);
    }
    return FT_Err_Ok;
}

void APS5_VABI FT_OpenType_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table) {
    if (!face) return;
    const PinnedFaceGuard pinned(face, __func__);
    if (!table) return;
    if (!ConsumeValidatedTable(pinned.Owner(), table, ValidatorKindOpenType)) {
        GuestFault_nid_no_patch(__func__);
    }
    FT_OpenType_Free(pinned.HostFace(), table);
}

int APS5_VABI FT_TrueTypeGX_Validate_nid_postfix(FreeType::GuestFaceRec* face, std::uint32_t validationFlags,
                                                 const std::uint8_t** tables, std::uint32_t tableLength) {
    if (!face) return FT_Err_Invalid_Face_Handle;
    if (!tables) return FT_Err_Invalid_Argument;
    const PinnedFaceGuard pinned(face, __func__);
    if (tableLength > std::numeric_limits<std::size_t>::max() / sizeof(const std::uint8_t*)) {
        GuestFault_nid_no_patch(__func__);
    }
    const std::size_t totalBytes = static_cast<std::size_t>(tableLength) * sizeof(const std::uint8_t*);
    if (!Writable(tables, totalBytes)) GuestFault_nid_no_patch(__func__);
    std::shared_lock<std::shared_mutex> moduleLock;
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    if (const FT_Error moduleError = EnsureValidatorModule(pinned.Library(), pinned.HostLibrary(), "gxvalid", &gxv_module_class, moduleLock);
        moduleError != FT_Err_Ok) {
        return moduleError;
    }
#else
    moduleLock = std::shared_lock(pinned.Library()->moduleMutex);
#endif
    const bool hasGxValid = FT_Get_Module(pinned.HostLibrary(), "gxvalid") != nullptr;
    moduleLock.unlock();
    if (tableLength > 0 && hasGxValid) {
        ZeroGuestPointers(tables, tableLength, __func__);
    }
    std::array<FT_Bytes, FT_VALIDATE_GX_LENGTH> hostTables{};
    const std::uint32_t boundedLength = std::min<std::uint32_t>(tableLength, FT_VALIDATE_GX_LENGTH);
    moduleLock.lock();
    const FT_Error error = FT_TrueTypeGX_Validate(pinned.HostFace(), validationFlags, hostTables.data(), boundedLength);
    moduleLock.unlock();
    if (error != FT_Err_Ok) return error;
    ValidatedTableGuard<FT_VALIDATE_GX_LENGTH, FT_TrueTypeGX_Free> guard(pinned.Owner(), pinned.HostFace(), hostTables);
    if (boundedLength > 0) {
        const std::size_t copyBytes = static_cast<std::size_t>(boundedLength) * sizeof(const std::uint8_t*);
        if (!Writable(tables, copyBytes)) {
            GuestFault_nid_no_patch(__func__);
        }
        guard.RegisterAll(ValidatorKindTrueTypeGx);
        for (std::uint32_t index = 0; index < boundedLength; ++index) {
            const std::uint8_t* entry = hostTables[index];
            const bool crossesPage = CrossesPageBoundary(tables + index, sizeof(entry));
            bool copied = false;
            try {
                copied = CopyOut(tables + index, &entry, sizeof(entry));
            } catch (...) {
                if (crossesPage) guard.Release(index);
                throw;
            }
            if (!copied) {
                if (crossesPage) guard.Release(index);
                GuestFault_nid_no_patch(__func__);
            }
            guard.Release(index);
        }
    }
    return FT_Err_Ok;
}

void APS5_VABI FT_TrueTypeGX_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table) {
    if (!face) return;
    const PinnedFaceGuard pinned(face, __func__);
    if (!table) return;
    if (!ConsumeValidatedTable(pinned.Owner(), table, ValidatorKindTrueTypeGx)) {
        GuestFault_nid_no_patch(__func__);
    }
    FT_TrueTypeGX_Free(pinned.HostFace(), table);
}

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
void FreeTypeOtSetValidatorInstallProbe_nid_no_patch(void (*probe)(const char*)) {
    g_validatorInstallProbe.store(probe, std::memory_order_release);
}
#endif

}
