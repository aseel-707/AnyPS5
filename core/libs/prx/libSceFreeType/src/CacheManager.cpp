#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include FT_CACHE_H
#include FT_MODULE_H

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>

static_assert(sizeof(FT_UInt) == sizeof(std::uint32_t));

namespace FreeType {

namespace {

struct CacheManager {
    GuestLibrary* library;
    GuestFaceRequester requester;
    void* requestData;
    FTC_Manager native = nullptr;
};

struct RegisteredLibraryEntry {
    std::list<CacheManager> managers;
    std::size_t activeUses = 0;
    bool closing = false;
};

std::mutex cacheMutex;
std::condition_variable cacheCv;
std::unordered_map<GuestLibrary*, RegisteredLibraryEntry> cacheManagers;

class LibraryPin {
public:
    LibraryPin() = default;
    LibraryPin(const LibraryPin&) = delete;
    LibraryPin& operator=(const LibraryPin&) = delete;

    void Attach(RegisteredLibraryEntry* entry) {
        entry_ = entry;
        ++entry_->activeUses;
    }

    ~LibraryPin() {
        if (!entry_) return;
        bool notify = false;
        {
            std::lock_guard lock(cacheMutex);
            if (--entry_->activeUses == 0) notify = true;
        }
        if (notify) cacheCv.notify_all();
    }

private:
    RegisteredLibraryEntry* entry_ = nullptr;
};

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

bool CopyInSafe(void* destination, const void* source, std::size_t bytes) {
    const ErrnoGuard errnoGuard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

FT_Error RequestFace(FTC_FaceID faceId, FT_Library, FT_Pointer requestData, FT_Face* target) {
    const auto& manager = *static_cast<const CacheManager*>(requestData);
    GuestFaceRec* face = nullptr;
    const FT_Error error = manager.requester(faceId, manager.library, manager.requestData, &face);
    if (error) return error;

    std::lock_guard lock(manager.library->facesMutex);
    const auto& faces = manager.library->faces;
    const auto owner = std::find_if(faces.begin(), faces.end(), [face](const auto& candidate) { return &candidate->rec == face; });
    if (owner == faces.end() || (*owner)->finalized || !(*owner)->host) return FT_Err_Invalid_Face_Handle;
    *target = (*owner)->host;
    return FT_Err_Ok;
}

}

bool RegisterCacheLibrary_nid_no_patch(GuestLibrary* library) {
    try {
        std::lock_guard lock(cacheMutex);
        return cacheManagers.try_emplace(library).second;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

extern "C" bool FreeTypeIsRegisteredLibrary_nid_no_patch(const FreeType::GuestLibrary* library) {
    if (!library) return false;
    std::lock_guard lock(cacheMutex);
    const auto entry = cacheManagers.find(const_cast<FreeType::GuestLibrary*>(library));
    return entry != cacheManagers.end() && !entry->second.closing;
}

extern "C" bool FreeTypeWithRegisteredLibrary_nid_no_patch(const FreeType::GuestLibrary* library,
                                                           bool (*callback)(FT_Library, void*),
                                                           void* context) {
    if (!library || !callback) return false;
    LibraryPin pin;
    FT_Library host = nullptr;
    {
        std::lock_guard lock(cacheMutex);
        const auto entry = cacheManagers.find(const_cast<FreeType::GuestLibrary*>(library));
        if (entry == cacheManagers.end() || entry->second.closing || !entry->first->host) return false;
        host = entry->first->host;
        pin.Attach(&entry->second);
    }
    return callback(host, context);
}

extern "C" bool FreeTypeIsRegisteredLibraryWithHost_nid_no_patch(const FreeType::GuestLibrary* library, FT_Library host) {
    if (!library || !host) return false;
    std::lock_guard lock(cacheMutex);
    if (cacheManagers.find(const_cast<FreeType::GuestLibrary*>(library)) == cacheManagers.end()) return false;
    return library->host == host;
}

extern "C" bool FreeTypePinLibrary_nid_no_patch(FreeType::GuestLibrary* library, FT_Library* outHostLibrary) {
    if (!library) return false;
    std::lock_guard lock(cacheMutex);
    const auto entry = cacheManagers.find(library);
    if (entry == cacheManagers.end() || entry->second.closing || !library->host) return false;
    if (FT_Reference_Library(library->host) != FT_Err_Ok) return false;
    ++library->references;
    if (outHostLibrary) *outHostLibrary = library->host;
    return true;
}

extern "C" int FreeTypeReferenceRegisteredLibrary_nid_no_patch(FreeType::GuestLibrary* library, bool* outHandled) {
    if (outHandled) *outHandled = false;
    if (!library) return FT_Err_Invalid_Library_Handle;
    std::lock_guard lock(cacheMutex);
    const auto entry = cacheManagers.find(library);
    if (entry != cacheManagers.end()) {
        if (outHandled) *outHandled = true;
        if (entry->second.closing || !library->host) return FT_Err_Invalid_Library_Handle;
        const FT_Error error = FT_Reference_Library(library->host);
        if (error == FT_Err_Ok) ++library->references;
        return error;
    }
    if (FreeType::FreeTypeIsLibraryObjectPoolAddress_nid_no_patch(library)) {
        if (outHandled) *outHandled = true;
        return FT_Err_Invalid_Library_Handle;
    }
    return FT_Err_Invalid_Library_Handle;
}

extern "C" int FreeTypeReleaseLibrary_nid_no_patch(FreeType::GuestLibrary* library, bool allowCustomMemory) {
    if (!library) return FT_Done_FreeType(nullptr);
    FT_Library host = nullptr;
    bool useDoneLibrary = false;
    std::list<CacheManager> managers;
    {
        std::unique_lock lock(cacheMutex);
        const auto entry = cacheManagers.find(library);
        if (entry == cacheManagers.end() || entry->second.closing) return FT_Err_Invalid_Library_Handle;
        host = library->host;
        if (library->references > 1) {
            const FT_Error error = FT_Done_Library(host);
            if (error == 0) --library->references;
            return error;
        }
        if (!allowCustomMemory && library->guestMemory && !library->borrowedMemory) {
            NotImplemented_nid_no_patch("FT_Done_FreeType");
        }
        useDoneLibrary = (library->guestMemory != nullptr || library->borrowedMemory != nullptr);
        RegisteredLibraryEntry& state = entry->second;
        state.closing = true;
        cacheCv.wait(lock, [&] { return state.activeUses == 0; });
        managers.splice(managers.end(), state.managers);
    }
    for (auto& manager : managers) FTC_Manager_Done(manager.native);
    const FT_Error error = useDoneLibrary ? FT_Done_Library(host) : FT_Done_FreeType(host);
    {
        std::lock_guard lock(cacheMutex);
        cacheManagers.erase(library);
    }
    if (error == 0) delete library;
    return error;
}

extern "C" void FreeTypeUnpinLibrary_nid_no_patch(FreeType::GuestLibrary* library) {
    (void)FreeTypeReleaseLibrary_nid_no_patch(library, true);
}

extern "C" bool FreeTypePinFace_nid_no_patch(FreeType::GuestFaceRec* face, FreeType::GuestFace** outFace,
                                             FT_Face* outHostFace, FT_Library* outHostLibrary) {
    if (!face || !outFace || !outHostFace || !outHostLibrary) return false;
    void* internal = nullptr;
    if (!CopyInSafe(&internal, &face->internal, sizeof(internal)) || !internal) return false;
    auto* owner = static_cast<FreeType::GuestFace*>(internal);
    FreeType::GuestLibrary* library = nullptr;
    if (!CopyInSafe(&library, &owner->library, sizeof(library)) || !library) return false;

    std::lock_guard lock(cacheMutex);
    const auto entry = cacheManagers.find(library);
    if (entry == cacheManagers.end() || entry->second.closing || !library->host) return false;
    std::lock_guard facesLock(library->facesMutex);
    for (const auto& candidate : library->faces) {
        if (candidate.get() == owner && &candidate->rec == face && !candidate->finalized && candidate->host) {
            if (FT_Reference_Library(library->host) != FT_Err_Ok) return false;
            if (candidate->pinCount == 0) {
                if (FT_Reference_Face(candidate->host) != FT_Err_Ok) {
                    FT_Done_Library(library->host);
                    return false;
                }
            }
            ++candidate->pinCount;
            ++library->references;
            *outFace = owner;
            *outHostFace = candidate->host;
            *outHostLibrary = library->host;
            return true;
        }
    }
    return false;
}

extern "C" void FreeTypeUnpinFace_nid_no_patch(FreeType::GuestLibrary* library, FreeType::GuestFace* owner, FT_Face hostFace) {
    bool releaseNative = false;
    if (library && owner) {
        std::lock_guard facesLock(library->facesMutex);
        if (owner->pinCount > 0) {
            --owner->pinCount;
            releaseNative = (owner->pinCount == 0);
        }
    }
    if (releaseNative && hostFace) FT_Done_Face(hostFace);
    if (library) FreeTypeUnpinLibrary_nid_no_patch(library);
}

bool DestroyCacheManagers_nid_no_patch(GuestLibrary* library) {
    std::list<CacheManager> managers;
    {
        std::unique_lock lock(cacheMutex);
        const auto entry = cacheManagers.find(library);
        if (entry == cacheManagers.end() || entry->second.closing) return false;
        RegisteredLibraryEntry& state = entry->second;
        state.closing = true;
        cacheCv.wait(lock, [&] { return state.activeUses == 0; });
        managers.splice(managers.end(), state.managers);
        cacheManagers.erase(library);
    }
    for (auto& manager : managers) FTC_Manager_Done(manager.native);
    return true;
}

extern "C" int FreeTypeNewCacheManager_nid_no_patch(GuestLibrary* library, std::uint32_t maxFaces, std::uint32_t maxSizes,
                                                  std::uint64_t maxBytes, GuestFaceRequester requester, void* reqData, void** target, const char* function) {
    const ErrnoGuard errnoGuard;
    LibraryPin pin;
    FT_Library host = nullptr;
    {
        std::lock_guard lock(cacheMutex);
        const auto entry = cacheManagers.find(library);
        if (entry == cacheManagers.end() || entry->second.closing) return FT_Err_Invalid_Library_Handle;
        if (!target || !requester) return FT_Err_Invalid_Argument;
        host = entry->first->host;
        pin.Attach(&entry->second);
    }
    if (!host) return FT_Err_Invalid_Library_Handle;
    GuestArena::HostWrite write(target, sizeof(*target));
    if (!write.Open() || !GuestWritable_nid_no_patch(target, sizeof(*target))) return FT_Err_Invalid_Argument;
    if (!std::in_range<FT_ULong>(maxBytes)) NotImplemented_nid_no_patch(function);

    try {
        std::list<CacheManager> pending;
        auto& manager = pending.emplace_back(library, requester, reqData);
        const FT_Error error = FTC_Manager_New(host, maxFaces, maxSizes, static_cast<FT_ULong>(maxBytes), RequestFace, &manager, &manager.native);
        if (error) return error;
        std::unique_ptr<FTC_ManagerRec_, decltype(&FTC_Manager_Done)> native(manager.native, &FTC_Manager_Done);
        void* handle = native.get();
        {
            std::lock_guard lock(cacheMutex);
            const auto entry = cacheManagers.find(library);
            if (entry == cacheManagers.end() || entry->second.closing) return FT_Err_Invalid_Library_Handle;
            if (!GuestCopyOut_nid_no_patch(target, &handle, sizeof(handle))) return FT_Err_Invalid_Argument;
            entry->second.managers.splice(entry->second.managers.end(), pending);
            native.release();
        }
        return FT_Err_Ok;
    } catch (const std::bad_alloc&) {
        return FT_Err_Out_Of_Memory;
    }
}

}
