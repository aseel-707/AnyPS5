#include "prx/libSceFios2/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "zlib.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

void WriteBE16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void WriteBE32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void WriteBE40(std::vector<std::uint8_t>& out, std::uint64_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 32) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

struct PsarcInputFile {
    std::string path;
    std::vector<std::uint8_t> data;
    bool compress = false;
};

std::vector<std::uint8_t> CompressZlib(const std::uint8_t* data, std::size_t size) {
    uLongf destLen = compressBound(static_cast<uLong>(size));
    std::vector<std::uint8_t> out(destLen);
    Require(compress2(out.data(), &destLen, data, static_cast<uLong>(size), Z_BEST_COMPRESSION) == Z_OK);
    out.resize(destLen);
    return out;
}

std::vector<std::uint8_t> BuildPsarc(const std::vector<PsarcInputFile>& files, std::uint32_t blockSize = 4096, std::uint32_t flags = 0, bool compressManifest = false) {
    std::string manifestText;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i != 0) manifestText.push_back('\n');
        manifestText += files[i].path;
    }

    std::vector<PsarcInputFile> allEntries;
    PsarcInputFile manifestEntry{};
    manifestEntry.path = "";
    manifestEntry.data.assign(manifestText.begin(), manifestText.end());
    manifestEntry.compress = compressManifest;
    allEntries.push_back(std::move(manifestEntry));
    for (const auto& f : files) allEntries.push_back(f);

    struct BuiltEntry {
        std::uint32_t zIndex = 0;
        std::uint64_t uncompressedSize = 0;
        std::uint64_t relativeOffset = 0;
    };

    std::vector<BuiltEntry> builtEntries;
    std::vector<std::uint32_t> zLengths;
    std::vector<std::uint8_t> payload;

    for (const auto& entry : allEntries) {
        BuiltEntry built{};
        built.zIndex = static_cast<std::uint32_t>(zLengths.size());
        built.uncompressedSize = entry.data.size();
        built.relativeOffset = payload.size();

        std::size_t pos = 0;
        while (pos < entry.data.size()) {
            const std::size_t chunkLen = std::min<std::size_t>(blockSize, entry.data.size() - pos);
            if (entry.compress) {
                std::vector<std::uint8_t> compressed = CompressZlib(entry.data.data() + pos, chunkLen);
                if (compressed.size() < chunkLen) {
                    zLengths.push_back(static_cast<std::uint32_t>(compressed.size()));
                    payload.insert(payload.end(), compressed.begin(), compressed.end());
                } else {
                    zLengths.push_back(chunkLen == blockSize && blockSize == 0x10000u ? 0u : static_cast<std::uint32_t>(chunkLen));
                    payload.insert(payload.end(), entry.data.begin() + static_cast<std::ptrdiff_t>(pos), entry.data.begin() + static_cast<std::ptrdiff_t>(pos + chunkLen));
                }
            } else {
                zLengths.push_back(chunkLen == blockSize && blockSize == 0x10000u ? 0u : static_cast<std::uint32_t>(chunkLen));
                payload.insert(payload.end(), entry.data.begin() + static_cast<std::ptrdiff_t>(pos), entry.data.begin() + static_cast<std::ptrdiff_t>(pos + chunkLen));
            }
            pos += chunkLen;
        }
        builtEntries.push_back(built);
    }

    const std::uint32_t entrySize = 30;
    const std::size_t zWidth = blockSize <= 0x10000u ? 2 : 3;
    const std::uint32_t tocLength = static_cast<std::uint32_t>(32 + builtEntries.size() * entrySize + zLengths.size() * zWidth);

    std::vector<std::uint8_t> out;
    out.reserve(tocLength + payload.size());
    WriteBE32(out, 0x50534152u);
    WriteBE16(out, 1);
    WriteBE16(out, 4);
    WriteBE32(out, 0x7a6c6962u);
    WriteBE32(out, tocLength);
    WriteBE32(out, entrySize);
    WriteBE32(out, static_cast<std::uint32_t>(builtEntries.size()));
    WriteBE32(out, blockSize);
    WriteBE32(out, flags);

    for (const auto& built : builtEntries) {
        for (int i = 0; i < 16; ++i) out.push_back(0);
        WriteBE32(out, built.zIndex);
        WriteBE40(out, built.uncompressedSize);
        WriteBE40(out, tocLength + built.relativeOffset);
    }

    for (const std::uint32_t z : zLengths) {
        if (zWidth == 2) {
            WriteBE16(out, static_cast<std::uint16_t>(z));
        } else {
            out.push_back(static_cast<std::uint8_t>((z >> 16) & 0xffu));
            out.push_back(static_cast<std::uint8_t>((z >> 8) & 0xffu));
            out.push_back(static_cast<std::uint8_t>(z & 0xffu));
        }
    }

    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

void WriteBinaryFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    Require(stream.good());
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    Require(stream.good());
}

std::atomic<int> g_callbackCount{0};

int APS5_VABI CountingCallback(void*, SceFiosOp, SceFiosOpEvent event, int) {
    if (event == SCE_FIOS_OPEVENT_COMPLETE) ++g_callbackCount;
    return SCE_FIOS_OK;
}

SceFiosOpAttr MakeAttr() {
    SceFiosOpAttr attr{};
    attr.pCallback = CountingCallback;
    return attr;
}

void TestMountSizingAndBasicReads(const std::filesystem::path& root, const std::string& guestRoot) {
    std::vector<std::uint8_t> bigPayload(10000);
    for (std::size_t i = 0; i < bigPayload.size(); ++i) {
        bigPayload[i] = static_cast<std::uint8_t>((i * 37 + (i / 13)) & 0xffu);
    }
    const std::string helloText = "Hello from PSARC archive!";
    const std::vector<std::uint8_t> psarcBytes = BuildPsarc({
        {"hello.txt", std::vector<std::uint8_t>(helloText.begin(), helloText.end()), false},
        {"sub/compressed.bin", bigPayload, true},
        {"sub/empty.dat", {}, false},
    }, 4096, 0, true);

    const std::filesystem::path hostPsarc = root / "basic.psarc";
    WriteBinaryFile(hostPsarc, psarcBytes);
    const std::string guestPsarc = guestRoot + "/basic.psarc";
    const std::string mountPoint = guestRoot + "/mnt";

    SceFiosSize syncOutSize = 0;
    const SceFiosSize requiredSync = sceFiosArchiveGetMountBufferSizeSync(nullptr, guestPsarc.c_str(), &syncOutSize);
    Require(requiredSync > 0 && requiredSync == syncOutSize);
    Require(sceFiosArchiveGetMountBufferSizeSync(nullptr, guestPsarc.c_str(), nullptr) == requiredSync);

    SceFiosSize asyncOutSize = 0;
    const int beforeCb = g_callbackCount.load();
    const SceFiosOpAttr attr = MakeAttr();
    const SceFiosOp sizeOp = sceFiosArchiveGetMountBufferSize(&attr, guestPsarc.c_str(), &asyncOutSize);
    Require(sizeOp > 0);
    Require(sceFiosOpSyncWaitForIO(sizeOp) == requiredSync);
    Require(asyncOutSize == requiredSync);
    Require(g_callbackCount.load() == beforeCb + 1);

    std::vector<std::uint8_t> smallBuf(static_cast<std::size_t>(requiredSync) - 1);
    SceFiosFH archive = 0;
    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), smallBuf.data(), smallBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_SIZE);
    Require(archive == 0);

    const SceFiosOp probeOp = sceFiosArchiveMount(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), nullptr, 0, nullptr);
    Require(probeOp > 0);
    Require(sceFiosOpWait(probeOp) == SCE_FIOS_ERROR_BAD_SIZE);
    Require(sceFiosOpGetActualCount(probeOp) == requiredSync);
    sceFiosOpDelete(probeOp);

    std::vector<std::uint8_t> mountBuf(static_cast<std::size_t>(requiredSync));
    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_OK);
    Require(archive > 0 && sceFiosIsValidHandle(archive));

    const std::string helloPath = mountPoint + "/hello.txt";
    const std::string compPath = mountPoint + "/sub/compressed.bin";
    const std::string emptyPath = mountPoint + "/sub/empty.dat";
    const std::string subDirPath = mountPoint + "/sub";

    Require(sceFiosExistsSync(nullptr, mountPoint.c_str()));
    Require(sceFiosDirectoryExistsSync(nullptr, mountPoint.c_str()));
    Require(sceFiosExistsSync(nullptr, subDirPath.c_str()));
    Require(sceFiosDirectoryExistsSync(nullptr, subDirPath.c_str()));
    Require(!sceFiosFileExistsSync(nullptr, subDirPath.c_str()));
    Require(sceFiosFileExistsSync(nullptr, helloPath.c_str()));
    Require(!sceFiosDirectoryExistsSync(nullptr, helloPath.c_str()));
    Require(sceFiosFileExistsSync(nullptr, compPath.c_str()));
    Require(sceFiosFileExistsSync(nullptr, emptyPath.c_str()));
    Require(!sceFiosExistsSync(nullptr, (mountPoint + "/missing.txt").c_str()));

    Require(sceFiosFileGetSizeSync(nullptr, helloPath.c_str()) == static_cast<SceFiosSize>(helloText.size()));
    Require(sceFiosFileGetSizeSync(nullptr, compPath.c_str()) == static_cast<SceFiosSize>(bigPayload.size()));
    Require(sceFiosFileGetSizeSync(nullptr, emptyPath.c_str()) == 0);
    Require(sceFiosFileGetSizeSync(nullptr, subDirPath.c_str()) == SCE_FIOS_ERROR_NOT_A_FILE);

    SceFiosStat st{};
    Require(sceFiosStatSync(nullptr, compPath.c_str(), &st) == SCE_FIOS_OK);
    Require(st.fileSize == static_cast<SceFiosOffset>(bigPayload.size()));
    Require((st.statFlags & SCE_FIOS_STAT_DIRECTORY) == 0);

    std::vector<char> readHello(helloText.size());
    Require(sceFiosFileReadSync(nullptr, helloPath.c_str(), readHello.data(), static_cast<SceFiosSize>(readHello.size()), 0) == static_cast<SceFiosSize>(helloText.size()));
    Require(std::string(readHello.begin(), readHello.end()) == helloText);
    Require(sceFiosFileReadSync(nullptr, subDirPath.c_str(), readHello.data(), 4, 0) == SCE_FIOS_ERROR_NOT_A_FILE);

    std::vector<std::uint8_t> readSlice(3500);
    Require(sceFiosFileReadSync(nullptr, compPath.c_str(), readSlice.data(), static_cast<SceFiosSize>(readSlice.size()), 3000) == static_cast<SceFiosSize>(readSlice.size()));
    Require(std::equal(readSlice.begin(), readSlice.end(), bigPayload.begin() + 3000));

    SceFiosFH fh = 0;
    Require(sceFiosFHOpenSync(nullptr, &fh, compPath.c_str(), nullptr) == SCE_FIOS_OK);
    Require(fh > 0);
    Require(sceFiosFHGetSize(fh) == static_cast<SceFiosSize>(bigPayload.size()));
    Require(sceFiosFHTell(fh) == 0);

    std::vector<std::uint8_t> firstPart(5000);
    Require(sceFiosFHReadSync(nullptr, fh, firstPart.data(), static_cast<SceFiosSize>(firstPart.size())) == 5000);
    Require(std::equal(firstPart.begin(), firstPart.end(), bigPayload.begin()));
    Require(sceFiosFHTell(fh) == 5000);

    std::vector<std::uint8_t> preadBuf(1024);
    Require(sceFiosFHPreadSync(nullptr, fh, preadBuf.data(), 1024, 4000) == 1024);
    Require(std::equal(preadBuf.begin(), preadBuf.end(), bigPayload.begin() + 4000));
    Require(sceFiosFHTell(fh) == 5000);

    std::vector<std::uint8_t> vecA(2000);
    std::vector<std::uint8_t> vecB(4000);
    SceFiosBuffer iov[2] = {{vecA.data(), vecA.size()}, {vecB.data(), vecB.size()}};
    Require(sceFiosFHReadvSync(nullptr, fh, iov, 2) == 5000);
    Require(std::equal(vecA.begin(), vecA.end(), bigPayload.begin() + 5000));
    Require(std::equal(vecB.begin(), vecB.begin() + 3000, bigPayload.begin() + 7000));
    Require(sceFiosFHTell(fh) == 10000);

    Require(sceFiosFHSeek(fh, -100, SCE_FIOS_SEEK_END) == 9900);
    Require(sceFiosFHSeek(fh, -10000, SCE_FIOS_SEEK_CUR) == SCE_FIOS_ERROR_BAD_OFFSET);
    Require(sceFiosFHSyncSync(nullptr, fh) == SCE_FIOS_OK);
    Require(sceFiosFHTruncateSync(nullptr, fh, 10) == SCE_FIOS_ERROR_READ_ONLY);
    Require(sceFiosFHWriteSync(nullptr, fh, "x", 1) == SCE_FIOS_ERROR_READ_ONLY);
    Require(sceFiosFHStatSync(nullptr, fh, &st) == SCE_FIOS_OK && st.fileSize == 10000);
    Require(sceFiosFHCloseSync(nullptr, fh) == SCE_FIOS_OK);

    SceFiosOpenParams writeParams{};
    writeParams.openFlags = SCE_FIOS_O_WRITE;
    Require(sceFiosFHOpenSync(nullptr, &fh, helloPath.c_str(), &writeParams) == SCE_FIOS_ERROR_READ_ONLY);
    Require(sceFiosFileDeleteSync(nullptr, helloPath.c_str()) == SCE_FIOS_ERROR_READ_ONLY);
    Require(sceFiosFileTruncateSync(nullptr, helloPath.c_str(), 1) == SCE_FIOS_ERROR_READ_ONLY);

    std::vector<char> dirBuf(4096);
    SceFiosDH dh = 0;
    Require(sceFiosDHOpenSync(nullptr, &dh, subDirPath.c_str(), SceFiosBuffer{dirBuf.data(), dirBuf.size()}) == SCE_FIOS_OK);
    std::vector<std::string> listed;
    SceFiosDirEntry entry{};
    while (sceFiosDHReadSync(nullptr, dh, &entry) == SCE_FIOS_OK) {
        listed.emplace_back(entry.fullPath + entry.offsetToName, entry.nameLength);
    }
    Require(sceFiosDHCloseSync(nullptr, dh) == SCE_FIOS_OK);
    std::sort(listed.begin(), listed.end());
    Require(listed.size() == 2 && listed[0] == "compressed.bin" && listed[1] == "empty.dat");

    const SceFiosOp unmountOp = sceFiosArchiveUnmount(&attr, archive);
    Require(unmountOp > 0);
    Require(sceFiosOpSyncWait(unmountOp) == SCE_FIOS_OK);
    Require(!sceFiosIsValidHandle(archive));
    Require(!sceFiosFileExistsSync(nullptr, helloPath.c_str()));
    Require(sceFiosArchiveUnmountSync(nullptr, archive) == SCE_FIOS_ERROR_BAD_FH);
}

void TestMountOrderAndCaseInsensitive(const std::filesystem::path& root, const std::string& guestRoot) {
    const std::filesystem::path hostDir = root / "layered";
    std::filesystem::create_directories(hostDir);
    const std::string hostText = "HOST_DISK";
    WriteBinaryFile(hostDir / "config.txt", std::vector<std::uint8_t>(hostText.begin(), hostText.end()));

    const std::string baseText = "BASE_ORDER_60";
    const std::string patchText = "PATCH_ORDER_10";
    WriteBinaryFile(root / "base.psarc", BuildPsarc({{"Config.txt", std::vector<std::uint8_t>(baseText.begin(), baseText.end()), false}}, 4096, 1));
    WriteBinaryFile(root / "patch.psarc", BuildPsarc({{"config.txt", std::vector<std::uint8_t>(patchText.begin(), patchText.end()), true}}, 4096, 0));

    const std::string guestBase = guestRoot + "/base.psarc";
    const std::string guestPatch = guestRoot + "/patch.psarc";
    const std::string guestMount = guestRoot + "/layered";

    const SceFiosSize baseSize = sceFiosArchiveGetMountBufferSizeSync(nullptr, guestBase.c_str(), nullptr);
    const SceFiosSize patchSize = sceFiosArchiveGetMountBufferSizeSync(nullptr, guestPatch.c_str(), nullptr);
    Require(baseSize > 0 && patchSize > 0);
    std::vector<std::uint8_t> baseBuf(static_cast<std::size_t>(baseSize));
    std::vector<std::uint8_t> patchBuf(static_cast<std::size_t>(patchSize));

    SceFiosFH badArchive = 0;
    Require(sceFiosArchiveMountWithOrderSync(nullptr, &badArchive, guestBase.c_str(), guestMount.c_str(), baseBuf.data(), baseBuf.size(), nullptr, 0x80) == SCE_FIOS_ERROR_BAD_ORDER);

    SceFiosFH baseHandle = 0;
    SceFiosFH patchHandle = 0;
    Require(sceFiosArchiveMountWithOrderSync(nullptr, &baseHandle, guestBase.c_str(), guestMount.c_str(), baseBuf.data(), baseBuf.size(), nullptr, 0x60) == SCE_FIOS_OK);

    const SceFiosOp patchOp = sceFiosArchiveMountWithOrder(nullptr, &patchHandle, guestPatch.c_str(), guestMount.c_str(), patchBuf.data(), patchBuf.size(), nullptr, 0x10);
    Require(patchOp > 0 && sceFiosOpSyncWait(patchOp) == SCE_FIOS_OK);
    Require(patchHandle > 0);

    auto readConfig = [&]() {
        char buf[64]{};
        const SceFiosSize n = sceFiosFileReadSync(nullptr, (guestMount + "/config.txt").c_str(), buf, sizeof(buf), 0);
        Require(n > 0);
        return std::string(buf, static_cast<std::size_t>(n));
    };

    Require(readConfig() == patchText);
    Require(sceFiosArchiveUnmountSync(nullptr, patchHandle) == SCE_FIOS_OK);
    Require(readConfig() == baseText);

    char ciBuf[64]{};
    const SceFiosSize ciRead = sceFiosFileReadSync(nullptr, (guestMount + "/CONFIG.TXT").c_str(), ciBuf, sizeof(ciBuf), 0);
    Require(ciRead == static_cast<SceFiosSize>(baseText.size()));
    Require(std::string(ciBuf, static_cast<std::size_t>(ciRead)) == baseText);

    Require(sceFiosArchiveUnmountSync(nullptr, baseHandle) == SCE_FIOS_OK);
    Require(readConfig() == hostText);
}

void TestCorruptArchives(const std::filesystem::path& root, const std::string& guestRoot) {
    WriteBinaryFile(root / "bad_magic.psarc", {'N', 'O', 'P', 'E', 0, 1, 0, 4, 'z', 'l', 'i', 'b', 0, 0, 0, 32, 0, 0, 0, 30, 0, 0, 0, 0, 0, 0, 16, 0, 0, 0, 0, 0});
    Require(sceFiosArchiveGetMountBufferSizeSync(nullptr, (guestRoot + "/bad_magic.psarc").c_str(), nullptr) == SCE_FIOS_ERROR_BAD_ARCHIVE);

    std::vector<std::uint8_t> traversal = BuildPsarc({{"../escape.txt", {'a'}, false}});
    WriteBinaryFile(root / "traversal.psarc", traversal);
    const SceFiosSize travSize = sceFiosArchiveGetMountBufferSizeSync(nullptr, (guestRoot + "/traversal.psarc").c_str(), nullptr);
    Require(travSize > 0);
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(travSize));
    SceFiosFH archive = 0;
    Require(sceFiosArchiveMountSync(nullptr, &archive, (guestRoot + "/traversal.psarc").c_str(), (guestRoot + "/badmnt").c_str(), buf.data(), buf.size(), nullptr) == SCE_FIOS_ERROR_BAD_ARCHIVE);
    Require(archive == 0);

    std::vector<std::uint8_t> badZlib = BuildPsarc({{"bad.bin", std::vector<std::uint8_t>(2048, 0x41), true}});
    badZlib.back() ^= 0xffu;
    badZlib[badZlib.size() - 2] ^= 0xffu;
    WriteBinaryFile(root / "bad_zlib.psarc", badZlib);
    const SceFiosSize bzSize = sceFiosArchiveGetMountBufferSizeSync(nullptr, (guestRoot + "/bad_zlib.psarc").c_str(), nullptr);
    Require(bzSize > 0);
    buf.resize(static_cast<std::size_t>(bzSize));
    Require(sceFiosArchiveMountSync(nullptr, &archive, (guestRoot + "/bad_zlib.psarc").c_str(), (guestRoot + "/bzmnt").c_str(), buf.data(), buf.size(), nullptr) == SCE_FIOS_OK);
    std::vector<std::uint8_t> out(2048);
    Require(sceFiosFileReadSync(nullptr, (guestRoot + "/bzmnt/bad.bin").c_str(), out.data(), static_cast<SceFiosSize>(out.size()), 0) == SCE_FIOS_ERROR_DECOMPRESSION);
    Require(sceFiosArchiveUnmountSync(nullptr, archive) == SCE_FIOS_OK);
}

void TestGuestPointerSafety(const std::filesystem::path& root, const std::string& guestRoot) {
    const std::string text = "guest-pointer-safety";
    WriteBinaryFile(root / "safe.psarc", BuildPsarc({{"item.txt", std::vector<std::uint8_t>(text.begin(), text.end()), false}}));
    const std::string guestPsarc = guestRoot + "/safe.psarc";
    const std::string mountPoint = guestRoot + "/safemnt";

    const SceFiosSize reqSize = sceFiosArchiveGetMountBufferSizeSync(nullptr, guestPsarc.c_str(), nullptr);
    Require(reqSize > 0);
    std::vector<std::uint8_t> mountBuf(static_cast<std::size_t>(reqSize));

    errno = EAGAIN;
    Require(sceFiosArchiveGetMountBufferSizeSync(nullptr, nullptr, nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EAGAIN);

    SceFiosFH archive = 0;
    Require(sceFiosArchiveMountSync(nullptr, nullptr, guestPsarc.c_str(), mountPoint.c_str(), mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EAGAIN);
    Require(sceFiosArchiveMountSync(nullptr, &archive, nullptr, mountPoint.c_str(), mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EAGAIN);
    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), nullptr, mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EAGAIN);

#ifndef _WIN32
    const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* noAccess = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void* readOnly = mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(noAccess != MAP_FAILED && readOnly != MAP_FAILED);

    errno = EBUSY;
    Require(sceFiosArchiveGetMountBufferSizeSync(static_cast<const SceFiosOpAttr*>(noAccess), guestPsarc.c_str(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);
    Require(sceFiosArchiveGetMountBufferSizeSync(nullptr, static_cast<const char*>(noAccess), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);
    Require(sceFiosArchiveGetMountBufferSizeSync(nullptr, guestPsarc.c_str(), static_cast<SceFiosSize*>(readOnly)) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);

    Require(sceFiosArchiveMountSync(nullptr, static_cast<SceFiosFH*>(readOnly), guestPsarc.c_str(), mountPoint.c_str(), mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);
    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), readOnly, mountBuf.size(), nullptr) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);
    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), mountBuf.data(), mountBuf.size(), noAccess) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == EBUSY);

    Require(sceFiosArchiveMountSync(nullptr, &archive, guestPsarc.c_str(), mountPoint.c_str(), mountBuf.data(), mountBuf.size(), nullptr) == SCE_FIOS_OK);
    errno = ENOSPC;
    Require(sceFiosFileReadSync(nullptr, (mountPoint + "/item.txt").c_str(), readOnly, 8, 0) == SCE_FIOS_ERROR_BAD_PTR);
    Require(errno == ENOSPC);
    Require(sceFiosArchiveUnmountSync(nullptr, archive) == SCE_FIOS_OK);

    munmap(noAccess, pageSize);
    munmap(readOnly, pageSize);
#endif
}

} // namespace

int main() {
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "anyps5_guest_fios2_archive_test";
    std::filesystem::remove_all(tempRoot);
    std::filesystem::create_directories(tempRoot);
    const std::string guestRoot = "/fios2_archive_test";
    AddPathAlias_nid_no_patch(guestRoot.c_str(), tempRoot.string().c_str());

    Require(sceFiosInitialize(nullptr) == SCE_FIOS_OK);
    TestMountSizingAndBasicReads(tempRoot, guestRoot);
    TestMountOrderAndCaseInsensitive(tempRoot, guestRoot);
    TestCorruptArchives(tempRoot, guestRoot);
    TestGuestPointerSafety(tempRoot, guestRoot);
    sceFiosTerminate();

    RemovePathAlias_nid_no_patch(guestRoot.c_str());
    std::filesystem::remove_all(tempRoot);
    return 0;
}
