#include "prx/libc/include/Api.hpp"
#include "prx/libSceJxr/libSceJxr.hpp"
#include "prx/libSceJxr/Factory.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

extern "C" {
std::size_t JxrWmpRoundtripReferenceParameterSize();
void JxrWmpRoundtripReferenceParameters(void* value, std::int32_t spatial, std::uint8_t alphaMode, std::uint8_t quality);
}

namespace {

constexpr std::int64_t OutOfMemory = -101;
constexpr std::int64_t UnsupportedFormat = -106;
constexpr std::int64_t FileError = -102;

std::atomic<unsigned> g_directoryCounter{0};

unsigned long CurrentProcessId() {
#ifdef _WIN32
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

struct ScopedTestDirectory {
    std::filesystem::path hostPath;
    std::string guestRelative;

    explicit ScopedTestDirectory(const char* prefix) {
        const auto name = std::string(prefix) + "-" + std::to_string(CurrentProcessId()) + "-" +
                          std::to_string(g_directoryCounter++) + "-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        hostPath = std::filesystem::current_path() / name;
        guestRelative = name;
        std::error_code error;
        std::filesystem::remove_all(hostPath, error);
        if (!std::filesystem::create_directory(hostPath, error) || error) {
            std::fprintf(stderr, "JXR factory: create temporary directory failed\n");
            std::abort();
        }
    }

    ~ScopedTestDirectory() {
        std::error_code error;
        std::filesystem::remove_all(hostPath, error);
    }

    ScopedTestDirectory(const ScopedTestDirectory&) = delete;
    ScopedTestDirectory& operator=(const ScopedTestDirectory&) = delete;

    std::string Child(const char* name) const {
        return guestRelative + "/" + name;
    }
};

struct ScopedTestTree {
    std::filesystem::path originalCwd;
    std::filesystem::path basePath;
    std::filesystem::path guestRoot;
    std::filesystem::path outsideDir;

    explicit ScopedTestTree(const char* prefix) {
        std::error_code error;
        originalCwd = std::filesystem::current_path(error);
        if (error) {
            std::fprintf(stderr, "JXR factory: query current directory failed\n");
            std::abort();
        }
        auto tempBase = std::filesystem::temp_directory_path(error);
        if (error || tempBase.empty()) tempBase = originalCwd;
        const auto name = std::string(prefix) + "-" + std::to_string(CurrentProcessId()) + "-" +
                          std::to_string(g_directoryCounter++) + "-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        basePath = tempBase / name;
        guestRoot = basePath / "guest-root";
        outsideDir = basePath / "outside";
        error.clear();
        std::filesystem::remove_all(basePath, error);
        error.clear();
        if (!std::filesystem::create_directories(guestRoot, error) || error) {
            std::fprintf(stderr, "JXR factory: create guest root directory failed\n");
            std::abort();
        }
        error.clear();
        if (!std::filesystem::create_directories(outsideDir, error) || error) {
            std::fprintf(stderr, "JXR factory: create outside directory failed\n");
            std::abort();
        }
        error.clear();
        std::filesystem::current_path(guestRoot, error);
        if (error) {
            std::fprintf(stderr, "JXR factory: switch to guest root directory failed\n");
            std::abort();
        }
    }

    ~ScopedTestTree() {
        std::error_code error;
        if (!originalCwd.empty()) std::filesystem::current_path(originalCwd, error);
        error.clear();
        std::filesystem::remove_all(basePath, error);
    }

    ScopedTestTree(const ScopedTestTree&) = delete;
    ScopedTestTree& operator=(const ScopedTestTree&) = delete;
};

bool failAllocation = false;
int failAfterCallocs = -1;
int liveBlocks = 0;

void Require(bool value, const char* message) {
    if (value) return;
    std::fprintf(stderr, "JXR factory: %s\n", message);
    std::abort();
}

template<typename TFunction>
TFunction Exported(TFunction linked, const char* name) {
#ifdef _WIN32
    void* symbol = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("libSceJxr.prx"), name));
    Require(symbol != nullptr, "resolve exported libSceJxr symbol");
    (void)linked;
    return reinterpret_cast<TFunction>(symbol);
#else
    (void)name;
    return linked;
#endif
}

template<typename TAction>
void RequireInvalidArgument(TAction action, const char* message) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    Require(false, message);
}

template<typename TFunction>
TFunction Exported(const char* name, TFunction linked) {
#ifdef _WIN32
    (void)linked;
    const HMODULE module = GetModuleHandleA("libSceJxr.prx");
    Require(module != nullptr, "libSceJxr.prx module not loaded");
    const auto resolved = reinterpret_cast<TFunction>(reinterpret_cast<void*>(GetProcAddress(module, name)));
    Require(resolved != nullptr, name);
    return resolved;
#else
    (void)name;
    return linked;
#endif
}

void* APS5_VABI Allocate(std::size_t size) {
    ++liveBlocks;
    return std::malloc(size);
}
void APS5_VABI Free(void* pointer) {
    if (pointer) --liveBlocks;
    std::free(pointer);
}
void* APS5_VABI Calloc(std::size_t count, std::size_t size) {
    if (failAllocation) return nullptr;
    if (failAfterCallocs == 0) return nullptr;
    if (failAfterCallocs > 0) --failAfterCallocs;
    ++liveBlocks;
    return std::calloc(count, size);
}
void* APS5_VABI Reallocate(void* pointer, std::size_t size) { return std::realloc(pointer, size); }
void* APS5_VABI Align(std::size_t, std::size_t size) { return std::malloc(size); }
void* APS5_VABI Realign(void* pointer, std::size_t size, std::size_t) { return std::realloc(pointer, size); }
int APS5_VABI PosixAlign(void** pointer, std::size_t, std::size_t size) {
    *pointer = std::malloc(size);
    return *pointer ? 0 : 12;
}

void InitializeHeap() {
    alignas(16) static std::array<std::byte, 0x40> process{};
    alignas(16) static std::array<std::byte, 0x38> libc{};
    alignas(16) static std::array<std::byte, 0x78> replacement{};
    const auto write = [](auto& data, std::size_t offset, auto value) {
        std::memcpy(data.data() + offset, &value, sizeof(value));
    };
    write(process, 0, std::uint64_t{0x40});
    write(process, 8, std::uint32_t{0x4942524f});
    write(process, 0x38, libc.data());
    write(libc, 0, std::uint64_t{0x38});
    write(libc, 0x30, replacement.data());
    write(replacement, 0, std::uint64_t{0x78});
    write(replacement, 8, std::uint64_t{2});
    write(replacement, 0x20, reinterpret_cast<void*>(&Allocate));
    write(replacement, 0x28, reinterpret_cast<void*>(&Free));
    write(replacement, 0x30, reinterpret_cast<void*>(&Calloc));
    write(replacement, 0x38, reinterpret_cast<void*>(&Reallocate));
    write(replacement, 0x40, reinterpret_cast<void*>(&Align));
    write(replacement, 0x48, reinterpret_cast<void*>(&Realign));
    write(replacement, 0x50, reinterpret_cast<void*>(&PosixAlign));
    ApplicationHeapInitialize_nid_no_patch(process.data());
}

template<typename TStruct>
bool IsZero(const TStruct* value) {
    std::array<std::byte, sizeof(TStruct)> zero{};
    return std::memcmp(value, zero.data(), sizeof(TStruct)) == 0;
}

void Factory() {
    void* raw = reinterpret_cast<void*>(1);
    Require(PKCreateFactory_nid_postfix(&raw, 0x0101) == 0 && raw, "factory creation fails");
    auto* factory = static_cast<Jxr::Factory*>(raw);
    Require(factory->createStream != nullptr, "CreateStream slot");
    Require(factory->createStreamFromMemory != nullptr, "memory stream slot");
    Require(factory->createStreamFromFilename != nullptr, "file stream slot");
    Require(factory->release != nullptr, "Release slot");

    void* stream = nullptr;
    Require(factory->createStream(reinterpret_cast<Jxr::PlainStream**>(&stream)) == 0 && stream, "stream creation fails");
    Require(IsZero(static_cast<Jxr::PlainStream*>(stream)), "stream is not zeroed");
    Require(PKFree_nid_postfix(&stream) == 0 && !stream, "stream release fails");

    Require(factory->release(&factory) == 0 && !factory, "factory release fails");

    const int blocksBeforeDirectRelease = liveBlocks;
    void* directFactory = nullptr;
    Require(PKCreateFactory_nid_postfix(&directFactory, 0x0101) == 0 && directFactory, "direct factory creation fails");
    Require(liveBlocks == blocksBeforeDirectRelease + 1, "direct factory is not one guest block");
    Require(reinterpret_cast<void*>(static_cast<Jxr::Factory*>(directFactory)->release) ==
                reinterpret_cast<void*>(Exported("PKCreateFactory_Release_nid_postfix",
                                                 &PKCreateFactory_Release_nid_postfix)),
            "factory release slot mismatch");
    Require(PKCreateFactory_Release_nid_postfix(&directFactory) == 0 && !directFactory, "direct factory release fails");
    Require(liveBlocks == blocksBeforeDirectRelease, "direct factory release leaks");
    Require(PKCreateFactory_Release_nid_postfix(&directFactory) == 0 && !directFactory, "repeat factory release fails");
    Require(liveBlocks == blocksBeforeDirectRelease, "repeat factory release alters block count");
    Require(PKCreateFactory_Release_nid_postfix(nullptr) == 0, "null PKCreateFactory_Release failed");
    errno = 71;
    RequireInvalidArgument([] { PKCreateFactory_Release_nid_postfix(reinterpret_cast<void**>(0x10)); },
                           "unmapped PKCreateFactory_Release pointer is accepted");
    Require(errno == 71, "PKCreateFactory_Release unmapped pointer changed errno");

    Require(PKFree_nid_postfix(nullptr) == 0, "null PKFree failed");
    errno = 71;
    RequireInvalidArgument([] { PKFree_nid_postfix(reinterpret_cast<void**>(0x10)); }, "unmapped PKFree pointer is accepted");
    Require(errno == 71, "PKFree unmapped pointer changed errno");
    RequireInvalidArgument([] { PKCreateFactory_nid_postfix(nullptr, 0); }, "null factory pointer is accepted");
    errno = 71;
    RequireInvalidArgument([] { PKCreateFactory_nid_postfix(reinterpret_cast<void**>(0x10), 0); }, "unmapped factory pointer is accepted");
    Require(errno == 71, "PKCreateFactory unmapped pointer changed errno");
    RequireInvalidArgument([] { PKCreateFactory_CreateStream_nid_postfix(nullptr); }, "null stream pointer is accepted");

    failAllocation = true;
    raw = reinterpret_cast<void*>(1);
    Require(PKCreateFactory_nid_postfix(&raw, 0) == OutOfMemory && !raw, "factory allocation failure code");
    stream = reinterpret_cast<void*>(1);
    Require(PKCreateFactory_CreateStream_nid_postfix(&stream) == OutOfMemory && !stream, "stream allocation failure code");
    failAllocation = false;
}

void Codecs() {
    const int blocks = liveBlocks;
    void* raw = nullptr;
    Require(PKCreateCodecFactory_nid_postfix(&raw, 0x0101) == 0 && raw, "codec factory creation fails");
    Require(liveBlocks == blocks + 1, "codec factory is not one guest block");
    auto* factory = static_cast<Jxr::CodecFactory*>(raw);
    Require(factory->createCodec != nullptr, "CreateCodec slot");
    Require(factory->createFormatConverter != nullptr, "CreateFormatConverter slot");
    Require(factory->release != nullptr, "Release slot");
    Require(reinterpret_cast<void*>(factory->release) ==
                reinterpret_cast<void*>(Exported("PKCreateCodecFactory_Release_nid_postfix",
                                                 &PKCreateCodecFactory_Release_nid_postfix)),
            "Release slot target mismatch");
    Require(reinterpret_cast<void* const*>(factory)[3] == nullptr && reinterpret_cast<void* const*>(factory)[4] == reinterpret_cast<void*>(factory->release), "Release is not at offset 0x20 behind an empty slot");

    void* codec = reinterpret_cast<void*>(1);
    for (const std::uint32_t iid : {0u, 1u, 2u, 100u, 202u, 0xffffffffu}) {
        Require(factory->createCodec(&iid, &codec) == UnsupportedFormat, "unknown IID code");
    }
    Require(codec == reinterpret_cast<void*>(1), "unknown IID writes the codec");
    RequireInvalidArgument([&] { factory->createCodec(nullptr, &codec); }, "null IID is accepted");
    errno = 71;
    RequireInvalidArgument([&] { factory->createCodec(reinterpret_cast<const std::uint32_t*>(0x10), &codec); }, "bad IID is accepted");
    Require(errno == 71, "bad IID clobbers errno");
    RequireInvalidArgument([&] {
        const std::uint32_t iid = 1;
        factory->createCodec(&iid, nullptr);
    }, "null codec pointer is accepted");

    void* converter = nullptr;
    Require(factory->createFormatConverter(&converter) == 0 && converter, "converter creation fails");
    auto* value = static_cast<Jxr::FormatConverter*>(converter);
    Require(value->release != nullptr, "converter Release slot");
    Require(value->convert != nullptr, "converter Convert slot");
    Require(value->decoder == nullptr, "converter decoder is set");
    Require(PKFree_nid_postfix(&converter) == 0 && !converter, "converter release fails");
    RequireInvalidArgument([&] { factory->createFormatConverter(nullptr); }, "null converter pointer is accepted");
    errno = 71;
    RequireInvalidArgument([&] { factory->createFormatConverter(reinterpret_cast<void**>(0x10)); }, "unmapped converter pointer is accepted");
    Require(errno == 71, "createFormatConverter unmapped pointer changed errno");
    RequireInvalidArgument([] { PKCreateCodecFactory_nid_postfix(nullptr, 0); }, "null codec factory pointer is accepted");
    errno = 71;
    RequireInvalidArgument([] { PKCreateCodecFactory_nid_postfix(reinterpret_cast<void**>(0x10), 0); }, "unmapped codec factory pointer is accepted");
    Require(errno == 71, "PKCreateCodecFactory unmapped pointer changed errno");

    failAllocation = true;
    converter = reinterpret_cast<void*>(1);
    Require(factory->createFormatConverter(&converter) == OutOfMemory && !converter, "converter allocation failure code");
    void* failed = reinterpret_cast<void*>(1);
    Require(PKCreateCodecFactory_nid_postfix(&failed, 0) == OutOfMemory && !failed, "codec factory allocation failure code");
    failAllocation = false;

    Require(factory->release(&factory) == 0 && !factory && liveBlocks == blocks, "codec factory release fails");

    void* directFactory = nullptr;
    Require(PKCreateCodecFactory_nid_postfix(&directFactory, 0x0101) == 0 && directFactory, "direct codec factory creation fails");
    Require(liveBlocks == blocks + 1, "direct codec factory is not one guest block");
    Require(PKCreateCodecFactory_Release_nid_postfix(&directFactory) == 0 && !directFactory, "direct codec factory release fails");
    Require(liveBlocks == blocks, "direct codec factory release leaks");

    Require(PKCreateCodecFactory_Release_nid_postfix(nullptr) == 0 && liveBlocks == blocks, "null codec factory release failed");
    void* emptyFactory = nullptr;
    Require(PKCreateCodecFactory_Release_nid_postfix(&emptyFactory) == 0 && !emptyFactory && liveBlocks == blocks, "empty codec factory release failed");
    errno = 71;
    RequireInvalidArgument([] { PKCreateCodecFactory_Release_nid_postfix(reinterpret_cast<void**>(0x10)); }, "unmapped codec factory release pointer is accepted");
    Require(errno == 71, "PKCreateCodecFactory_Release unmapped pointer changed errno");
}

bool HasFileSlots(const Jxr::Stream* stream) {
    return stream->end && stream->read && stream->write && stream->setPosition && stream->getPosition && stream->close;
}

void FileStreams() {
    void* raw = nullptr;
    Require(PKCreateFactory_nid_postfix(&raw, 0x0101) == 0 && raw, "factory creation fails");
    auto* factory = static_cast<Jxr::Factory*>(raw);
    const int blocks = liveBlocks;
    const ScopedTestDirectory testDir("guest-jxr-file-stream");
    const std::string filePath = testDir.Child("file.bin");
    const std::string missingPath = testDir.Child("missing.bin");

    auto* stream = reinterpret_cast<Jxr::Stream*>(1);
    Require(factory->createStreamFromFilename(&stream, filePath.c_str(), "w+b") == 0 && stream, "file stream creation fails");
    Require(liveBlocks == blocks + 1, "file stream is not one guest block");
    Require(stream->state[0] != 0 && stream->state[1] != 0 && stream->state[2] == 0 && stream->state[3] == 0, "file stream state");
    Require(stream->memory == 0, "file stream is marked as memory");
    Require(HasFileSlots(stream), "file stream slots");
    const std::array<std::uint8_t, 6> data{9, 8, 7, 6, 5, 4};
    std::array<std::uint8_t, 6> read{};
    std::size_t position = 99;
    Require(stream->write(stream, data.data(), data.size()) == 0, "file stream write");
    Require(stream->getPosition(stream, &position) == 0 && position == 6, "file stream position after write");
    Require(stream->setPosition(stream, 2) == 0 && stream->read(stream, read.data(), 4) == 0, "file stream read");
    Require(std::memcmp(read.data(), data.data() + 2, 4) == 0, "file stream read data");
    Require(stream->end(stream) == 0, "file stream end before EOF");
    Require(stream->read(stream, read.data(), 1) == FileError && stream->end(stream) != 0, "file stream end at EOF");
    Require(stream->close(&stream) == 0 && !stream, "file stream close");
    Require(liveBlocks == blocks, "file stream close leaks");

    stream = nullptr;
    Require(factory->createStreamFromFilename(&stream, filePath.c_str(), "rb") == 0 && stream && HasFileSlots(stream), "file stream reopen fails");
    read = {};
    Require(stream->read(stream, read.data(), read.size()) == 0 && read == data, "file stream content is not kept");
    Require(stream->write(stream, data.data(), 1) == FileError, "read-only file stream writes");
    Require(stream->close(&stream) == 0 && !stream && liveBlocks == blocks, "read-only file stream close");

    stream = reinterpret_cast<Jxr::Stream*>(1);
    Require(factory->createStreamFromFilename(&stream, missingPath.c_str(), "rb") == FileError, "missing file code");
    Require(stream && stream != reinterpret_cast<Jxr::Stream*>(1) && stream->state[0] == 0 && stream->state[1] == 0 && HasFileSlots(stream), "missing file stream");
    Require(liveBlocks == blocks + 1, "missing file stream is not kept");
    Require(stream->close(&stream) == 0 && !stream && liveBlocks == blocks, "missing file stream close");
    Require(factory->createStreamFromFilename(&stream, filePath.c_str(), "z") == FileError && stream && stream->state[0] == 0 && stream->state[1] == 0, "invalid mode code");
    Require(stream->close(&stream) == 0 && !stream && liveBlocks == blocks, "invalid mode stream close");

    failAllocation = true;
    stream = reinterpret_cast<Jxr::Stream*>(1);
    Require(factory->createStreamFromFilename(&stream, missingPath.c_str(), "wb") == OutOfMemory && !stream, "file stream allocation failure code");
    failAllocation = false;
    Require(!std::filesystem::exists(testDir.hostPath / "missing.bin"), "file is opened after the allocation fails");

    RequireInvalidArgument([&] { factory->createStreamFromFilename(nullptr, filePath.c_str(), "rb"); }, "null file stream pointer is accepted");
    Require(liveBlocks == blocks, "null file stream pointer allocates");
    Require(factory->createStreamFromFilename(&stream, filePath.c_str(), "rb") == 0 && stream, "file stream for close checks");
    auto* close = stream->close;
    RequireInvalidArgument([&] { close(nullptr); }, "null close pointer is accepted");
    Jxr::Stream* empty = nullptr;
    RequireInvalidArgument([&] { close(&empty); }, "null stream is closed");
    Require(close(&stream) == 0 && !stream && liveBlocks == blocks, "file stream close after checks");

    Require(factory->release(&factory) == 0 && !factory, "factory release fails");
}

struct GuestRect {
    std::int32_t x;
    std::int32_t y;
    std::int32_t width;
    std::int32_t height;
};

struct GuestDecoder {
    std::int64_t (APS5_VABI* initialize)(GuestDecoder*, Jxr::Stream*);
    std::int64_t (APS5_VABI* getPixelFormat)(GuestDecoder*, JxrGuestGuid*);
    std::int64_t (APS5_VABI* getSize)(GuestDecoder*, std::int32_t*, std::int32_t*);
    std::int64_t (APS5_VABI* getResolution)(GuestDecoder*, float*, float*);
    std::int64_t (APS5_VABI* getColorContext)(GuestDecoder*, std::uint8_t*, std::uint32_t*);
    std::int64_t (APS5_VABI* getDescriptiveMetadata)(GuestDecoder*, void*);
    std::int64_t (APS5_VABI* getRawStream)(GuestDecoder*, Jxr::Stream**);
    std::int64_t (APS5_VABI* copy)(GuestDecoder*, const GuestRect*, std::uint8_t*, std::uint32_t);
    std::int64_t (APS5_VABI* getFrameCount)(GuestDecoder*, std::uint32_t*);
    std::int64_t (APS5_VABI* selectFrame)(GuestDecoder*, std::uint32_t);
    std::int64_t (APS5_VABI* release)(GuestDecoder**);
    Jxr::Stream* stream;
    std::int32_t streamOwner;
};

void WriteSampleJxrFile(Jxr::Factory* factory, const char* path, std::int32_t width, std::int32_t height,
                        const std::vector<std::uint8_t>& pixels) {
    Jxr::Stream* stream = nullptr;
    Require(factory->createStreamFromFilename(&stream, path, "wb") == 0 && stream, "create sample JXR stream");
    Jxr::ImageEncode* encoder = nullptr;
    Require(PKImageEncode_Create_WMP_nid_postfix(&encoder) == 0 && encoder, "create sample JXR encoder");
    std::vector<std::byte> params(JxrWmpRoundtripReferenceParameterSize(), std::byte{0});
    JxrWmpRoundtripReferenceParameters(params.data(), 1, 0, 1);
    Require(encoder->initialize(encoder, stream, params.data(), params.size()) == 0, "initialize sample JXR encoder");
    Require(encoder->setPixelFormat(encoder, GUID_PKPixelFormat24bppRGB_nid_no_patch) == 0, "set sample JXR pixel format");
    Require(encoder->setSize(encoder, width, height) == 0, "set sample JXR size");
    Require(encoder->writePixels(encoder, static_cast<std::uint32_t>(height),
                                 const_cast<std::uint8_t*>(pixels.data()),
                                 static_cast<std::uint32_t>(width * 3)) == 0,
            "write sample JXR pixels");
    Require(encoder->release(&encoder) == 0 && !encoder, "release sample JXR encoder");
}

void CreateDecoderFromFileTests(const std::filesystem::path& outsideDir) {
    void* rawFactory = nullptr;
    Require(PKCreateFactory_nid_postfix(&rawFactory, 0x0101) == 0 && rawFactory, "factory for decoder file tests");
    auto* factory = static_cast<Jxr::Factory*>(rawFactory);

    void* rawCodecFactory = nullptr;
    Require(PKCreateCodecFactory_nid_postfix(&rawCodecFactory, 0x0101) == 0 && rawCodecFactory, "codec factory for decoder file tests");
    auto* codecFactory = static_cast<Jxr::CodecFactory*>(rawCodecFactory);
    Require(codecFactory->createDecoderFromFile ==
                Exported(&PKCodecFactory_CreateDecoderFromFile_nid_postfix,
                         "PKCodecFactory_CreateDecoderFromFile_nid_postfix"),
            "createDecoderFromFile slot points to export");

    const ScopedTestDirectory testDir("guest-jxr-factory");
    const std::string sampleJxr = testDir.Child("sample.jxr");
    const std::string sampleWdp = testDir.Child("sample.wdp");
    const std::string sampleHdp = testDir.Child("sample.hdp");
    const std::string corruptJxr = testDir.Child("corrupt.jxr");
    const std::string missingJxr = testDir.Child("nonexistent_image.jxr");

    constexpr std::int32_t width = 16;
    constexpr std::int32_t height = 16;
    std::vector<std::uint8_t> sourcePixels(static_cast<std::size_t>(width * height * 3), 0);
    for (std::int32_t y = 0; y < height; ++y) {
        for (std::int32_t x = 0; x < width; ++x) {
            const auto offset = static_cast<std::size_t>((y * width + x) * 3);
            sourcePixels[offset + 0] = static_cast<std::uint8_t>(x * 16);
            sourcePixels[offset + 1] = static_cast<std::uint8_t>(y * 16);
            sourcePixels[offset + 2] = static_cast<std::uint8_t>((x + y) * 8);
        }
    }

    const int blocksBefore = liveBlocks;
    for (const std::string& path : {sampleJxr, sampleWdp, sampleHdp}) {
        WriteSampleJxrFile(factory, path.c_str(), width, height, sourcePixels);
        void* rawDecoder = nullptr;
        Require(codecFactory->createDecoderFromFile(path.c_str(), &rawDecoder) == 0 && rawDecoder,
                "CreateDecoderFromFile succeeds on valid JXR file");
        auto* decoder = static_cast<GuestDecoder*>(rawDecoder);
        Require(decoder->streamOwner != 0 && decoder->stream != nullptr, "decoder owns its file stream");
        std::int32_t decodedWidth = 0;
        std::int32_t decodedHeight = 0;
        Require(decoder->getSize(decoder, &decodedWidth, &decodedHeight) == 0, "decoder GetSize");
        Require(decodedWidth == width && decodedHeight == height, "decoder dimensions match");
        JxrGuestGuid format{};
        Require(decoder->getPixelFormat(decoder, &format) == 0, "decoder GetPixelFormat");
        Require(std::memcmp(&format, &GUID_PKPixelFormat24bppRGB_nid_no_patch, sizeof(format)) == 0,
                "decoder pixel format matches");
        std::vector<std::uint8_t> decodedPixels(sourcePixels.size(), 0);
        const GuestRect rect{0, 0, width, height};
        Require(decoder->copy(decoder, &rect, decodedPixels.data(), static_cast<std::uint32_t>(width * 3)) == 0,
                "decoder Copy succeeds");
        Require(decodedPixels == sourcePixels, "lossless roundtrip pixels match");
        Require(decoder->release(&decoder) == 0 && !decoder, "decoder Release closes owned stream");
        Require(liveBlocks == blocksBefore, "CreateDecoderFromFile + Release leaks blocks");
    }

    void* sentinel = reinterpret_cast<void*>(0x1234);
    Require(codecFactory->createDecoderFromFile("no_extension_file", &sentinel) == UnsupportedFormat,
            "missing extension returns UnsupportedFormat");
    Require(sentinel == reinterpret_cast<void*>(0x1234), "missing extension leaves output unchanged");
    Require(codecFactory->createDecoderFromFile("", &sentinel) == UnsupportedFormat,
            "empty filename returns UnsupportedFormat");
    Require(codecFactory->createDecoderFromFile("image.png", &sentinel) == UnsupportedFormat,
            "unsupported extension returns UnsupportedFormat");
    Require(!std::filesystem::exists(testDir.hostPath / "nonexistent_image.jxr"), "missing fixture unexpectedly exists");
    Require(codecFactory->createDecoderFromFile(missingJxr.c_str(), &sentinel) == FileError,
            "missing file returns FileError");
    Require(liveBlocks == blocksBefore, "missing file leaks blocks");

    {
        const std::string controlPath = testDir.Child("containment_control.jxr");
        WriteSampleJxrFile(factory, controlPath.c_str(), width, height, sourcePixels);
        void* controlDecoderRaw = nullptr;
        Require(codecFactory->createDecoderFromFile(controlPath.c_str(), &controlDecoderRaw) == 0 && controlDecoderRaw,
                "in-root control JXR succeeds");
        auto* controlDecoder = static_cast<GuestDecoder*>(controlDecoderRaw);
        Require(controlDecoder->release(&controlDecoder) == 0 && !controlDecoder, "release containment control decoder");

        const auto outsideName = "outside_" + std::to_string(CurrentProcessId()) + "_" +
                                 std::to_string(g_directoryCounter++) + ".jxr";
        const auto outsideFile = outsideDir / outsideName;
        std::error_code copyError;
        std::filesystem::copy_file(testDir.hostPath / "containment_control.jxr", outsideFile,
                                   std::filesystem::copy_options::overwrite_existing, copyError);
        Require(!copyError && std::filesystem::exists(outsideFile), "create outside valid JXR target");
        const std::string escapedRelative = "../outside/" + outsideName;
        Require(codecFactory->createDecoderFromFile(escapedRelative.c_str(), &sentinel) == FileError,
                "relative traversal to existing outside JXR returns FileError");
        const std::string outsideAbsolute = outsideFile.string();
        Require(codecFactory->createDecoderFromFile(outsideAbsolute.c_str(), &sentinel) == FileError,
                "absolute path to existing outside JXR returns FileError");
        Require(liveBlocks == blocksBefore, "traversal attempt leaks blocks");
    }

    {
        std::error_code dirError;
        const std::string dirJxr = testDir.Child("directory.jxr");
        Require(std::filesystem::create_directory(testDir.hostPath / "directory.jxr", dirError) && !dirError,
                "create directory fixture with jxr extension");
        Require(codecFactory->createDecoderFromFile(dirJxr.c_str(), &sentinel) == FileError,
                "directory image source fails without crashing");
        Require(liveBlocks == blocksBefore, "directory image source leaks blocks");
    }

#ifndef _WIN32
    {
        const std::string fifoName = "pipe.jxr";
        const std::filesystem::path fifoHost = testDir.hostPath / fifoName;
        Require(::mkfifo(fifoHost.c_str(), 0600) == 0, "create non-seekable FIFO image source");
        const std::string fifoGuest = testDir.Child(fifoName.c_str());
        void* fifoDecoder = sentinel;
        Require(codecFactory->createDecoderFromFile(fifoGuest.c_str(), &fifoDecoder) == FileError,
                "FIFO image source returns FileError without blocking");
        Require(fifoDecoder == sentinel, "FIFO failure leaves decoder output unchanged");
        Require(liveBlocks == blocksBefore, "FIFO failure leaks blocks");
    }
#endif

    {
        const std::string livePath = testDir.Child("bulk_close_reuse.txt");
        auto* prep = fopen_nid_postfix(livePath.c_str(), "wb");
        Require(prep != nullptr, "prepare live verification file");
        const char payload[] = "LIVE";
        Require(fwrite_nid_postfix(payload, 1, sizeof(payload) - 1, prep) == sizeof(payload) - 1, "write live payload");
        Require(fclose_nid_postfix(prep) == 0, "close prep file");

        const std::string staleJxr = testDir.Child("stale_identity.jxr");
        WriteSampleJxrFile(factory, staleJxr.c_str(), width, height, sourcePixels);
        void* staleRaw = nullptr;
        Require(codecFactory->createDecoderFromFile(staleJxr.c_str(), &staleRaw) == 0 && staleRaw,
                "open decoder for bulk-close identity test");
        auto* staleDecoder = static_cast<GuestDecoder*>(staleRaw);
        Jxr::Stream* decoderStream = nullptr;
        Require(staleDecoder->getRawStream(staleDecoder, &decoderStream) == 0 && decoderStream,
                "read raw stream from decoder");

        const auto staleIdentity = decoderStream->state[1];
        Require(staleIdentity != 0, "decoder stream records non-zero libc identity");

        fcloseall_nid_postfix();

        auto* replacement = fopen_nid_postfix(livePath.c_str(), "rb");
        Require(replacement != nullptr, "open replacement stream after bulk close");
        decoderStream->state[0] = reinterpret_cast<std::uintptr_t>(replacement);

        std::uint8_t byte = 0;
        std::size_t pos = 99;
        Require(decoderStream->read(decoderStream, &byte, 1) == FileError,
                "retired decoder stream read does not hit replacement stream");
        Require(decoderStream->setPosition(decoderStream, 1) == FileError,
                "retired decoder stream seek does not move replacement stream");
        Require(decoderStream->getPosition(decoderStream, &pos) == FileError && pos == 99,
                "retired decoder stream tell rejects retired identity");
        Require(decoderStream->end(decoderStream) != 0,
                "retired decoder stream eos rejects retired identity");
        Require(staleDecoder->release(&staleDecoder) == 0 && !staleDecoder,
                "decoder release frees wrapper when backing libc stream retired");
        Require(liveBlocks == blocksBefore, "decoder release after bulk close leaks blocks");

        std::array<char, 4> check{};
        Require(ftell_nid_postfix(replacement) == 0, "replacement stream position untouched");
        Require(fread_nid_postfix(check.data(), 1, check.size(), replacement) == check.size(),
                "replacement stream stays readable after retired decoder release");
        Require(std::memcmp(check.data(), payload, check.size()) == 0, "replacement payload intact");
        Require(fclose_nid_postfix(replacement) == 0, "close replacement stream cleanly");
    }

    const std::string overlong(1200, 'a');
    const std::string overlongJxr = overlong + ".jxr";
    Require(codecFactory->createDecoderFromFile(overlongJxr.c_str(), &sentinel) == FileError,
            "overlong path returns FileError");
    Require(liveBlocks == blocksBefore, "overlong path leaks blocks");

    {
        Jxr::Stream* badStream = nullptr;
        Require(factory->createStreamFromFilename(&badStream, corruptJxr.c_str(), "wb") == 0 && badStream,
                "create corrupt JXR file");
        const std::array<std::uint8_t, 8> garbage{1, 2, 3, 4, 5, 6, 7, 8};
        Require(badStream->write(badStream, garbage.data(), garbage.size()) == 0, "write corrupt JXR file");
        Require(badStream->close(&badStream) == 0 && !badStream, "close corrupt JXR file");
        void* badDecoder = sentinel;
        Require(codecFactory->createDecoderFromFile(corruptJxr.c_str(), &badDecoder) < 0,
                "corrupt JXR file fails initialization");
        Require(badDecoder == sentinel, "corrupt JXR failure leaves output unchanged");
        Require(liveBlocks == blocksBefore, "corrupt JXR failure leaks blocks");
    }

    failAllocation = true;
    void* oomDecoder = sentinel;
    Require(codecFactory->createDecoderFromFile(sampleJxr.c_str(), &oomDecoder) == OutOfMemory,
            "OOM during stream allocation returns OutOfMemory");
    failAllocation = false;
    Require(liveBlocks == blocksBefore, "OOM leaks blocks");

    {
        WriteSampleJxrFile(factory, sampleJxr.c_str(), width, height, sourcePixels);
        failAfterCallocs = 1;
        void* codecOomDecoder = sentinel;
        Require(codecFactory->createDecoderFromFile(sampleJxr.c_str(), &codecOomDecoder) == OutOfMemory && !codecOomDecoder,
                "OOM during decoder allocation returns OutOfMemory");
        failAfterCallocs = -1;
        Require(liveBlocks == blocksBefore, "OOM during decoder allocation leaks stream");
    }

    RequireInvalidArgument([&] { codecFactory->createDecoderFromFile(nullptr, &sentinel); },
                           "null filename is accepted");
    RequireInvalidArgument([&] { codecFactory->createDecoderFromFile(sampleJxr.c_str(), nullptr); },
                           "null decoder output is accepted");

#ifndef _WIN32
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* noAccess = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(noAccess != MAP_FAILED, "mmap PROT_NONE");
    void* readOnly = mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnly != MAP_FAILED, "mmap PROT_READ");
    RequireInvalidArgument([&] { codecFactory->createDecoderFromFile(static_cast<const char*>(noAccess), &sentinel); },
                           "unreadable filename is accepted");
    RequireInvalidArgument([&] { codecFactory->createDecoderFromFile("sample.jxr", static_cast<void**>(readOnly)); },
                           "unwritable decoder output is accepted");
    munmap(readOnly, pageSize);
    munmap(noAccess, pageSize);
#endif

    Require(liveBlocks == blocksBefore, "CreateDecoderFromFile tests leak blocks");
    Require(codecFactory->release(&codecFactory) == 0 && !codecFactory, "release codec factory");
    Require(factory->release(&factory) == 0 && !factory, "release factory");
}

}

int main() {
    const ScopedTestTree testTree("anyps5-guest-jxr-factory");
    InitializeHeap();
    Factory();
    Codecs();
    FileStreams();
    CreateDecoderFromFileTests(testTree.outsideDir);
    Require(liveBlocks == 0, "blocks leaked");
    return 0;
}
