#include "prx/libSceFreeTypeOt/include/Library.hpp"
#include "prx/libSceFreeType/include/Api.hpp"
#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libc/include/General.hpp"

#include <ft2build.h>
#include FT_DRIVER_H
#include FT_MODULE_H
#include FT_RENDER_H

#include <cerrno>
#include <cstddef>
#if defined(_WIN32)
#include <array>
#include <mutex>
#include <stdexcept>
#include <utility>
#endif

namespace {

constexpr std::uint32_t MaxDebugHooks = 4;

bool CopyIn(void* destination, const void* source, std::size_t bytes) {
    const int saved = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = saved;
    return ok;
}

FT_Library ReadLibrary(FreeType::GuestLibrary* library, const char* function) {
    FT_Library host = nullptr;
    if (!CopyIn(&host, &library->host, sizeof(host)) || !host) GuestFault_nid_no_patch(function);
    return host;
}

class PinnedLibraryGuard {
public:
    explicit PinnedLibraryGuard(FreeType::GuestLibrary* library) {
        if (FreeTypePinLibrary_nid_no_patch(library, &host)) {
            pinned = library;
        }
    }

    PinnedLibraryGuard(const PinnedLibraryGuard&) = delete;
    PinnedLibraryGuard& operator=(const PinnedLibraryGuard&) = delete;

    ~PinnedLibraryGuard() {
        if (pinned) FreeTypeUnpinLibrary_nid_no_patch(pinned);
    }

    FreeType::GuestLibrary* Library() const { return pinned; }
    FT_Library Host() const { return host; }

private:
    FreeType::GuestLibrary* pinned = nullptr;
    FT_Library host = nullptr;
};

#if defined(_WIN32)
constexpr std::size_t MaxDebugHookTrampolines = 256;

struct DebugHookSlot {
    FreeType::GuestLibrary* guest = nullptr;
    FT_Library host = nullptr;
    std::uint32_t hookIndex = 0;
    FreeType::GuestDebugHookFunc hook = nullptr;
};

std::mutex g_debugHookMutex;
std::array<DebugHookSlot, MaxDebugHookTrampolines> g_debugHookSlots{};

template <std::size_t Entry>
FT_Error InvokeGuestDebugHook(void* argument) {
    FreeType::GuestDebugHookFunc hook = nullptr;
    {
        const std::lock_guard lock(g_debugHookMutex);
        hook = g_debugHookSlots[Entry].hook;
    }
    return hook ? static_cast<FT_Error>(hook(argument)) : FT_Err_Ok;
}

template <std::size_t... Indices>
constexpr std::array<FT_DebugHook_Func, sizeof...(Indices)> MakeDebugHookTrampolines(std::index_sequence<Indices...>) {
    return {InvokeGuestDebugHook<Indices>...};
}

constexpr auto g_debugHookTrampolines = MakeDebugHookTrampolines(std::make_index_sequence<MaxDebugHookTrampolines>{});

FT_DebugHook_Func RegisterDebugHookTrampoline(FreeType::GuestLibrary* library, FT_Library host, std::uint32_t hookIndex,
                                              FreeType::GuestDebugHookFunc debugHook) {
    const std::lock_guard lock(g_debugHookMutex);
    std::size_t freeIndex = MaxDebugHookTrampolines;
    for (std::size_t index = 0; index < g_debugHookSlots.size(); ++index) {
        auto& entry = g_debugHookSlots[index];
        if (entry.guest == library && entry.host == host && entry.hookIndex == hookIndex) {
            entry.hook = debugHook;
            return g_debugHookTrampolines[index];
        }
        if (freeIndex == MaxDebugHookTrampolines) {
            const bool alive = entry.guest && FreeTypeIsRegisteredLibraryWithHost_nid_no_patch(entry.guest, entry.host);
            if (!alive) freeIndex = index;
        }
    }
    if (freeIndex == MaxDebugHookTrampolines) {
        throw std::runtime_error("FT_Set_Debug_Hook: debug hook trampoline table exhausted");
    }
    g_debugHookSlots[freeIndex] = DebugHookSlot{library, host, hookIndex, debugHook};
    return g_debugHookTrampolines[freeIndex];
}
#endif

void SelectClassicInterpreter(FreeType::GuestLibrary* library, const char* caller) {
    FT_Library host = nullptr;
    if (!CopyIn(&host, &library->host, sizeof(host))) GuestFault_nid_no_patch(caller);
    const FT_UInt version = TT_INTERPRETER_VERSION_35;
    static_cast<void>(FT_Property_Set(host, "truetype", "interpreter-version", &version));
}

}

extern "C" {

int APS5_VABI sceFreeTypeOtInitFreeType_nid_no_patch(FreeType::GuestLibrary** alibrary) {
    const int error = FreeTypeInitFreeType_nid_no_patch(alibrary);
    if (error != 0) return error;
    FreeType::GuestLibrary* library = nullptr;
    if (!CopyIn(&library, alibrary, sizeof(library))) GuestFault_nid_no_patch(__func__);
    SelectClassicInterpreter(library, __func__);
    return 0;
}
APS5_EXPORT("GNsiLzm4SH8", sceFreeTypeOtInitFreeType_nid_no_patch);

void APS5_VABI sceFreeTypeOtAddDefaultModules_nid_no_patch(FreeType::GuestLibrary* library) {
    FreeTypeAddDefaultModules_nid_no_patch(library);
    if (library) SelectClassicInterpreter(library, __func__);
}
APS5_EXPORT("pSgOzwkzx4Y", sceFreeTypeOtAddDefaultModules_nid_no_patch);

int APS5_VABI FT_Reference_Library_nid_postfix(FreeType::GuestLibrary* library) {
    return FreeTypeReferenceLibrary_nid_no_patch(library);
}

int APS5_VABI FT_New_Library_nid_postfix(FreeType::GuestMemoryRec* memory, FreeType::GuestLibrary** alibrary) {
    return FreeTypeNewLibrary_nid_no_patch(memory, alibrary);
}

void APS5_VABI FT_Set_Debug_Hook_nid_postfix(FreeType::GuestLibrary* library, std::uint32_t hookIndex, FreeType::GuestDebugHookFunc debugHook) {
    if (!library || !debugHook || hookIndex >= MaxDebugHooks) return;
    const PinnedLibraryGuard pinned(library);
    if (!pinned.Library() || !pinned.Host()) GuestFault_nid_no_patch(__func__);
#if defined(_WIN32)
    FT_Set_Debug_Hook(pinned.Host(), hookIndex, RegisterDebugHookTrampoline(pinned.Library(), pinned.Host(), hookIndex, debugHook));
#else
    FT_Set_Debug_Hook(pinned.Host(), hookIndex, reinterpret_cast<FT_DebugHook_Func>(debugHook));
#endif
}

}

#if defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
extern "C" void* APS5_VABI FT_Lookup_Renderer_nid_postfix(FreeType::GuestLibrary* library, std::uint32_t format, void** node) {
    if (!library) return nullptr;
    if (node) NotImplemented_nid_no_patch("FT_Lookup_Renderer");
    const FT_Library host = ReadLibrary(library, "FT_Lookup_Renderer");
    if (!FreeType::InGlyphFormatRange(format)) return nullptr;
    return FT_Get_Renderer(host, static_cast<FT_Glyph_Format>(format));
}
#else
#include <freetype/internal/ftobjs.h>

namespace {

FT_ListNode ReadNode(FT_Library library, void** node) {
    FT_ListNode current = nullptr;
    if (!CopyIn(&current, node, sizeof(current))) GuestFault_nid_no_patch("FT_Lookup_Renderer");
    if (!current) return nullptr;
    FT_ListNode entry = library->renderers.head;
    while (entry && entry != current) entry = entry->next;
    if (!entry) NotImplemented_nid_no_patch("FT_Lookup_Renderer");
    return current;
}

void WriteNode(void** node, FT_ListNode value) {
    const int saved = errno;
    const bool ok = GuestCopyOut_nid_no_patch(node, &value, sizeof(value));
    errno = saved;
    if (!ok) GuestFault_nid_no_patch("FT_Lookup_Renderer");
}

}

extern "C" void* APS5_VABI FT_Lookup_Renderer_nid_postfix(FreeType::GuestLibrary* library, std::uint32_t format, void** node) {
    if (!library) return nullptr;
    const FT_Library host = ReadLibrary(library, "FT_Lookup_Renderer");
    if (!FreeType::InGlyphFormatRange(format)) {
        if (node) {
            ReadNode(host, node);
            WriteNode(node, nullptr);
        }
        return nullptr;
    }
    const auto glyphFormat = static_cast<FT_Glyph_Format>(format);
    if (!node) return FT_Lookup_Renderer(host, glyphFormat, nullptr);
    FT_ListNode current = ReadNode(host, node);
    const FT_Renderer renderer = FT_Lookup_Renderer(host, glyphFormat, &current);
    WriteNode(node, current);
    return renderer;
}
#endif
