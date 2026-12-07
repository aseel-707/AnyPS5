#include "prx/libScePngParser/include/InventoryExports.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libSceSysmodule/include/Api.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "png parser export test failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

struct GuestString {
    union {
        char inline_[16];
        const char* data;
    };
    std::uint64_t size;
    std::uint64_t capacity;
};
static_assert(sizeof(GuestString) == 0x20);

struct Thumbnail {
    std::uint32_t type;
    std::uint32_t reserved04;
    std::uint64_t mappingSize;
    std::uint64_t size;
    void* data;
    std::uint32_t format;
    std::uint32_t reserved24;
    std::uint64_t width;
    std::uint64_t height;
};
static_assert(sizeof(Thumbnail) == 0x38);

GuestString MakeGuestString(const std::string& text) {
    GuestString out{};
    out.size = text.size();
    if (text.size() <= 15) {
        text.copy(out.inline_, text.size());
        out.capacity = 15;
    } else {
        out.data = text.c_str();
        out.capacity = text.size();
    }
    return out;
}

std::uint32_t Crc(const std::string& bytes) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const char byte : bytes) {
        crc ^= static_cast<std::uint8_t>(byte);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

std::string BigEndian(std::uint32_t value) {
    std::string bytes(4, '\0');
    for (int i = 0; i < 4; ++i)
        bytes[i] = static_cast<char>(value >> (24 - 8 * i));
    return bytes;
}

std::string LittleEndian16(std::uint16_t value) {
    std::string bytes(2, '\0');
    bytes[0] = static_cast<char>(value & 0xffu);
    bytes[1] = static_cast<char>((value >> 8) & 0xffu);
    return bytes;
}

std::string LittleEndian32(std::uint32_t value) {
    std::string bytes(4, '\0');
    for (int i = 0; i < 4; ++i)
        bytes[i] = static_cast<char>((value >> (8 * i)) & 0xffu);
    return bytes;
}

std::string Chunk(const std::string& type, const std::string& data) {
    return BigEndian(static_cast<std::uint32_t>(data.size())) + type + data + BigEndian(Crc(type + data));
}

std::string MinimalJpeg(std::uint16_t width, std::uint16_t height) {
    std::string jpeg;
    jpeg += std::string("\xff\xd8", 2);
    jpeg += std::string("\xff\xc0", 2);
    jpeg += std::string("\x00\x0b", 2);
    jpeg += static_cast<char>(8);
    jpeg += static_cast<char>((height >> 8) & 0xffu);
    jpeg += static_cast<char>(height & 0xffu);
    jpeg += static_cast<char>((width >> 8) & 0xffu);
    jpeg += static_cast<char>(width & 0xffu);
    jpeg += static_cast<char>(1);
    jpeg += std::string("\x01\x11\x00", 3);
    jpeg += std::string("\xff\xd9", 2);
    return jpeg;
}

std::string ExifWithJpegThumbnail(const std::string& jpeg) {
    const std::uint32_t ifd0Offset = 8;
    const std::uint32_t ifd1Offset = 14;
    const std::uint32_t jpegOffset = ifd1Offset + 2 + 24 + 4;
    std::string tiff;
    tiff += "II";
    tiff += LittleEndian16(42);
    tiff += LittleEndian32(ifd0Offset);
    tiff += LittleEndian16(0);
    tiff += LittleEndian32(ifd1Offset);
    tiff += LittleEndian16(2);
    tiff += LittleEndian16(0x0201);
    tiff += LittleEndian16(4);
    tiff += LittleEndian32(1);
    tiff += LittleEndian32(jpegOffset);
    tiff += LittleEndian16(0x0202);
    tiff += LittleEndian16(4);
    tiff += LittleEndian32(1);
    tiff += LittleEndian32(static_cast<std::uint32_t>(jpeg.size()));
    tiff += LittleEndian32(0);
    tiff += jpeg;
    return tiff;
}

std::string ValidPng(const std::string& exifPayload = {}) {
    std::string header = BigEndian(1u) + BigEndian(1u);
    header += static_cast<char>(8);
    header += static_cast<char>(2);
    header += std::string(3, '\0');
    std::string file("\x89PNG\r\n\x1a\n", 8);
    file += Chunk("IHDR", header);
    if (!exifPayload.empty()) {
        file += Chunk("eXIf", exifPayload);
    }
    file += Chunk("IDAT", std::string("\x78\x9c\x63\x60\x60\x60\x00\x00\x00\x04\x00\x01", 12));
    file += Chunk("IEND", "");
    return file;
}

std::string Write(const std::string& path, const std::string& bytes) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path().empty() ? std::filesystem::path(".") : std::filesystem::path(path).parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Require(file.good());
    return path;
}

void TestInitialize() {
    const int result = _ZN23sceMetadataReaderWriter9pngParser19pngParserInitializeEv();
    Require(result == 0);
}

void TestMultipleInitializeCalls() {
    for (int i = 0; i < 5; ++i) {
        const int result = _ZN23sceMetadataReaderWriter9pngParser19pngParserInitializeEv();
        Require(result == 0);
    }
}

void TestExtractThumbnailNullPath() {
    Thumbnail thumb{};
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(nullptr, &thumb);
    Require(result == static_cast<int>(0x809D4019u));
}

void TestExtractThumbnailNullThumbnail() {
    const std::string testDir = "png_parser_export_tests";
    std::filesystem::create_directories(testDir);
    const std::string pngPath = Write(testDir + "/test.png", ValidPng());
    const GuestString pathStr = MakeGuestString(pngPath);
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(&pathStr, nullptr);
    Require(result == static_cast<int>(0x809D4019u));
    std::filesystem::remove_all(testDir);
}

void TestExtractThumbnailNoExif() {
    const std::string testDir = "png_parser_export_tests";
    std::filesystem::create_directories(testDir);
    const std::string pngPath = Write(testDir + "/no_exif.png", ValidPng());
    const GuestString pathStr = MakeGuestString(pngPath);
    Thumbnail thumb{};
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(&pathStr, &thumb);
    Require(result == static_cast<int>(0x809D4038u));
    Require(thumb.data == nullptr);
    std::filesystem::remove_all(testDir);
}

void TestExtractThumbnailWithExif() {
    const std::string testDir = "png_parser_export_tests";
    std::filesystem::create_directories(testDir);
    const std::string jpeg = MinimalJpeg(16, 12);
    const std::string pngPath = Write(testDir + "/with_exif.png", ValidPng(ExifWithJpegThumbnail(jpeg)));
    const GuestString pathStr = MakeGuestString(pngPath);
    Thumbnail thumb{};
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(&pathStr, &thumb);
    Require(result == 0);
    Require(thumb.type == 1);
    Require(thumb.format == 0x20001u);
    Require(thumb.width == 16);
    Require(thumb.height == 12);
    Require(thumb.size == jpeg.size());
    Require(thumb.mappingSize >= jpeg.size());
    Require(thumb.data != nullptr);
    Require(std::memcmp(thumb.data, jpeg.data(), jpeg.size()) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uintptr_t>(thumb.data), thumb.mappingSize) == 0);
    std::filesystem::remove_all(testDir);
}

void TestExtractThumbnailInvalidPng() {
    const std::string testDir = "png_parser_export_tests";
    std::filesystem::create_directories(testDir);
    const std::string pngPath = Write(testDir + "/invalid.png", "not a png at all, definitely longer than ihdr end bytes");
    const GuestString pathStr = MakeGuestString(pngPath);
    Thumbnail thumb{};
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(&pathStr, &thumb);
    Require(result == static_cast<int>(0x809D4019u));
    std::filesystem::remove_all(testDir);
}

void TestExtractThumbnailMissingFile() {
    const std::string testDir = "png_parser_export_tests";
    std::filesystem::create_directories(testDir);
    const std::string missingPath = testDir + "/missing.png";
    const GuestString pathStr = MakeGuestString(missingPath);
    Thumbnail thumb{};
    const int result = _ZN23sceMetadataReaderWriter9pngParser25pngParserExtractThumbnailERKSsRNS_9ThumbnailE(&pathStr, &thumb);
    Require(result == static_cast<int>(0x809D401Eu));
    std::filesystem::remove_all(testDir);
}

}

int main() {
    TestInitialize();
    TestMultipleInitializeCalls();
    TestExtractThumbnailNullPath();
    TestExtractThumbnailNullThumbnail();
    TestExtractThumbnailNoExif();
    TestExtractThumbnailWithExif();
    TestExtractThumbnailInvalidPng();
    TestExtractThumbnailMissingFile();
    std::puts("png parser export tests passed");
    return 0;
}
