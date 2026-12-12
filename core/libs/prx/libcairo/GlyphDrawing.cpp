#include "prx/libcairo/include/GlyphDrawing.hpp"
#include "prx/libc/include/General.hpp"

#include <CairoBackend.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

static_assert(sizeof(CairoGlyph) == 24);
static_assert(offsetof(CairoGlyph, x) == 8);
static_assert(offsetof(CairoGlyph, y) == 16);

namespace {

struct PreserveErrno {
    int value = errno;
    ~PreserveErrno() { errno = value; }
};

cairo_t* Backend(CairoContext* context, const char* function) {
    if (!context) GuestFault_nid_no_patch(function);
    return reinterpret_cast<cairo_t*>(context);
}

template<typename Draw>
void WithGlyphs(CairoContext* context, const CairoGlyph* glyphs, int numGlyphs, const char* function, Draw draw) {
    PreserveErrno preserved;
    cairo_t* cr = Backend(context, function);
    if (aps5_cairo_status(cr) != CAIRO_STATUS_SUCCESS) return;
    if (!glyphs || numGlyphs <= 0) {
        draw(cr, nullptr, numGlyphs);
        return;
    }
    const auto total = static_cast<std::size_t>(numGlyphs);
    std::vector<cairo_glyph_t> host;
    std::array<CairoGlyph, 256> chunkBuffer{};
    for (std::size_t done = 0; done < total;) {
        const std::size_t chunk = std::min(total - done, chunkBuffer.size());
        if (!GuestCopyIn_nid_no_patch(chunkBuffer.data(), glyphs + done, chunk * sizeof(CairoGlyph)))
            GuestFault_nid_no_patch(function);
        for (std::size_t i = 0; i < chunk; ++i) {
            const auto& glyph = chunkBuffer[i];
            if constexpr (sizeof(unsigned long) < sizeof(std::uint64_t)) {
                if (glyph.index > std::numeric_limits<unsigned long>::max())
                    throw std::runtime_error("cairo glyph drawing: glyph index exceeds host unsigned long");
            }
            host.push_back({static_cast<unsigned long>(glyph.index), glyph.x, glyph.y});
        }
        done += chunk;
    }
    draw(cr, host.data(), numGlyphs);
}

}

extern "C" {

void APS5_VABI cairo_show_glyphs(CairoContext* context, const CairoGlyph* glyphs, int numGlyphs) {
    WithGlyphs(context, glyphs, numGlyphs, __func__, [](cairo_t* cr, const cairo_glyph_t* host, int count) {
        aps5_cairo_show_glyphs(cr, host, count);
    });
}

void APS5_VABI cairo_glyph_path(CairoContext* context, const CairoGlyph* glyphs, int numGlyphs) {
    WithGlyphs(context, glyphs, numGlyphs, __func__, [](cairo_t* cr, const cairo_glyph_t* host, int count) {
        aps5_cairo_glyph_path(cr, host, count);
    });
}

}
