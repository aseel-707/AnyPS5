#include "prx/libcairo/include/Path.hpp"
#include "prx/libcairo/include/Pattern.hpp"
#include "prx/libcairo/include/SurfacePattern.hpp"

#include <CairoBackend.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

#ifdef _WIN32
extern "C" void _cairo_mutex_initialize();
#endif

static_assert(std::is_same_v<decltype(cairo_pattern_create_linear(0, 0, 0, 0)), CairoPattern*>);
static_assert(std::is_same_v<decltype(cairo_pattern_create_radial(0, 0, 0, 0, 0, 0)), CairoPattern*>);
static_assert(std::is_same_v<decltype(cairo_in_fill(nullptr, 0, 0)), int>);

namespace {

constexpr double Pi = 3.14159265358979323846;

cairo_pattern_t* Backend(CairoPattern* pattern) {
    return reinterpret_cast<cairo_pattern_t*>(pattern);
}

std::uint32_t Pixel(CairoSurface* surface, int x, int y) {
    cairo_surface_flush(surface);
    const unsigned char* data = cairo_image_surface_get_data(surface);
    std::uint32_t pixel = 0;
    std::memcpy(&pixel, data + y * cairo_image_surface_get_stride(surface) + x * 4, sizeof(pixel));
    return pixel;
}

void Lifecycle() {
    CairoPattern* linear = cairo_pattern_create_linear(0, 0, 8, 0);
    assert(aps5_cairo_pattern_status(Backend(linear)) == CAIRO_STATUS_SUCCESS);
    assert(aps5_cairo_pattern_get_type(Backend(linear)) == CAIRO_PATTERN_TYPE_LINEAR);
    assert(cairo_pattern_reference(linear) == linear);
    assert(aps5_cairo_pattern_get_reference_count(Backend(linear)) == 2);
    cairo_pattern_destroy(linear);
    assert(aps5_cairo_pattern_get_reference_count(Backend(linear)) == 1);
    cairo_pattern_destroy(linear);
    assert(cairo_pattern_reference(nullptr) == nullptr);
    cairo_pattern_destroy(nullptr);

    CairoPattern* radial = cairo_pattern_create_radial(4, 4, 0, 4, 4, 4);
    assert(aps5_cairo_pattern_get_type(Backend(radial)) == CAIRO_PATTERN_TYPE_RADIAL);
    cairo_pattern_add_color_stop_rgba(radial, 0, 1, 0, 0, 1);
    cairo_pattern_add_color_stop_rgba(radial, 1, 0, 0, 1, 0.5);
    int stops = 0;
    assert(aps5_cairo_pattern_get_color_stop_count(Backend(radial), &stops) == CAIRO_STATUS_SUCCESS && stops == 2);
    double offset = 0, red = 0, green = 0, blue = 0, alpha = 0;
    assert(aps5_cairo_pattern_get_color_stop_rgba(Backend(radial), 1, &offset, &red, &green, &blue, &alpha) ==
           CAIRO_STATUS_SUCCESS);
    assert(offset == 1 && red == 0 && blue == 1 && alpha == 0.5);

    cairo_pattern_set_extend(radial, CAIRO_EXTEND_REFLECT);
    assert(aps5_cairo_pattern_get_extend(Backend(radial)) == CAIRO_EXTEND_REFLECT);
    cairo_pattern_set_filter(radial, CAIRO_FILTER_NEAREST);
    assert(aps5_cairo_pattern_get_filter(Backend(radial)) == CAIRO_FILTER_NEAREST);
    const CairoMatrix matrix{2, 0, 0, 2, 3, 5};
    cairo_pattern_set_matrix(radial, &matrix);
    cairo_matrix_t stored{};
    aps5_cairo_pattern_get_matrix(Backend(radial), &stored);
    assert(stored.xx == 2 && stored.yy == 2 && stored.x0 == 3 && stored.y0 == 5);
    const CairoMatrix singular{0, 0, 0, 0, 0, 0};
    cairo_pattern_set_matrix(radial, &singular);
    assert(aps5_cairo_pattern_status(Backend(radial)) == CAIRO_STATUS_INVALID_MATRIX);
    cairo_pattern_destroy(radial);
}

void Gradient() {
    CairoSurface* target = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 1);
    CairoContext* context = cairo_create(target);
    CairoPattern* linear = cairo_pattern_create_linear(0, 0, 8, 0);
    cairo_pattern_add_color_stop_rgba(linear, 0, 0, 0, 0, 1);
    cairo_pattern_add_color_stop_rgba(linear, 1, 1, 1, 1, 1);
    cairo_set_source(context, linear);
    cairo_paint(context);
    std::uint32_t previous = 0;
    for (int x = 0; x < 8; ++x) {
        const std::uint32_t pixel = Pixel(target, x, 0);
        assert((pixel >> 24) == 0xff);
        assert((pixel & 0xff) >= (previous & 0xff));
        previous = pixel;
    }
    assert((Pixel(target, 0, 0) & 0xff) < 0x20 && (Pixel(target, 7, 0) & 0xff) > 0xe0);

    cairo_pattern_set_extend(linear, CAIRO_EXTEND_REPEAT);
    const CairoMatrix half{2, 0, 0, 1, 0, 0};
    cairo_pattern_set_matrix(linear, &half);
    cairo_paint(context);
    assert((Pixel(target, 3, 0) & 0xff) > 0xc0 && (Pixel(target, 4, 0) & 0xff) < 0x40);
    cairo_pattern_destroy(linear);
    cairo_destroy(context);
    cairo_surface_destroy(target);
}

void Arcs() {
    CairoSurface* target = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16);
    CairoContext* context = cairo_create(target);
    cairo_arc(context, 8, 8, 6, 0, 2 * Pi);
    assert(cairo_in_fill(context, 8, 8) == 1);
    assert(cairo_in_fill(context, 1, 1) == 0);
    cairo_set_source_rgb(context, 1, 0, 0);
    cairo_fill(context);
    assert(Pixel(target, 8, 8) == 0xffff0000u);
    assert(Pixel(target, 0, 0) == 0);
    assert(cairo_in_fill(nullptr, 8, 8) == 0);

    cairo_new_path(context);
    cairo_arc(context, 8, 8, 4, 0, Pi / 2);
    double x = 0, y = 0;
    cairo_get_current_point(context, &x, &y);
    assert(std::fabs(x - 8) < 1e-6 && std::fabs(y - 12) < 1e-6);
    cairo_new_path(context);
    cairo_arc_negative(context, 8, 8, 4, 0, -Pi / 2);
    cairo_get_current_point(context, &x, &y);
    assert(std::fabs(x - 8) < 1e-6 && std::fabs(y - 4) < 1e-6);
    cairo_new_path(context);
    cairo_arc_negative(context, 8, 8, 4, 0, Pi / 2);
    cairo_close_path(context);
    assert(cairo_in_fill(context, 6, 6) == 1);
    assert(cairo_in_fill(context, 9.5, 9.5) == 1);
    assert(cairo_in_fill(context, 10.5, 10.5) == 0);
    cairo_destroy(context);
    cairo_surface_destroy(target);
}

}

int main(int argc, char** argv) {
#ifdef _WIN32
    _cairo_mutex_initialize();
#endif
    assert(argc == 2);
    const std::string_view mode(argv[1]);
    if (mode == "lifecycle") Lifecycle();
    else if (mode == "gradient") Gradient();
    else if (mode == "arcs") Arcs();
    else return 1;
    aps5_cairo_debug_reset_static_data();
}
