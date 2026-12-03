#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

struct png_struct_def;
struct png_info_def;
class FileStream;

namespace Png {
using ErrorFn = void (APS5_VABI*)(png_struct_def*, const char*);
using RwFn = void (APS5_VABI*)(png_struct_def*, std::uint8_t*, std::size_t);
using FlushFn = void (APS5_VABI*)(png_struct_def*);
using LongjmpFn = void (APS5_VABI*)(void*, int);
using ProgressiveInfoFn = void (APS5_VABI*)(png_struct_def*, png_info_def*);
using ProgressiveRowFn = void (APS5_VABI*)(png_struct_def*, std::uint8_t*, std::uint32_t, int);

struct UnknownChunk {
    std::uint8_t name[5];
    std::uint8_t* data;
    std::size_t size;
    std::uint8_t location;
};

struct RowInfo {
    std::uint32_t width;
    std::size_t rowbytes;
    std::uint8_t colorType;
    std::uint8_t bitDepth;
    std::uint8_t channels;
    std::uint8_t pixelDepth;
};

using UserChunkFn = int (APS5_VABI*)(png_struct_def*, UnknownChunk*);
using UserTransformFn = void (APS5_VABI*)(png_struct_def*, RowInfo*, std::uint8_t*);

struct Color {
    std::uint8_t red;
    std::uint8_t green;
    std::uint8_t blue;
};

struct Color16 {
    std::uint8_t index;
    std::uint16_t red;
    std::uint16_t green;
    std::uint16_t blue;
    std::uint16_t gray;
};
} // namespace Png

extern "C" {

void APS5_VABI png_save_uint_16_nid_postfix(std::uint8_t* buffer, unsigned int value);
void APS5_VABI png_save_uint_32_nid_postfix(std::uint8_t* buffer, std::uint32_t value);

png_struct_def* APS5_VABI png_create_read_struct_nid_postfix(const char* userPngVer, void* errorPtr, Png::ErrorFn errorFn,
                                                             Png::ErrorFn warnFn);
png_struct_def* APS5_VABI png_create_write_struct_nid_postfix(const char* userPngVer, void* errorPtr, Png::ErrorFn errorFn,
                                                              Png::ErrorFn warnFn);
png_info_def* APS5_VABI png_create_info_struct_nid_postfix(const png_struct_def* png);
void APS5_VABI png_destroy_read_struct_nid_postfix(png_struct_def** png, png_info_def** info, png_info_def** endInfo);
void APS5_VABI png_destroy_write_struct_nid_postfix(png_struct_def** png, png_info_def** info);

void* APS5_VABI png_get_error_ptr_nid_postfix(const png_struct_def* png);
void* APS5_VABI png_get_io_ptr_nid_postfix(const png_struct_def* png);
void* APS5_VABI png_get_progressive_ptr_nid_postfix(const png_struct_def* png);
void* APS5_VABI png_get_user_chunk_ptr_nid_postfix(const png_struct_def* png);

void APS5_VABI png_set_IHDR_nid_postfix(const png_struct_def* png, png_info_def* info, std::uint32_t width, std::uint32_t height,
                                        int bitDepth, int colorType, int interlaceMethod, int compressionMethod,
                                        int filterMethod);
std::uint32_t APS5_VABI png_get_IHDR_nid_postfix(const png_struct_def* png, const png_info_def* info, std::uint32_t* width,
                                                 std::uint32_t* height, int* bitDepth, int* colorType, int* interlaceMethod,
                                                 int* compressionMethod, int* filterMethod);
std::uint32_t APS5_VABI png_get_image_width_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint32_t APS5_VABI png_get_image_height_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint8_t APS5_VABI png_get_bit_depth_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint8_t APS5_VABI png_get_color_type_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint8_t APS5_VABI png_get_interlace_type_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint8_t APS5_VABI png_get_channels_nid_postfix(const png_struct_def* png, const png_info_def* info);
std::uint32_t APS5_VABI png_get_valid_nid_postfix(const png_struct_def* png, const png_info_def* info, std::uint32_t flag);

void APS5_VABI png_set_gAMA_nid_postfix(const png_struct_def* png, png_info_def* info, double fileGamma);
std::uint32_t APS5_VABI png_get_gAMA_nid_postfix(const png_struct_def* png, const png_info_def* info, double* fileGamma);
void APS5_VABI png_set_bKGD_nid_postfix(const png_struct_def* png, png_info_def* info, const Png::Color16* background);
std::uint32_t APS5_VABI png_get_PLTE_nid_postfix(const png_struct_def* png, png_info_def* info, Png::Color** palette,
                                                 int* numPalette);
std::uint32_t APS5_VABI png_get_tRNS_nid_postfix(const png_struct_def* png, png_info_def* info, std::uint8_t** transAlpha,
                                                 int* numTrans, Png::Color16** transColor);
std::uint32_t APS5_VABI png_get_iCCP_nid_postfix(const png_struct_def* png, png_info_def* info, char** name, int* compressionType,
                                                 std::uint8_t** profile, std::uint32_t* profileLength);

void APS5_VABI png_set_expand_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_expand_gray_1_2_4_to_8_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_palette_to_rgb_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_tRNS_to_alpha_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_gray_to_rgb_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_strip_16_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_swap_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_packing_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_packswap_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_filler_nid_postfix(png_struct_def* png, std::uint32_t filler, int flags);
void APS5_VABI png_set_gamma_nid_postfix(png_struct_def* png, double screenGamma, double overrideFileGamma);
int APS5_VABI png_set_interlace_handling_nid_postfix(png_struct_def* png);
void APS5_VABI png_set_crc_action_nid_postfix(png_struct_def* png, int critAction, int ancilAction);
void APS5_VABI png_set_chunk_malloc_max_nid_postfix(png_struct_def* png, std::size_t userChunkMallocMax);
void APS5_VABI png_set_keep_unknown_chunks_nid_postfix(png_struct_def* png, int keep, const std::uint8_t* chunkList, int numChunks);
void APS5_VABI png_set_filter_nid_postfix(png_struct_def* png, int method, int filters);

void APS5_VABI png_set_read_fn_nid_postfix(png_struct_def* png, void* ioPtr, Png::RwFn readDataFn);
void APS5_VABI png_set_write_fn_nid_postfix(png_struct_def* png, void* ioPtr, Png::RwFn writeDataFn, Png::FlushFn outputFlushFn);
void APS5_VABI png_read_info_nid_postfix(png_struct_def* png, png_info_def* info);
void APS5_VABI png_read_update_info_nid_postfix(png_struct_def* png, png_info_def* info);
void APS5_VABI png_read_image_nid_postfix(png_struct_def* png, std::uint8_t** image);
void APS5_VABI png_read_row_nid_postfix(png_struct_def* png, std::uint8_t* row, std::uint8_t* displayRow);
void APS5_VABI png_read_end_nid_postfix(png_struct_def* png, png_info_def* info);
void APS5_VABI png_write_info_nid_postfix(png_struct_def* png, const png_info_def* info);
void APS5_VABI png_write_image_nid_postfix(png_struct_def* png, std::uint8_t** image);
void APS5_VABI png_write_end_nid_postfix(png_struct_def* png, png_info_def* info);

[[noreturn]] void APS5_VABI png_error_nid_postfix(const png_struct_def* png, const char* message);
void* APS5_VABI png_set_longjmp_fn_nid_postfix(png_struct_def* png, Png::LongjmpFn longjmpFn, std::size_t jmpBufSize);
void APS5_VABI png_init_io_nid_postfix(png_struct_def* png, FileStream* stream);
void APS5_VABI png_set_progressive_read_fn_nid_postfix(png_struct_def* png, void* progressivePtr, Png::ProgressiveInfoFn infoFn,
                                                       Png::ProgressiveRowFn rowFn, Png::ProgressiveInfoFn endFn);
void APS5_VABI png_process_data_nid_postfix(png_struct_def* png, png_info_def* info, std::uint8_t* buffer, std::size_t size);
std::size_t APS5_VABI png_process_data_pause_nid_postfix(png_struct_def* png, int save);
void APS5_VABI png_progressive_combine_row_nid_postfix(const png_struct_def* png, std::uint8_t* oldRow, const std::uint8_t* newRow);
void APS5_VABI png_set_read_user_chunk_fn_nid_postfix(png_struct_def* png, void* userChunkPtr, Png::UserChunkFn readUserChunkFn);
void APS5_VABI png_set_read_user_transform_fn_nid_postfix(png_struct_def* png, Png::UserTransformFn transformFn);
void APS5_VABI png_set_write_user_transform_fn_nid_postfix(png_struct_def* png, Png::UserTransformFn transformFn);

}
