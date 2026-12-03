#include "prx/libpng16/libpng16.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "1.6.59";
constexpr int kColorGray = 0;
constexpr int kColorRgb = 2;
constexpr int kInterlaceNone = 0;
constexpr int kInterlaceAdam7 = 1;
constexpr std::uint32_t kInfoGama = 0x0001;
constexpr std::uint32_t kInfoBkgd = 0x0020;
constexpr int kFillerAfter = 1;
constexpr int kFilterNone = 0x08;
constexpr int kHandleChunkNever = 1;

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int bitDepth = 0;
    int colorType = 0;
    int interlace = 0;
    int channels = 0;
    int passes = 0;
    bool hasGamma = false;
    double gamma = 0.0;
    bool hasBackground = false;
    std::vector<std::vector<std::uint8_t>> rows;
};

struct Cursor {
    const std::vector<std::uint8_t>* bytes;
    std::size_t offset;
};

int failures = 0;
int warnings = 0;
void* warningErrorPtr = nullptr;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        ++failures;
    }
}

void APS5_VABI WriteData(png_struct_def* png, std::uint8_t* data, std::size_t length) {
    auto* output = static_cast<std::vector<std::uint8_t>*>(png_get_io_ptr_nid_postfix(png));
    output->insert(output->end(), data, data + length);
}

void APS5_VABI ReadData(png_struct_def* png, std::uint8_t* data, std::size_t length) {
    auto* cursor = static_cast<Cursor*>(png_get_io_ptr_nid_postfix(png));
    if (cursor->offset + length > cursor->bytes->size()) {
        std::fputs("read past the encoded image\n", stderr);
        std::abort();
    }
    std::memcpy(data, cursor->bytes->data() + cursor->offset, length);
    cursor->offset += length;
}

void APS5_VABI CountWarning(png_struct_def* png, const char*) {
    ++warnings;
    warningErrorPtr = png_get_error_ptr_nid_postfix(png);
}

std::size_t RowBytes(std::uint32_t width, int bitDepth, int channels) {
    return (static_cast<std::size_t>(width) * bitDepth * channels + 7) / 8;
}

std::vector<std::uint8_t> Encode(std::uint32_t width, std::uint32_t height, int bitDepth, int colorType, int interlace,
                                 std::vector<std::vector<std::uint8_t>> rows) {
    std::vector<std::uint8_t> output;
    int errorTag = 0;
    png_struct_def* png = png_create_write_struct_nid_postfix(kVersion, &errorTag, nullptr, nullptr);
    png_info_def* info = png_create_info_struct_nid_postfix(png);
    Expect(png_get_error_ptr_nid_postfix(png) == &errorTag, "error pointer round trip");
    png_set_write_fn_nid_postfix(png, &output, WriteData, nullptr);
    Expect(png_get_io_ptr_nid_postfix(png) == &output, "write io pointer round trip");
    png_set_filter_nid_postfix(png, 0, kFilterNone);
    png_set_IHDR_nid_postfix(png, info, width, height, bitDepth, colorType, interlace, 0, 0);
    png_set_gAMA_nid_postfix(png, info, 0.5);
    const Png::Color16 background{0, 1, 0, 1, 1};
    png_set_bKGD_nid_postfix(png, info, &background);
    png_write_info_nid_postfix(png, info);
    std::vector<std::uint8_t*> pointers;
    for (auto& row : rows) {
        pointers.push_back(row.data());
    }
    png_write_image_nid_postfix(png, pointers.data());
    png_write_end_nid_postfix(png, nullptr);
    png_destroy_write_struct_nid_postfix(&png, &info);
    Expect(png == nullptr && info == nullptr, "write struct destroyed");
    return output;
}

template <typename Configure>
Image Decode(const std::vector<std::uint8_t>& encoded, Configure configure, bool rowByRow) {
    Image image;
    Cursor cursor{&encoded, 0};
    png_struct_def* png = png_create_read_struct_nid_postfix(kVersion, nullptr, nullptr, nullptr);
    png_info_def* info = png_create_info_struct_nid_postfix(png);
    png_info_def* endInfo = png_create_info_struct_nid_postfix(png);
    png_set_read_fn_nid_postfix(png, &cursor, ReadData);
    png_set_crc_action_nid_postfix(png, 0, 0);
    png_set_chunk_malloc_max_nid_postfix(png, 1u << 20);
    png_set_keep_unknown_chunks_nid_postfix(png, kHandleChunkNever, nullptr, 0);
    png_read_info_nid_postfix(png, info);
    image.interlace = png_get_interlace_type_nid_postfix(png, info);
    image.hasGamma = png_get_valid_nid_postfix(png, info, kInfoGama) != 0 && png_get_gAMA_nid_postfix(png, info, &image.gamma) != 0;
    image.hasBackground = png_get_valid_nid_postfix(png, info, kInfoBkgd) != 0;
    Png::Color* palette = nullptr;
    int paletteSize = 0;
    Expect(png_get_PLTE_nid_postfix(png, info, &palette, &paletteSize) == 0, "no palette");
    std::uint8_t* transAlpha = nullptr;
    int transCount = 0;
    Png::Color16* transColor = nullptr;
    Expect(png_get_tRNS_nid_postfix(png, info, &transAlpha, &transCount, &transColor) == 0, "no transparency");
    char* profileName = nullptr;
    int compression = 0;
    std::uint8_t* profile = nullptr;
    std::uint32_t profileLength = 0;
    Expect(png_get_iCCP_nid_postfix(png, info, &profileName, &compression, &profile, &profileLength) == 0, "no profile");
    configure(png);
    image.passes = png_set_interlace_handling_nid_postfix(png);
    png_read_update_info_nid_postfix(png, info);
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int interlace = 0;
    int compressionMethod = 0;
    int filterMethod = 0;
    Expect(png_get_IHDR_nid_postfix(png, info, &width, &height, &image.bitDepth, &image.colorType, &interlace, &compressionMethod,
                                    &filterMethod) == 1,
           "IHDR present");
    image.width = png_get_image_width_nid_postfix(png, info);
    image.height = png_get_image_height_nid_postfix(png, info);
    Expect(width == image.width && height == image.height, "IHDR size matches the getters");
    Expect(png_get_bit_depth_nid_postfix(png, info) == image.bitDepth, "bit depth getter");
    Expect(png_get_color_type_nid_postfix(png, info) == image.colorType, "color type getter");
    image.channels = png_get_channels_nid_postfix(png, info);
    image.rows.assign(image.height, std::vector<std::uint8_t>(RowBytes(image.width, image.bitDepth, image.channels)));
    if (rowByRow) {
        for (auto& row : image.rows) {
            png_read_row_nid_postfix(png, row.data(), nullptr);
        }
    } else {
        std::vector<std::uint8_t*> pointers;
        for (auto& row : image.rows) {
            pointers.push_back(row.data());
        }
        png_read_image_nid_postfix(png, pointers.data());
    }
    png_read_end_nid_postfix(png, endInfo);
    Expect(cursor.offset == encoded.size(), "whole stream consumed");
    png_destroy_read_struct_nid_postfix(&png, &info, &endInfo);
    Expect(png == nullptr && info == nullptr && endInfo == nullptr, "read struct destroyed");
    return image;
}

void TestSave() {
    std::uint8_t bytes[4]{};
    png_save_uint_16_nid_postfix(bytes, 0xabcd);
    Expect(bytes[0] == 0xab && bytes[1] == 0xcd, "save uint16");
    png_save_uint_32_nid_postfix(bytes, 0x12345678);
    Expect(bytes[0] == 0x12 && bytes[1] == 0x34 && bytes[2] == 0x56 && bytes[3] == 0x78, "save uint32");
}

void TestVersionMismatchWarns() {
    int errorTag = 0;
    png_struct_def* png = png_create_read_struct_nid_postfix("1.5.0", &errorTag, nullptr, CountWarning);
    Expect(png == nullptr, "mismatched version rejected");
    Expect(warnings == 1 && warningErrorPtr == &errorTag, "mismatch warning reaches the guest with its error pointer");
}

void TestRgbRoundTripWithFiller() {
    std::vector<std::vector<std::uint8_t>> rows{{1, 2, 3, 4, 5, 6, 7, 8, 9}, {10, 11, 12, 13, 14, 15, 16, 17, 18}};
    const auto encoded = Encode(3, 2, 8, kColorRgb, kInterlaceNone, rows);
    const Image plain = Decode(encoded, [](png_struct_def*) {}, true);
    Expect(plain.width == 3 && plain.height == 2 && plain.bitDepth == 8 && plain.colorType == kColorRgb, "RGB header");
    Expect(plain.channels == 3 && plain.passes == 1 && plain.interlace == kInterlaceNone, "RGB layout");
    Expect(plain.hasGamma && plain.gamma > 0.49999 && plain.gamma < 0.50001, "gAMA round trip");
    Expect(plain.hasBackground, "bKGD round trip");
    Expect(plain.rows == rows, "RGB pixels");
    const Image filled = Decode(encoded, [](png_struct_def* png) { png_set_filler_nid_postfix(png, 0xff, kFillerAfter); }, false);
    Expect(filled.channels == 4, "filler adds a channel");
    Expect(filled.rows[1] == std::vector<std::uint8_t>{10, 11, 12, 0xff, 13, 14, 15, 0xff, 16, 17, 18, 0xff}, "filler pixels");
}

void TestOneBitGray() {
    const auto encoded = Encode(8, 1, 1, kColorGray, kInterlaceNone, {{0b10110000}});
    const Image packed = Decode(encoded, [](png_struct_def*) {}, false);
    Expect(packed.rows[0] == std::vector<std::uint8_t>{0b10110000}, "packed 1-bit row");
    const Image swapped = Decode(encoded, [](png_struct_def* png) { png_set_packswap_nid_postfix(png); }, false);
    Expect(swapped.rows[0] == std::vector<std::uint8_t>{0b00001101}, "packswap row");
    const Image unpacked = Decode(encoded, [](png_struct_def* png) { png_set_packing_nid_postfix(png); }, false);
    Expect(unpacked.bitDepth == 8 && unpacked.rows[0] == std::vector<std::uint8_t>{1, 0, 1, 1, 0, 0, 0, 0}, "packing row");
    const Image expanded = Decode(encoded,
                                  [](png_struct_def* png) {
                                      png_set_expand_gray_1_2_4_to_8_nid_postfix(png);
                                      png_set_palette_to_rgb_nid_postfix(png);
                                      png_set_tRNS_to_alpha_nid_postfix(png);
                                  },
                                  false);
    Expect(expanded.rows[0] == std::vector<std::uint8_t>{255, 0, 255, 255, 0, 0, 0, 0}, "expanded gray row");
    const Image rgb = Decode(encoded,
                             [](png_struct_def* png) {
                                 png_set_expand_nid_postfix(png);
                                 png_set_gray_to_rgb_nid_postfix(png);
                             },
                             false);
    Expect(rgb.colorType == kColorRgb && rgb.channels == 3, "gray to RGB layout");
    Expect(rgb.rows[0][0] == 255 && rgb.rows[0][1] == 255 && rgb.rows[0][2] == 255 && rgb.rows[0][3] == 0, "gray to RGB pixels");
}

void TestSixteenBitGray() {
    const auto encoded = Encode(1, 1, 16, kColorGray, kInterlaceNone, {{0x12, 0x34}});
    const Image swapped = Decode(encoded, [](png_struct_def* png) { png_set_swap_nid_postfix(png); }, false);
    Expect(swapped.rows[0] == std::vector<std::uint8_t>{0x34, 0x12}, "swap row");
    const Image stripped = Decode(encoded, [](png_struct_def* png) { png_set_strip_16_nid_postfix(png); }, false);
    Expect(stripped.bitDepth == 8 && stripped.rows[0] == std::vector<std::uint8_t>{0x12}, "strip16 row");
    const Image corrected = Decode(encoded, [](png_struct_def* png) { png_set_gamma_nid_postfix(png, 1.0, 1.0); }, false);
    Expect(corrected.rows[0] == std::vector<std::uint8_t>{0x12, 0x34}, "identity gamma keeps pixels");
}

void TestInterlaced() {
    std::vector<std::vector<std::uint8_t>> rows;
    for (std::uint8_t y = 0; y < 9; ++y) {
        std::vector<std::uint8_t> row;
        for (std::uint8_t x = 0; x < 9; ++x) {
            row.push_back(static_cast<std::uint8_t>(y * 9 + x));
        }
        rows.push_back(row);
    }
    const Image image = Decode(Encode(9, 9, 8, kColorGray, kInterlaceAdam7, rows), [](png_struct_def*) {}, false);
    Expect(image.interlace == kInterlaceAdam7 && image.passes == 7, "Adam7 passes");
    Expect(image.rows == rows, "Adam7 pixels");
}

}

int main() {
    TestSave();
    TestVersionMismatchWarns();
    TestRgbRoundTripWithFiller();
    TestOneBitGray();
    TestSixteenBitGray();
    TestInterlaced();
    return failures == 0 ? 0 : 1;
}
