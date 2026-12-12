#include "prx/libSceFreeType/include/Api.hpp"
#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include FT_LCD_FILTER_H

#include <array>
#include <cerrno>
#include <cstdint>

using namespace FreeType;

namespace {

#ifdef FT_CONFIG_OPTION_SUBPIXEL_RENDERING
constexpr bool SubpixelRendering = true;
#else
constexpr bool SubpixelRendering = false;
#endif

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() noexcept { errno = saved; }
};

FT_Library ReadGuestLibrary(GuestLibrary* library, const char* func) {
    if (!library) return nullptr;
    FT_Library host = nullptr;
    bool copied = false;
    if (reinterpret_cast<std::uintptr_t>(library) % alignof(GuestLibrary) == 0) {
        const ErrnoGuard savedErrno;
        copied = GuestCopyIn_nid_no_patch(&host, &library->host, sizeof(host));
    }
    if (!copied) GuestFault_nid_no_patch(func);
    return host;
}

}

extern "C" {

int APS5_VABI FT_Library_SetLcdFilter_nid_postfix(GuestLibrary* library, std::int32_t filter) {
    if constexpr (!SubpixelRendering) return FT_Library_SetLcdFilter(nullptr, static_cast<FT_LcdFilter>(filter));
    return FT_Library_SetLcdFilter(ReadGuestLibrary(library, __func__), static_cast<FT_LcdFilter>(filter));
}

int APS5_VABI FT_Library_SetLcdFilterWeights_nid_postfix(GuestLibrary* library, unsigned char* weights) {
    if constexpr (!SubpixelRendering) return FT_Library_SetLcdFilterWeights(nullptr, nullptr);
    const FT_Library host = ReadGuestLibrary(library, __func__);
    if (!weights) return FT_Library_SetLcdFilterWeights(host, nullptr);
    std::array<unsigned char, FT_LCD_FILTER_FIVE_TAPS> copy{};
    bool copied = false;
    {
        const ErrnoGuard savedErrno;
        copied = GuestCopyIn_nid_no_patch(copy.data(), weights, copy.size());
    }
    if (!copied) GuestFault_nid_no_patch(__func__);
    return FT_Library_SetLcdFilterWeights(host, copy.data());
}

}
