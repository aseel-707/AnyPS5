#include "prx/libpng16/include/Core.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <cstddef>
#include <memory>
#include <mutex>
#include <png.h>
#include <unordered_map>

static_assert(sizeof(Png::Color) == sizeof(png_color));
static_assert(offsetof(Png::Color, red) == offsetof(png_color, red));
static_assert(offsetof(Png::Color, green) == offsetof(png_color, green));
static_assert(offsetof(Png::Color, blue) == offsetof(png_color, blue));
static_assert(sizeof(Png::Color16) == sizeof(png_color_16));
static_assert(offsetof(Png::Color16, index) == offsetof(png_color_16, index));
static_assert(offsetof(Png::Color16, red) == offsetof(png_color_16, red));
static_assert(offsetof(Png::Color16, green) == offsetof(png_color_16, green));
static_assert(offsetof(Png::Color16, blue) == offsetof(png_color_16, blue));
static_assert(offsetof(Png::Color16, gray) == offsetof(png_color_16, gray));
static_assert(sizeof(Png::UnknownChunk) == sizeof(png_unknown_chunk));
static_assert(offsetof(Png::UnknownChunk, name) == offsetof(png_unknown_chunk, name));
static_assert(offsetof(Png::UnknownChunk, data) == offsetof(png_unknown_chunk, data));
static_assert(offsetof(Png::UnknownChunk, size) == offsetof(png_unknown_chunk, size));
static_assert(offsetof(Png::UnknownChunk, location) == offsetof(png_unknown_chunk, location));
static_assert(sizeof(Png::RowInfo) == sizeof(png_row_info));
static_assert(offsetof(Png::RowInfo, width) == offsetof(png_row_info, width));
static_assert(offsetof(Png::RowInfo, rowbytes) == offsetof(png_row_info, rowbytes));
static_assert(offsetof(Png::RowInfo, colorType) == offsetof(png_row_info, color_type));
static_assert(offsetof(Png::RowInfo, bitDepth) == offsetof(png_row_info, bit_depth));
static_assert(offsetof(Png::RowInfo, channels) == offsetof(png_row_info, channels));
static_assert(offsetof(Png::RowInfo, pixelDepth) == offsetof(png_row_info, pixel_depth));

namespace {

std::mutex jumpTargetsMutex;
std::unordered_map<const void*, Png::LongjmpFn> jumpTargets;

struct GuestCallbacks {
    void* errorPtr = nullptr;
    Png::ErrorFn error = nullptr;
    Png::ErrorFn warning = nullptr;
    Png::RwFn read = nullptr;
    Png::RwFn write = nullptr;
    Png::FlushFn flush = nullptr;
    Png::ProgressiveInfoFn progressiveInfo = nullptr;
    Png::ProgressiveRowFn progressiveRow = nullptr;
    Png::ProgressiveInfoFn progressiveEnd = nullptr;
    Png::UserChunkFn userChunk = nullptr;
    Png::UserTransformFn readTransform = nullptr;
    Png::UserTransformFn writeTransform = nullptr;
    const void* jumpBuffer = nullptr;

    ~GuestCallbacks() {
        if (jumpBuffer != nullptr) {
            const std::lock_guard lock(jumpTargetsMutex);
            jumpTargets.erase(jumpBuffer);
        }
    }
};

GuestCallbacks* CallbacksOf(png_const_structrp png) {
    return static_cast<GuestCallbacks*>(png_get_error_ptr(png));
}

void PNGCBAPI ErrorThunk(png_structp png, png_const_charp message) {
    const Png::ErrorFn error = CallbacksOf(png)->error;
    error(png, message);
}

void PNGCBAPI WarningThunk(png_structp png, png_const_charp message) {
    const Png::ErrorFn warning = CallbacksOf(png)->warning;
    warning(png, message);
}

FileStream* StreamOf(png_const_structrp png) {
    return static_cast<FileStream*>(png_get_io_ptr(png));
}

void PNGCBAPI ReadThunk(png_structp png, png_bytep data, std::size_t length) {
    const Png::RwFn read = CallbacksOf(png)->read;
    if (read != nullptr) {
        read(png, data, length);
    } else if (fread_nid_postfix(data, 1, length, StreamOf(png)) != length) {
        png_error(png, "Read Error");
    }
}

void PNGCBAPI WriteThunk(png_structp png, png_bytep data, std::size_t length) {
    const Png::RwFn write = CallbacksOf(png)->write;
    if (write != nullptr) {
        write(png, data, length);
    } else if (fwrite_nid_postfix(data, 1, length, StreamOf(png)) != length) {
        png_error(png, "Write Error");
    }
}

void PNGCBAPI FlushThunk(png_structp png) {
    const Png::FlushFn flush = CallbacksOf(png)->flush;
    if (flush != nullptr) {
        flush(png);
    } else {
        fflush_nid_postfix(StreamOf(png));
    }
}

void PNGCAPI LongjmpThunk(jmp_buf buffer, int value) {
    Png::LongjmpFn target = nullptr;
    {
        const std::lock_guard lock(jumpTargetsMutex);
        const auto found = jumpTargets.find(buffer);
        if (found != jumpTargets.end()) {
            target = found->second;
        }
    }
    if (target == nullptr) {
        NotImplemented_nid_no_patch(__func__);
    }
    target(buffer, value);
}

void PNGCBAPI ProgressiveInfoThunk(png_structp png, png_infop info) {
    const Png::ProgressiveInfoFn infoFn = CallbacksOf(png)->progressiveInfo;
    infoFn(png, info);
}

void PNGCBAPI ProgressiveRowThunk(png_structp png, png_bytep row, png_uint_32 rowNumber, int pass) {
    const Png::ProgressiveRowFn rowFn = CallbacksOf(png)->progressiveRow;
    rowFn(png, row, rowNumber, pass);
}

void PNGCBAPI ProgressiveEndThunk(png_structp png, png_infop info) {
    const Png::ProgressiveInfoFn endFn = CallbacksOf(png)->progressiveEnd;
    endFn(png, info);
}

int PNGCBAPI UserChunkThunk(png_structp png, png_unknown_chunkp chunk) {
    const Png::UserChunkFn chunkFn = CallbacksOf(png)->userChunk;
    return chunkFn(png, reinterpret_cast<Png::UnknownChunk*>(chunk));
}

void PNGCBAPI ReadTransformThunk(png_structp png, png_row_infop rowInfo, png_bytep data) {
    const Png::UserTransformFn transformFn = CallbacksOf(png)->readTransform;
    transformFn(png, reinterpret_cast<Png::RowInfo*>(rowInfo), data);
}

void PNGCBAPI WriteTransformThunk(png_structp png, png_row_infop rowInfo, png_bytep data) {
    const Png::UserTransformFn transformFn = CallbacksOf(png)->writeTransform;
    transformFn(png, reinterpret_cast<Png::RowInfo*>(rowInfo), data);
}

template <typename Create, typename InstallStdio>
png_struct_def* CreateStruct(Create create, InstallStdio installStdio, const char* userPngVer, void* errorPtr,
                             Png::ErrorFn errorFn, Png::ErrorFn warnFn) {
    auto callbacks = std::make_unique<GuestCallbacks>();
    callbacks->errorPtr = errorPtr;
    callbacks->error = errorFn;
    callbacks->warning = warnFn;
    png_struct_def* png = create(userPngVer, callbacks.get(), errorFn != nullptr ? ErrorThunk : nullptr,
                                 warnFn != nullptr ? WarningThunk : nullptr);
    if (png != nullptr) {
        callbacks.release();
        installStdio(png);
    }
    return png;
}

std::unique_ptr<GuestCallbacks> TakeCallbacks(png_struct_def** png) {
    if (png == nullptr || *png == nullptr) {
        return nullptr;
    }
    return std::unique_ptr<GuestCallbacks>(CallbacksOf(*png));
}

}

extern "C" {

void APS5_VABI png_save_uint_16_nid_postfix(std::uint8_t* buffer, unsigned int value) {
    png_save_uint_16(buffer, value);
}

void APS5_VABI png_save_uint_32_nid_postfix(std::uint8_t* buffer, std::uint32_t value) {
    png_save_uint_32(buffer, value);
}

png_struct_def* APS5_VABI png_create_read_struct_nid_postfix(const char* userPngVer, void* errorPtr, Png::ErrorFn errorFn,
                                                             Png::ErrorFn warnFn) {
    const auto installStdio = [](png_structp png) { png_set_read_fn(png, nullptr, ReadThunk); };
    return CreateStruct(png_create_read_struct, installStdio, userPngVer, errorPtr, errorFn, warnFn);
}

png_struct_def* APS5_VABI png_create_write_struct_nid_postfix(const char* userPngVer, void* errorPtr, Png::ErrorFn errorFn,
                                                              Png::ErrorFn warnFn) {
    const auto installStdio = [](png_structp png) { png_set_write_fn(png, nullptr, WriteThunk, FlushThunk); };
    return CreateStruct(png_create_write_struct, installStdio, userPngVer, errorPtr, errorFn, warnFn);
}

png_info_def* APS5_VABI png_create_info_struct_nid_postfix(const png_struct_def* png) {
    return png_create_info_struct(png);
}

void APS5_VABI png_destroy_read_struct_nid_postfix(png_struct_def** png, png_info_def** info, png_info_def** endInfo) {
    const auto callbacks = TakeCallbacks(png);
    png_destroy_read_struct(png, info, endInfo);
}

void APS5_VABI png_destroy_write_struct_nid_postfix(png_struct_def** png, png_info_def** info) {
    const auto callbacks = TakeCallbacks(png);
    png_destroy_write_struct(png, info);
}

void* APS5_VABI png_get_error_ptr_nid_postfix(const png_struct_def* png) {
    const GuestCallbacks* callbacks = CallbacksOf(png);
    return callbacks != nullptr ? callbacks->errorPtr : nullptr;
}

void* APS5_VABI png_get_io_ptr_nid_postfix(const png_struct_def* png) {
    return png_get_io_ptr(png);
}

void* APS5_VABI png_get_progressive_ptr_nid_postfix(const png_struct_def* png) {
    return png_get_progressive_ptr(png);
}

void* APS5_VABI png_get_user_chunk_ptr_nid_postfix(const png_struct_def* png) {
    return png_get_user_chunk_ptr(png);
}

void APS5_VABI png_set_IHDR_nid_postfix(const png_struct_def* png, png_info_def* info, std::uint32_t width, std::uint32_t height,
                                        int bitDepth, int colorType, int interlaceMethod, int compressionMethod,
                                        int filterMethod) {
    png_set_IHDR(png, info, width, height, bitDepth, colorType, interlaceMethod, compressionMethod, filterMethod);
}

std::uint32_t APS5_VABI png_get_IHDR_nid_postfix(const png_struct_def* png, const png_info_def* info, std::uint32_t* width,
                                                 std::uint32_t* height, int* bitDepth, int* colorType, int* interlaceMethod,
                                                 int* compressionMethod, int* filterMethod) {
    return png_get_IHDR(png, info, width, height, bitDepth, colorType, interlaceMethod, compressionMethod, filterMethod);
}

std::uint32_t APS5_VABI png_get_image_width_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_image_width(png, info);
}

std::uint32_t APS5_VABI png_get_image_height_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_image_height(png, info);
}

std::uint8_t APS5_VABI png_get_bit_depth_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_bit_depth(png, info);
}

std::uint8_t APS5_VABI png_get_color_type_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_color_type(png, info);
}

std::uint8_t APS5_VABI png_get_interlace_type_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_interlace_type(png, info);
}

std::uint8_t APS5_VABI png_get_channels_nid_postfix(const png_struct_def* png, const png_info_def* info) {
    return png_get_channels(png, info);
}

std::uint32_t APS5_VABI png_get_valid_nid_postfix(const png_struct_def* png, const png_info_def* info, std::uint32_t flag) {
    return png_get_valid(png, info, flag);
}

void APS5_VABI png_set_gAMA_nid_postfix(const png_struct_def* png, png_info_def* info, double fileGamma) {
    png_set_gAMA(png, info, fileGamma);
}

std::uint32_t APS5_VABI png_get_gAMA_nid_postfix(const png_struct_def* png, const png_info_def* info, double* fileGamma) {
    return png_get_gAMA(png, info, fileGamma);
}

void APS5_VABI png_set_bKGD_nid_postfix(const png_struct_def* png, png_info_def* info, const Png::Color16* background) {
    png_set_bKGD(png, info, reinterpret_cast<png_const_color_16p>(background));
}

std::uint32_t APS5_VABI png_get_PLTE_nid_postfix(const png_struct_def* png, png_info_def* info, Png::Color** palette,
                                                 int* numPalette) {
    return png_get_PLTE(png, info, reinterpret_cast<png_colorp*>(palette), numPalette);
}

std::uint32_t APS5_VABI png_get_tRNS_nid_postfix(const png_struct_def* png, png_info_def* info, std::uint8_t** transAlpha,
                                                 int* numTrans, Png::Color16** transColor) {
    return png_get_tRNS(png, info, transAlpha, numTrans, reinterpret_cast<png_color_16p*>(transColor));
}

std::uint32_t APS5_VABI png_get_iCCP_nid_postfix(const png_struct_def* png, png_info_def* info, char** name, int* compressionType,
                                                 std::uint8_t** profile, std::uint32_t* profileLength) {
    return png_get_iCCP(png, info, name, compressionType, profile, profileLength);
}

void APS5_VABI png_set_expand_nid_postfix(png_struct_def* png) {
    png_set_expand(png);
}

void APS5_VABI png_set_expand_gray_1_2_4_to_8_nid_postfix(png_struct_def* png) {
    png_set_expand_gray_1_2_4_to_8(png);
}

void APS5_VABI png_set_palette_to_rgb_nid_postfix(png_struct_def* png) {
    png_set_palette_to_rgb(png);
}

void APS5_VABI png_set_tRNS_to_alpha_nid_postfix(png_struct_def* png) {
    png_set_tRNS_to_alpha(png);
}

void APS5_VABI png_set_gray_to_rgb_nid_postfix(png_struct_def* png) {
    png_set_gray_to_rgb(png);
}

void APS5_VABI png_set_strip_16_nid_postfix(png_struct_def* png) {
    png_set_strip_16(png);
}

void APS5_VABI png_set_swap_nid_postfix(png_struct_def* png) {
    png_set_swap(png);
}

void APS5_VABI png_set_packing_nid_postfix(png_struct_def* png) {
    png_set_packing(png);
}

void APS5_VABI png_set_packswap_nid_postfix(png_struct_def* png) {
    png_set_packswap(png);
}

void APS5_VABI png_set_filler_nid_postfix(png_struct_def* png, std::uint32_t filler, int flags) {
    png_set_filler(png, filler, flags);
}

void APS5_VABI png_set_gamma_nid_postfix(png_struct_def* png, double screenGamma, double overrideFileGamma) {
    png_set_gamma(png, screenGamma, overrideFileGamma);
}

int APS5_VABI png_set_interlace_handling_nid_postfix(png_struct_def* png) {
    return png_set_interlace_handling(png);
}

void APS5_VABI png_set_crc_action_nid_postfix(png_struct_def* png, int critAction, int ancilAction) {
    png_set_crc_action(png, critAction, ancilAction);
}

void APS5_VABI png_set_chunk_malloc_max_nid_postfix(png_struct_def* png, std::size_t userChunkMallocMax) {
    png_set_chunk_malloc_max(png, userChunkMallocMax);
}

void APS5_VABI png_set_keep_unknown_chunks_nid_postfix(png_struct_def* png, int keep, const std::uint8_t* chunkList, int numChunks) {
    png_set_keep_unknown_chunks(png, keep, chunkList, numChunks);
}

void APS5_VABI png_set_filter_nid_postfix(png_struct_def* png, int method, int filters) {
    png_set_filter(png, method, filters);
}

void APS5_VABI png_set_read_fn_nid_postfix(png_struct_def* png, void* ioPtr, Png::RwFn readDataFn) {
    if (png == nullptr) {
        return;
    }
    CallbacksOf(png)->read = readDataFn;
    png_set_read_fn(png, ioPtr, ReadThunk);
}

void APS5_VABI png_set_write_fn_nid_postfix(png_struct_def* png, void* ioPtr, Png::RwFn writeDataFn, Png::FlushFn outputFlushFn) {
    if (png == nullptr) {
        return;
    }
    GuestCallbacks* callbacks = CallbacksOf(png);
    callbacks->write = writeDataFn;
    callbacks->flush = outputFlushFn;
    png_set_write_fn(png, ioPtr, WriteThunk, FlushThunk);
}

void APS5_VABI png_read_info_nid_postfix(png_struct_def* png, png_info_def* info) {
    png_read_info(png, info);
}

void APS5_VABI png_read_update_info_nid_postfix(png_struct_def* png, png_info_def* info) {
    png_read_update_info(png, info);
}

void APS5_VABI png_read_image_nid_postfix(png_struct_def* png, std::uint8_t** image) {
    png_read_image(png, image);
}

void APS5_VABI png_read_row_nid_postfix(png_struct_def* png, std::uint8_t* row, std::uint8_t* displayRow) {
    png_read_row(png, row, displayRow);
}

void APS5_VABI png_read_end_nid_postfix(png_struct_def* png, png_info_def* info) {
    png_read_end(png, info);
}

void APS5_VABI png_write_info_nid_postfix(png_struct_def* png, const png_info_def* info) {
    png_write_info(png, info);
}

void APS5_VABI png_write_image_nid_postfix(png_struct_def* png, std::uint8_t** image) {
    png_write_image(png, image);
}

void APS5_VABI png_write_end_nid_postfix(png_struct_def* png, png_info_def* info) {
    png_write_end(png, info);
}

void APS5_VABI png_error_nid_postfix(const png_struct_def* png, const char* message) {
    png_error(png, message);
}

void* APS5_VABI png_set_longjmp_fn_nid_postfix(png_struct_def* png, Png::LongjmpFn longjmpFn, std::size_t jmpBufSize) {
    if (png == nullptr) {
        return nullptr;
    }
    jmp_buf* buffer = png_set_longjmp_fn(png, longjmpFn != nullptr ? LongjmpThunk : nullptr, jmpBufSize);
    if (buffer != nullptr) {
        GuestCallbacks* callbacks = CallbacksOf(png);
        const std::lock_guard lock(jumpTargetsMutex);
        if (callbacks->jumpBuffer != nullptr && callbacks->jumpBuffer != buffer) {
            jumpTargets.erase(callbacks->jumpBuffer);
        }
        callbacks->jumpBuffer = buffer;
        jumpTargets.insert_or_assign(buffer, longjmpFn);
    }
    return buffer;
}

void APS5_VABI png_init_io_nid_postfix(png_struct_def* png, FileStream* stream) {
    png_init_io(png, reinterpret_cast<png_FILE_p>(stream));
}

void APS5_VABI png_set_progressive_read_fn_nid_postfix(png_struct_def* png, void* progressivePtr, Png::ProgressiveInfoFn infoFn,
                                                       Png::ProgressiveRowFn rowFn, Png::ProgressiveInfoFn endFn) {
    if (png == nullptr) {
        return;
    }
    GuestCallbacks* callbacks = CallbacksOf(png);
    callbacks->progressiveInfo = infoFn;
    callbacks->progressiveRow = rowFn;
    callbacks->progressiveEnd = endFn;
    png_set_progressive_read_fn(png, progressivePtr, infoFn != nullptr ? ProgressiveInfoThunk : nullptr,
                                rowFn != nullptr ? ProgressiveRowThunk : nullptr, endFn != nullptr ? ProgressiveEndThunk : nullptr);
}

void APS5_VABI png_process_data_nid_postfix(png_struct_def* png, png_info_def* info, std::uint8_t* buffer, std::size_t size) {
    png_process_data(png, info, buffer, size);
}

std::size_t APS5_VABI png_process_data_pause_nid_postfix(png_struct_def* png, int save) {
    return png_process_data_pause(png, save);
}

void APS5_VABI png_progressive_combine_row_nid_postfix(const png_struct_def* png, std::uint8_t* oldRow, const std::uint8_t* newRow) {
    png_progressive_combine_row(png, oldRow, newRow);
}

void APS5_VABI png_set_read_user_chunk_fn_nid_postfix(png_struct_def* png, void* userChunkPtr, Png::UserChunkFn readUserChunkFn) {
    if (png == nullptr) {
        return;
    }
    CallbacksOf(png)->userChunk = readUserChunkFn;
    png_set_read_user_chunk_fn(png, userChunkPtr, readUserChunkFn != nullptr ? UserChunkThunk : nullptr);
}

void APS5_VABI png_set_read_user_transform_fn_nid_postfix(png_struct_def* png, Png::UserTransformFn transformFn) {
    if (png == nullptr) {
        return;
    }
    CallbacksOf(png)->readTransform = transformFn;
    png_set_read_user_transform_fn(png, transformFn != nullptr ? ReadTransformThunk : nullptr);
}

void APS5_VABI png_set_write_user_transform_fn_nid_postfix(png_struct_def* png, Png::UserTransformFn transformFn) {
    if (png == nullptr) {
        return;
    }
    CallbacksOf(png)->writeTransform = transformFn;
    png_set_write_user_transform_fn(png, transformFn != nullptr ? WriteTransformThunk : nullptr);
}

}