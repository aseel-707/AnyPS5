#include "prx/libc/include/FileStream.hpp"
#include "prx/libpng16/libpng16.hpp"
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <random>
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
        png_error_nid_postfix(png, "guest stream ended");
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

std::jmp_buf* activeJump = nullptr;
std::string lastError;

void APS5_VABI GuestLongjmp(void* buffer, int value) {
    if (buffer != activeJump) {
        std::fputs("longjmp received a foreign buffer\n", stderr);
        std::abort();
    }
    std::longjmp(*static_cast<std::jmp_buf*>(buffer), value);
}

void APS5_VABI RecordError(png_struct_def*, const char* message) {
    lastError = message;
}

bool ReadInfoJumps(const std::vector<std::uint8_t>& encoded, Png::ErrorFn errorFn) {
    Cursor cursor{&encoded, 0};
    png_struct_def* png = png_create_read_struct_nid_postfix(kVersion, nullptr, errorFn, CountWarning);
    png_info_def* info = png_create_info_struct_nid_postfix(png);
    png_set_read_fn_nid_postfix(png, &cursor, ReadData);
    activeJump = static_cast<std::jmp_buf*>(png_set_longjmp_fn_nid_postfix(png, GuestLongjmp, sizeof(std::jmp_buf)));
    volatile bool jumped = false;
    if (setjmp(*activeJump) == 0) {
        png_read_info_nid_postfix(png, info);
    } else {
        jumped = true;
    }
    png_destroy_read_struct_nid_postfix(&png, &info, nullptr);
    activeJump = nullptr;
    return jumped;
}

void TestLongjmpRecovery() {
    const auto encoded = Encode(2, 2, 8, kColorGray, kInterlaceNone, {{1, 2}, {3, 4}});
    std::vector<std::uint8_t> corrupt = encoded;
    corrupt[1] = 'Q';
    lastError.clear();
    Expect(ReadInfoJumps(corrupt, RecordError), "bad signature jumps back to the guest");
    Expect(!lastError.empty(), "guest error callback saw the signature error");
    const std::vector<std::uint8_t> truncated(encoded.begin(), encoded.begin() + 20);
    lastError.clear();
    Expect(ReadInfoJumps(truncated, RecordError), "png_error from the read callback jumps back to the guest");
    Expect(lastError == "guest stream ended", "png_error message reaches the guest error callback");
    Expect(ReadInfoJumps(corrupt, nullptr), "default error handler jumps back to the guest");
}

void TestStdioStreams() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("anyps5_libpng16_core-" + std::to_string(std::random_device{}()) + ".png");
    const std::vector<std::vector<std::uint8_t>> rows{{9, 8, 7}, {6, 5, 4}};
    std::FILE* file = std::fopen(path.string().c_str(), "w+b");
    Expect(file != nullptr, "temporary file opens");
    if (file == nullptr) {
        return;
    }
    {
        FileStream stream(file);
        png_struct_def* png = png_create_write_struct_nid_postfix(kVersion, nullptr, nullptr, nullptr);
        png_info_def* info = png_create_info_struct_nid_postfix(png);
        png_init_io_nid_postfix(png, &stream);
        Expect(png_get_io_ptr_nid_postfix(png) == &stream, "png_init_io stores the guest stream");
        png_set_IHDR_nid_postfix(png, info, 3, 2, 8, kColorGray, kInterlaceNone, 0, 0);
        png_write_info_nid_postfix(png, info);
        std::vector<std::uint8_t> first = rows[0];
        std::vector<std::uint8_t> second = rows[1];
        std::uint8_t* pointers[] = {first.data(), second.data()};
        png_write_image_nid_postfix(png, pointers);
        png_write_end_nid_postfix(png, nullptr);
        png_destroy_write_struct_nid_postfix(&png, &info);
        std::fflush(file);
        std::rewind(file);
        png = png_create_read_struct_nid_postfix(kVersion, nullptr, nullptr, nullptr);
        info = png_create_info_struct_nid_postfix(png);
        png_init_io_nid_postfix(png, &stream);
        png_read_info_nid_postfix(png, info);
        Expect(png_get_image_width_nid_postfix(png, info) == 3 && png_get_image_height_nid_postfix(png, info) == 2,
               "stdio read header");
        std::vector<std::vector<std::uint8_t>> decoded(2, std::vector<std::uint8_t>(3));
        std::uint8_t* decodedPointers[] = {decoded[0].data(), decoded[1].data()};
        png_read_image_nid_postfix(png, decodedPointers);
        png_read_end_nid_postfix(png, nullptr);
        png_destroy_read_struct_nid_postfix(&png, &info, nullptr);
        Expect(decoded == rows, "stdio round trip pixels");
    }
    std::fclose(file);
    std::error_code error;
    std::filesystem::remove(path, error);
}

struct ProgressiveState {
    std::vector<std::vector<std::uint8_t>> rows;
    int passes = 0;
    int rowCalls = 0;
    bool ended = false;
    std::size_t pauseResult = 1;
};

ProgressiveState* ProgressiveOf(png_struct_def* png) {
    return static_cast<ProgressiveState*>(png_get_progressive_ptr_nid_postfix(png));
}

void APS5_VABI ProgressiveInfo(png_struct_def* png, png_info_def* info) {
    auto* state = ProgressiveOf(png);
    state->passes = png_set_interlace_handling_nid_postfix(png);
    png_read_update_info_nid_postfix(png, info);
    const std::uint32_t width = png_get_image_width_nid_postfix(png, info);
    state->rows.assign(png_get_image_height_nid_postfix(png, info),
                       std::vector<std::uint8_t>(width * png_get_channels_nid_postfix(png, info)));
}

void APS5_VABI ProgressiveRow(png_struct_def* png, std::uint8_t* row, std::uint32_t rowNumber, int) {
    auto* state = ProgressiveOf(png);
    ++state->rowCalls;
    if (row != nullptr) {
        png_progressive_combine_row_nid_postfix(png, state->rows[rowNumber].data(), row);
    }
}

void APS5_VABI ProgressiveEnd(png_struct_def* png, png_info_def*) {
    auto* state = ProgressiveOf(png);
    state->ended = true;
    state->pauseResult = png_process_data_pause_nid_postfix(png, 0);
}

std::vector<std::vector<std::uint8_t>> GradientRows() {
    std::vector<std::vector<std::uint8_t>> rows;
    for (std::uint8_t y = 0; y < 9; ++y) {
        std::vector<std::uint8_t> row;
        for (std::uint8_t x = 0; x < 9; ++x) {
            row.push_back(static_cast<std::uint8_t>(y * 9 + x));
        }
        rows.push_back(row);
    }
    return rows;
}

void TestProgressiveRead() {
    const auto rows = GradientRows();
    auto encoded = Encode(9, 9, 8, kColorGray, kInterlaceAdam7, rows);
    ProgressiveState state;
    png_struct_def* png = png_create_read_struct_nid_postfix(kVersion, nullptr, nullptr, nullptr);
    png_info_def* info = png_create_info_struct_nid_postfix(png);
    png_set_progressive_read_fn_nid_postfix(png, &state, ProgressiveInfo, ProgressiveRow, ProgressiveEnd);
    for (std::size_t offset = 0; offset < encoded.size(); offset += 7) {
        const std::size_t size = std::min<std::size_t>(7, encoded.size() - offset);
        png_process_data_nid_postfix(png, info, encoded.data() + offset, size);
    }
    png_destroy_read_struct_nid_postfix(&png, &info, nullptr);
    Expect(state.passes == 7 && state.rowCalls > 9, "progressive reader visits every Adam7 pass");
    Expect(state.ended && state.pauseResult == 0, "progressive reader reaches the end callback");
    Expect(state.rows == rows, "progressive Adam7 pixels");
}

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

std::vector<std::uint8_t> WithPrivateChunk(std::vector<std::uint8_t> encoded, const std::vector<std::uint8_t>& payload) {
    std::vector<std::uint8_t> chunk(4);
    png_save_uint_32_nid_postfix(chunk.data(), static_cast<std::uint32_t>(payload.size()));
    chunk.insert(chunk.end(), {'p', 'r', 'V', 't'});
    chunk.insert(chunk.end(), payload.begin(), payload.end());
    std::uint8_t crc[4];
    png_save_uint_32_nid_postfix(crc, Crc32(chunk.data() + 4, chunk.size() - 4));
    chunk.insert(chunk.end(), crc, crc + 4);
    encoded.insert(encoded.end() - 12, chunk.begin(), chunk.end());
    return encoded;
}

struct ChunkState {
    std::string name;
    std::vector<std::uint8_t> data;
};

ChunkState chunkState;

int APS5_VABI ReadPrivateChunk(png_struct_def* png, Png::UnknownChunk* chunk) {
    auto* state = static_cast<ChunkState*>(png_get_user_chunk_ptr_nid_postfix(png));
    state->name.assign(reinterpret_cast<const char*>(chunk->name), 4);
    state->data.assign(chunk->data, chunk->data + chunk->size);
    return 1;
}

void TestUserChunk() {
    const auto encoded = WithPrivateChunk(Encode(1, 1, 8, kColorGray, kInterlaceNone, {{42}}), {5, 6, 7});
    chunkState = {};
    const Image image = Decode(
        encoded, [](png_struct_def* png) { png_set_read_user_chunk_fn_nid_postfix(png, &chunkState, ReadPrivateChunk); }, false);
    Expect(image.rows[0] == std::vector<std::uint8_t>{42}, "user chunk image pixels");
    Expect(chunkState.name == "prVt" && chunkState.data == std::vector<std::uint8_t>{5, 6, 7}, "user chunk callback");
}

int transformCalls = 0;

void APS5_VABI InvertRow(png_struct_def*, Png::RowInfo* rowInfo, std::uint8_t* data) {
    ++transformCalls;
    if (rowInfo->rowbytes != rowInfo->width || rowInfo->channels != 1 || rowInfo->bitDepth != 8) {
        std::fputs("unexpected user transform row info\n", stderr);
        std::abort();
    }
    for (std::size_t i = 0; i < rowInfo->rowbytes; ++i) {
        data[i] = static_cast<std::uint8_t>(~data[i]);
    }
}

void TestUserTransforms() {
    const auto encoded = Encode(2, 2, 8, kColorGray, kInterlaceNone, {{0, 1}, {2, 255}});
    transformCalls = 0;
    const Image inverted =
        Decode(encoded, [](png_struct_def* png) { png_set_read_user_transform_fn_nid_postfix(png, InvertRow); }, false);
    Expect(transformCalls == 2, "read user transform runs per row");
    Expect(inverted.rows == std::vector<std::vector<std::uint8_t>>{{255, 254}, {253, 0}}, "read user transform pixels");

    std::vector<std::uint8_t> output;
    png_struct_def* png = png_create_write_struct_nid_postfix(kVersion, nullptr, nullptr, nullptr);
    png_info_def* info = png_create_info_struct_nid_postfix(png);
    png_set_write_fn_nid_postfix(png, &output, WriteData, nullptr);
    png_set_write_user_transform_fn_nid_postfix(png, InvertRow);
    png_set_IHDR_nid_postfix(png, info, 2, 1, 8, kColorGray, kInterlaceNone, 0, 0);
    png_write_info_nid_postfix(png, info);
    std::vector<std::uint8_t> row{10, 20};
    std::uint8_t* pointers[] = {row.data()};
    png_write_image_nid_postfix(png, pointers);
    png_write_end_nid_postfix(png, nullptr);
    png_destroy_write_struct_nid_postfix(&png, &info);
    const Image written = Decode(output, [](png_struct_def*) {}, false);
    Expect(written.rows[0] == std::vector<std::uint8_t>{245, 235}, "write user transform pixels");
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
    TestLongjmpRecovery();
    TestStdioStreams();
    TestProgressiveRead();
    TestUserChunk();
    TestUserTransforms();
    return failures == 0 ? 0 : 1;
}
