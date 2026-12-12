#include "Archive.hpp"
#include "Runtime.hpp"
#include "prx/libSceFios2/include/Api.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "zlib.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Fios {

struct ArchiveEntry {
    std::uint32_t zIndex = 0;
    std::uint64_t uncompressedSize = 0;
    std::uint64_t offset = 0;
};

struct MountedArchive {
    SceFiosFH handle = 0;
    std::uint32_t order = 0;
    std::uint64_t sequence = 0;
    int descriptor = -1;
    std::string mountPath;
    SceFiosStat archiveStat{};
    std::uint32_t compression = 0;
    std::uint32_t blockSize = 0;
    std::uint32_t flags = 0;
    std::uint64_t fileSize = 0;
    std::vector<ArchiveEntry> entries;
    std::vector<std::uint32_t> zLengths;
    std::vector<std::uint64_t> zPrefixSums;
    std::unordered_map<std::string, std::size_t> fileMap;
    std::unordered_map<std::string, std::vector<std::string>> dirMap;

    ~MountedArchive() {
        if (descriptor >= 0) {
            sceKernelClose(descriptor);
            descriptor = -1;
        }
    }
};

namespace {

constexpr std::uint32_t PsarcMagic = 0x50534152u;
constexpr std::uint32_t CompressionZlib = 0x7a6c6962u;
constexpr std::uint32_t CompressionLzma = 0x6c7a6d61u;
constexpr std::size_t PsarcHeaderBytes = 32;
constexpr std::size_t PsarcMinEntryBytes = 30;
constexpr std::uint32_t MaxTocBytes = 64u * 1024u * 1024u;
constexpr std::uint32_t MaxBlockSize = 16u * 1024u * 1024u;
constexpr std::uint32_t MaxOrder = 0x7fu;
constexpr std::uint32_t DefaultMountOrder = 0x40u;
constexpr std::uint32_t FlagIgnoreCase = 1u << 0;
constexpr std::uint64_t MountBufferOverhead = 64;
constexpr std::uint64_t MountBufferAlignment = 64;

struct PsarcHeader {
    std::uint32_t magic = 0;
    std::uint16_t majorVersion = 0;
    std::uint16_t minorVersion = 0;
    std::uint32_t compression = 0;
    std::uint32_t tocLength = 0;
    std::uint32_t tocEntrySize = 0;
    std::uint32_t tocEntries = 0;
    std::uint32_t blockSize = 0;
    std::uint32_t archiveFlags = 0;
};

struct ArchiveTable {
    std::mutex mutex;
    std::vector<std::shared_ptr<MountedArchive>> mounts;
    std::uint64_t nextSequence = 0;
};

ArchiveTable& Archives() {
    static ArchiveTable table;
    return table;
}

std::uint16_t ReadBE16(const std::uint8_t* data) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(data[0]) << 8) | static_cast<std::uint16_t>(data[1]));
}

std::uint32_t ReadBE24(const std::uint8_t* data) {
    return (static_cast<std::uint32_t>(data[0]) << 16) | (static_cast<std::uint32_t>(data[1]) << 8) | static_cast<std::uint32_t>(data[2]);
}

std::uint32_t ReadBE32(const std::uint8_t* data) {
    return (static_cast<std::uint32_t>(data[0]) << 24) | (static_cast<std::uint32_t>(data[1]) << 16) |
           (static_cast<std::uint32_t>(data[2]) << 8) | static_cast<std::uint32_t>(data[3]);
}

std::uint64_t ReadBE40(const std::uint8_t* data) {
    return (static_cast<std::uint64_t>(data[0]) << 32) | (static_cast<std::uint64_t>(data[1]) << 24) |
           (static_cast<std::uint64_t>(data[2]) << 16) | (static_cast<std::uint64_t>(data[3]) << 8) |
           static_cast<std::uint64_t>(data[4]);
}

std::uint64_t AlignUp(std::uint64_t value, std::uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

std::string LowerAscii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
}

std::string NormalizeMountPath(std::string_view path) {
    std::string normalized;
    const bool absolute = !path.empty() && path.front() == '/';
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        const std::string_view part = path.substr(start, end - start);
        if (!part.empty() && part != ".") {
            if (!normalized.empty() || absolute) normalized += '/';
            normalized.append(part.data(), part.size());
        }
        start = end + 1;
    }
    return normalized.empty() && absolute ? "/" : normalized;
}

bool NormalizeEntryPath(std::string_view raw, std::string& out) {
    out.clear();
    std::size_t start = 0;
    while (start <= raw.size()) {
        std::size_t end = start;
        while (end < raw.size() && raw[end] != '/' && raw[end] != '\\') ++end;
        const std::string_view part = raw.substr(start, end - start);
        if (part == "..") return false;
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            out.append(part.data(), part.size());
        }
        start = end + 1;
    }
    return !out.empty();
}

std::int32_t ReadKernelExact(int descriptor, void* destination, std::uint64_t length, std::int64_t offset) {
    std::uint64_t total = 0;
    while (total < length) {
        const std::int64_t count = sceKernelPread(descriptor, static_cast<char*>(destination) + total, length - total, offset + static_cast<std::int64_t>(total));
        if (count < 0) return FromKernelError(count);
        if (count == 0) return SCE_FIOS_ERROR_BAD_ARCHIVE;
        total += static_cast<std::uint64_t>(count);
    }
    return SCE_FIOS_OK;
}

std::size_t ZLengthWidth(std::uint32_t blockSize) {
    if (blockSize <= 0x10000u) return 2;
    if (blockSize <= 0x1000000u) return 3;
    return 4;
}

std::int32_t ParseHeader(const std::uint8_t* raw, std::uint64_t fileSize, PsarcHeader& header) {
    header.magic = ReadBE32(raw + 0);
    header.majorVersion = ReadBE16(raw + 4);
    header.minorVersion = ReadBE16(raw + 6);
    header.compression = ReadBE32(raw + 8);
    header.tocLength = ReadBE32(raw + 12);
    header.tocEntrySize = ReadBE32(raw + 16);
    header.tocEntries = ReadBE32(raw + 20);
    header.blockSize = ReadBE32(raw + 24);
    header.archiveFlags = ReadBE32(raw + 28);

    if (header.magic != PsarcMagic) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    if (header.majorVersion != 1 || header.minorVersion < 3 || header.minorVersion > 4) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    if (header.compression != CompressionZlib && header.compression != CompressionLzma) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    if (header.tocLength < PsarcHeaderBytes || header.tocLength > MaxTocBytes || header.tocLength > fileSize) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    if (header.tocEntrySize < PsarcMinEntryBytes || header.tocEntrySize > header.tocLength) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    if (header.blockSize == 0 || header.blockSize > MaxBlockSize) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    const std::uint64_t entriesBytes = static_cast<std::uint64_t>(header.tocEntries) * static_cast<std::uint64_t>(header.tocEntrySize);
    if (entriesBytes > header.tocLength - PsarcHeaderBytes) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    return SCE_FIOS_OK;
}

SceFiosSize ComputeMountBufferSize(const PsarcHeader& header) {
    return static_cast<SceFiosSize>(AlignUp(static_cast<std::uint64_t>(header.tocLength) + MountBufferOverhead, MountBufferAlignment));
}

std::int32_t OpenAndReadHeader(const std::string& resolvedPath, int& descriptor, SceFiosStat& fileStat, PsarcHeader& header) {
    descriptor = sceKernelOpen(resolvedPath.c_str(), SCE_KERNEL_O_RDONLY, 0);
    if (descriptor < 0) return FromKernelError(descriptor);
    const std::int32_t statError = StatDescriptor(descriptor, fileStat);
    if (statError != SCE_FIOS_OK) {
        sceKernelClose(descriptor);
        descriptor = -1;
        return statError;
    }
    if ((fileStat.statFlags & SCE_FIOS_STAT_DIRECTORY) != 0) {
        sceKernelClose(descriptor);
        descriptor = -1;
        return SCE_FIOS_ERROR_NOT_A_FILE;
    }
    if (fileStat.fileSize < static_cast<SceFiosOffset>(PsarcHeaderBytes)) {
        sceKernelClose(descriptor);
        descriptor = -1;
        return SCE_FIOS_ERROR_BAD_ARCHIVE;
    }
    std::array<std::uint8_t, PsarcHeaderBytes> raw{};
    if (const std::int32_t readError = ReadKernelExact(descriptor, raw.data(), raw.size(), 0); readError != SCE_FIOS_OK) {
        sceKernelClose(descriptor);
        descriptor = -1;
        return readError;
    }
    if (const std::int32_t parseError = ParseHeader(raw.data(), static_cast<std::uint64_t>(fileStat.fileSize), header); parseError != SCE_FIOS_OK) {
        sceKernelClose(descriptor);
        descriptor = -1;
        return parseError;
    }
    return SCE_FIOS_OK;
}

std::int32_t InflateBlock(const std::uint8_t* compressed, std::size_t compressedSize, std::uint8_t* output, std::size_t expectedSize) {
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) return SCE_FIOS_ERROR_DECOMPRESSION;
    stream.next_in = const_cast<Bytef*>(compressed);
    stream.avail_in = static_cast<uInt>(compressedSize);
    stream.next_out = output;
    stream.avail_out = static_cast<uInt>(expectedSize);
    const int status = inflate(&stream, Z_FINISH);
    const std::size_t produced = stream.total_out;
    inflateEnd(&stream);
    if (status != Z_STREAM_END || produced != expectedSize) return SCE_FIOS_ERROR_DECOMPRESSION;
    return SCE_FIOS_OK;
}

std::int32_t ReadEntryToHost(const MountedArchive& archive, const ArchiveEntry& entry, std::uint64_t offset, std::uint64_t length, std::uint8_t* output) {
    if (length == 0 || offset >= entry.uncompressedSize) return SCE_FIOS_OK;
    const std::uint64_t available = std::min(length, entry.uncompressedSize - offset);
    const std::uint64_t blockSize = archive.blockSize;
    const std::uint64_t totalBlocks = (entry.uncompressedSize + blockSize - 1) / blockSize;
    if (entry.zIndex > archive.zLengths.size() || totalBlocks > archive.zLengths.size() - entry.zIndex) {
        return SCE_FIOS_ERROR_BAD_ARCHIVE;
    }

    const std::uint64_t firstBlock = offset / blockSize;
    const std::uint64_t lastBlock = (offset + available - 1) / blockSize;

    const std::uint64_t prefixBytes = archive.zPrefixSums[entry.zIndex + firstBlock] - archive.zPrefixSums[entry.zIndex];
    if (prefixBytes > archive.fileSize || entry.offset > archive.fileSize - prefixBytes) {
        return SCE_FIOS_ERROR_BAD_ARCHIVE;
    }
    std::uint64_t diskOffset = entry.offset + prefixBytes;

    std::vector<std::uint8_t> compressedBuffer;
    std::vector<std::uint8_t> blockBuffer;
    std::uint64_t written = 0;

    for (std::uint64_t block = firstBlock; block <= lastBlock; ++block) {
        const std::uint64_t blockStart = block * blockSize;
        const std::uint64_t expectedUncompressed = std::min(blockSize, entry.uncompressedSize - blockStart);
        const std::uint32_t zSize = archive.zLengths[entry.zIndex + block];
        const bool isUncompressed = (zSize == 0) || (zSize == expectedUncompressed);
        const std::uint64_t diskBytes = zSize == 0 ? expectedUncompressed : zSize;
        if (!isUncompressed && zSize > expectedUncompressed) return SCE_FIOS_ERROR_BAD_ARCHIVE;
        if (diskBytes > archive.fileSize || diskOffset > archive.fileSize - diskBytes) return SCE_FIOS_ERROR_BAD_ARCHIVE;

        const std::uint64_t sliceStart = (block == firstBlock) ? (offset - blockStart) : 0;
        const std::uint64_t sliceLength = std::min(expectedUncompressed - sliceStart, available - written);

        if (isUncompressed) {
            if (const std::int32_t error = ReadKernelExact(archive.descriptor, output + written, sliceLength, static_cast<std::int64_t>(diskOffset + sliceStart)); error != SCE_FIOS_OK) {
                return error;
            }
        } else {
            if (archive.compression != CompressionZlib) return SCE_FIOS_ERROR_DECOMPRESSION;
            compressedBuffer.resize(static_cast<std::size_t>(diskBytes));
            if (const std::int32_t error = ReadKernelExact(archive.descriptor, compressedBuffer.data(), diskBytes, static_cast<std::int64_t>(diskOffset)); error != SCE_FIOS_OK) {
                return error;
            }
            blockBuffer.resize(static_cast<std::size_t>(expectedUncompressed));
            if (const std::int32_t error = InflateBlock(compressedBuffer.data(), compressedBuffer.size(), blockBuffer.data(), blockBuffer.size()); error != SCE_FIOS_OK) {
                return error;
            }
            std::memcpy(output + written, blockBuffer.data() + sliceStart, static_cast<std::size_t>(sliceLength));
        }

        diskOffset += diskBytes;
        written += sliceLength;
    }

    return SCE_FIOS_OK;
}

std::string LookupKey(const MountedArchive& archive, std::string_view relativePath) {
    return (archive.flags & FlagIgnoreCase) != 0 ? LowerAscii(relativePath) : std::string(relativePath);
}

void RegisterDirectoryTree(MountedArchive& archive, std::unordered_map<std::string, std::unordered_set<std::string>>& seenChildren, const std::string& normalizedPath) {
    std::string currentDir;
    std::size_t start = 0;
    while (start < normalizedPath.size()) {
        const std::size_t slash = normalizedPath.find('/', start);
        const bool isLast = (slash == std::string::npos);
        const std::string segment = isLast ? normalizedPath.substr(start) : normalizedPath.substr(start, slash - start);
        const std::string dirKey = LookupKey(archive, currentDir);
        const std::string childKey = LookupKey(archive, segment);
        if (seenChildren[dirKey].insert(childKey).second) {
            archive.dirMap[dirKey].push_back(segment);
        }
        if (isLast) break;
        if (!currentDir.empty()) currentDir += '/';
        currentDir += segment;
        const std::string subKey = LookupKey(archive, currentDir);
        archive.dirMap[subKey];
        start = slash + 1;
    }
}

std::int32_t LoadArchiveToc(MountedArchive& archive, const PsarcHeader& header) {
    const std::size_t bodyLength = header.tocLength - PsarcHeaderBytes;
    std::vector<std::uint8_t> tocBody(bodyLength);
    if (bodyLength != 0) {
        if (const std::int32_t error = ReadKernelExact(archive.descriptor, tocBody.data(), bodyLength, PsarcHeaderBytes); error != SCE_FIOS_OK) {
            return error;
        }
    }

    archive.compression = header.compression;
    archive.blockSize = header.blockSize;
    archive.flags = header.archiveFlags;
    archive.fileSize = static_cast<std::uint64_t>(archive.archiveStat.fileSize);
    archive.entries.resize(header.tocEntries);

    for (std::uint32_t i = 0; i < header.tocEntries; ++i) {
        const std::uint8_t* ptr = tocBody.data() + static_cast<std::size_t>(i) * header.tocEntrySize;
        ArchiveEntry& entry = archive.entries[i];
        entry.zIndex = ReadBE32(ptr + 16);
        entry.uncompressedSize = ReadBE40(ptr + 20);
        entry.offset = ReadBE40(ptr + 25);
        if (entry.offset > archive.fileSize) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    }

    const std::size_t zOffset = static_cast<std::size_t>(header.tocEntries) * header.tocEntrySize;
    const std::size_t zBytes = bodyLength - zOffset;
    const std::size_t zWidth = ZLengthWidth(header.blockSize);
    if (zBytes % zWidth != 0) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    const std::size_t zCount = zBytes / zWidth;
    archive.zLengths.resize(zCount);
    archive.zPrefixSums.resize(zCount + 1);
    archive.zPrefixSums[0] = 0;
    for (std::size_t i = 0; i < zCount; ++i) {
        const std::uint8_t* ptr = tocBody.data() + zOffset + i * zWidth;
        if (zWidth == 2) archive.zLengths[i] = ReadBE16(ptr);
        else if (zWidth == 3) archive.zLengths[i] = ReadBE24(ptr);
        else archive.zLengths[i] = ReadBE32(ptr);
        const std::uint64_t diskBytes = archive.zLengths[i] == 0 ? archive.blockSize : archive.zLengths[i];
        archive.zPrefixSums[i + 1] = archive.zPrefixSums[i] + diskBytes;
    }

    archive.dirMap[""];

    if (header.tocEntries <= 1) return SCE_FIOS_OK;

    const ArchiveEntry& manifestEntry = archive.entries[0];
    if (manifestEntry.uncompressedSize > MaxTocBytes) return SCE_FIOS_ERROR_BAD_ARCHIVE;
    std::string manifest(static_cast<std::size_t>(manifestEntry.uncompressedSize), '\0');
    if (manifestEntry.uncompressedSize != 0) {
        if (const std::int32_t error = ReadEntryToHost(archive, manifestEntry, 0, manifestEntry.uncompressedSize, reinterpret_cast<std::uint8_t*>(manifest.data())); error != SCE_FIOS_OK) {
            return error;
        }
    }

    std::unordered_map<std::string, std::unordered_set<std::string>> seenChildren;
    std::size_t entryIdx = 1;
    std::size_t pos = 0;
    while (pos < manifest.size() && entryIdx < archive.entries.size()) {
        std::size_t end = manifest.find('\n', pos);
        if (end == std::string::npos) end = manifest.size();
        std::size_t lineEnd = end;
        if (lineEnd > pos && manifest[lineEnd - 1] == '\r') --lineEnd;
        const std::string_view line(manifest.data() + pos, lineEnd - pos);
        pos = (end < manifest.size()) ? (end + 1) : manifest.size();
        if (line.empty()) continue;

        std::string normalized;
        if (!NormalizeEntryPath(line, normalized)) return SCE_FIOS_ERROR_BAD_ARCHIVE;

        const ArchiveEntry& entry = archive.entries[entryIdx];
        if (entry.uncompressedSize != 0) {
            const std::uint64_t blocks = (entry.uncompressedSize + archive.blockSize - 1) / archive.blockSize;
            if (entry.zIndex > archive.zLengths.size() || blocks > archive.zLengths.size() - entry.zIndex) {
                return SCE_FIOS_ERROR_BAD_ARCHIVE;
            }
        }

        const std::string key = LookupKey(archive, normalized);
        archive.fileMap[key] = entryIdx;
        RegisterDirectoryTree(archive, seenChildren, normalized);
        ++entryIdx;
    }

    return SCE_FIOS_OK;
}

bool MatchMountRelative(const std::string& normalizedPath, const std::string& mountPath, std::string& relative) {
    if (mountPath == "/") {
        if (normalizedPath == "/") {
            relative.clear();
            return true;
        }
        if (!normalizedPath.empty() && normalizedPath.front() == '/') {
            relative = normalizedPath.substr(1);
            return true;
        }
        return false;
    }
    if (normalizedPath == mountPath) {
        relative.clear();
        return true;
    }
    if (normalizedPath.size() > mountPath.size() && normalizedPath.starts_with(mountPath) && normalizedPath[mountPath.size()] == '/') {
        relative = normalizedPath.substr(mountPath.size() + 1);
        return true;
    }
    return false;
}

SceFiosStat MakeEntryStat(const MountedArchive& archive, std::size_t entryIndex) {
    SceFiosStat stat = archive.archiveStat;
    stat.fileSize = static_cast<SceFiosOffset>(archive.entries[entryIndex].uncompressedSize);
    stat.statFlags = 0;
    stat.mode = 0100444;
    return stat;
}

SceFiosStat MakeDirectoryStat(const MountedArchive& archive) {
    SceFiosStat stat = archive.archiveStat;
    stat.fileSize = 0;
    stat.statFlags = SCE_FIOS_STAT_DIRECTORY;
    stat.mode = 0040555;
    return stat;
}

std::vector<std::shared_ptr<MountedArchive>> SnapshotArchives() {
    const std::lock_guard lock(Archives().mutex);
    return Archives().mounts;
}

void InsertArchiveLocked(std::shared_ptr<MountedArchive> archive) {
    auto& mounts = Archives().mounts;
    archive->sequence = ++Archives().nextSequence;
    mounts.push_back(std::move(archive));
    std::stable_sort(mounts.begin(), mounts.end(), [](const auto& left, const auto& right) {
        if (left->order != right->order) return left->order < right->order;
        return left->sequence < right->sequence;
    });
}

SceFiosOp StartGetMountBufferSize(const SceFiosOpAttr* attr, const char* path, SceFiosSize* outSize, ExecutionPolicy policy) {
    OpInfo info;
    const std::int32_t invalid = CopyPath(path, info.path);
    const std::string target = info.path;
    return Submit(attr, std::move(info), [target, outSize, invalid](Completion& completion) {
        if (invalid != SCE_FIOS_OK) {
            completion.error = invalid;
            return;
        }
        if (outSize != nullptr && !Writable(outSize, sizeof(*outSize))) {
            completion.error = SCE_FIOS_ERROR_BAD_PTR;
            return;
        }
        const std::string resolved = ResolveOverlay(target, 0);
        int descriptor = -1;
        SceFiosStat fileStat{};
        PsarcHeader header{};
        if (const std::int32_t error = OpenAndReadHeader(resolved, descriptor, fileStat, header); error != SCE_FIOS_OK) {
            completion.error = error;
            return;
        }
        sceKernelClose(descriptor);
        const SceFiosSize required = ComputeMountBufferSize(header);
        if (outSize != nullptr && !CopyOut(outSize, &required, sizeof(required))) {
            completion.error = SCE_FIOS_ERROR_BAD_PTR;
            return;
        }
        completion.result = required;
    }, policy);
}

SceFiosOp StartMount(const SceFiosOpAttr* attr, SceFiosFH* outArchive, const char* archivePath, const char* mountPath, const void* buffer, std::uint64_t bufferSize, const void* mountParams, std::uint32_t order, ExecutionPolicy policy) {
    OpInfo info;
    info.buffer = const_cast<void*>(buffer);
    info.request = static_cast<std::int64_t>(bufferSize);
    std::int32_t invalid = SCE_FIOS_OK;
    std::string archiveStr;
    std::string mountStr;
    if (outArchive == nullptr) invalid = SCE_FIOS_ERROR_BAD_PTR;
    else if (order > MaxOrder) invalid = SCE_FIOS_ERROR_BAD_ORDER;
    else if (const std::int32_t err = CopyPath(archivePath, archiveStr); err != SCE_FIOS_OK) invalid = err;
    else if (const std::int32_t err = CopyPath(mountPath, mountStr); err != SCE_FIOS_OK) invalid = err;
    else if (mountParams != nullptr) {
        SceFiosOpenParams copiedParams{};
        if (!CopyIn(&copiedParams, mountParams, sizeof(copiedParams))) invalid = SCE_FIOS_ERROR_BAD_PTR;
    }
    info.path = archiveStr;
    return Submit(attr, std::move(info), [outArchive, archiveStr, mountStr, buffer, bufferSize, order, invalid](Completion& completion) {
        if (invalid != SCE_FIOS_OK) {
            completion.error = invalid;
            return;
        }
        if (!Writable(outArchive, sizeof(*outArchive))) {
            completion.error = SCE_FIOS_ERROR_BAD_PTR;
            return;
        }
        const std::string resolvedArchive = ResolveOverlay(archiveStr, 0);
        int descriptor = -1;
        SceFiosStat fileStat{};
        PsarcHeader header{};
        if (const std::int32_t error = OpenAndReadHeader(resolvedArchive, descriptor, fileStat, header); error != SCE_FIOS_OK) {
            completion.error = error;
            return;
        }

        const SceFiosSize required = ComputeMountBufferSize(header);
        if (buffer == nullptr) {
            sceKernelClose(descriptor);
            completion.result = required;
            completion.error = bufferSize == 0 ? SCE_FIOS_ERROR_BAD_SIZE : SCE_FIOS_ERROR_BAD_PTR;
            return;
        }
        if (bufferSize < static_cast<std::uint64_t>(required)) {
            sceKernelClose(descriptor);
            completion.result = required;
            completion.error = SCE_FIOS_ERROR_BAD_SIZE;
            return;
        }
        if (!Writable(const_cast<void*>(buffer), static_cast<std::size_t>(required))) {
            sceKernelClose(descriptor);
            completion.error = SCE_FIOS_ERROR_BAD_PTR;
            return;
        }

        auto archive = std::make_shared<MountedArchive>();
        archive->descriptor = descriptor;
        archive->order = order;
        archive->mountPath = NormalizeMountPath(mountStr);
        archive->archiveStat = fileStat;

        if (const std::int32_t error = LoadArchiveToc(*archive, header); error != SCE_FIOS_OK) {
            completion.error = error;
            return;
        }

        const SceFiosFH handle = AllocateArchiveHandle();
        if (handle < 0) {
            completion.error = handle;
            return;
        }
        archive->handle = handle;

        {
            const std::lock_guard lock(Archives().mutex);
            InsertArchiveLocked(archive);
        }

        if (!CopyOut(outArchive, &handle, sizeof(handle))) {
            {
                const std::lock_guard lock(Archives().mutex);
                auto& mounts = Archives().mounts;
                mounts.erase(std::remove_if(mounts.begin(), mounts.end(), [handle](const auto& item) { return item->handle == handle; }), mounts.end());
            }
            ReleaseArchiveHandle(handle);
            completion.error = SCE_FIOS_ERROR_BAD_PTR;
            return;
        }
    }, policy);
}

SceFiosOp StartUnmount(const SceFiosOpAttr* attr, SceFiosFH archiveHandle, ExecutionPolicy policy) {
    OpInfo info;
    return Submit(attr, std::move(info), [archiveHandle](Completion& completion) {
        std::shared_ptr<MountedArchive> removed;
        {
            const std::lock_guard lock(Archives().mutex);
            auto& mounts = Archives().mounts;
            const auto found = std::find_if(mounts.begin(), mounts.end(), [archiveHandle](const auto& item) { return item->handle == archiveHandle; });
            if (found != mounts.end()) {
                removed = std::move(*found);
                mounts.erase(found);
            }
        }
        if (!removed) {
            completion.error = SCE_FIOS_ERROR_BAD_FH;
            return;
        }
        ReleaseArchiveHandle(archiveHandle);
    }, policy);
}

} // namespace

ArchiveLookup LookupArchivePath(const std::string& path) {
    ArchiveLookup result{};
    const auto mounts = SnapshotArchives();
    if (mounts.empty()) return result;

    const std::string normalized = NormalizeMountPath(path);

    for (const auto& archive : mounts) {
        std::string relative;
        if (!MatchMountRelative(normalized, archive->mountPath, relative)) continue;
        const std::string key = LookupKey(*archive, relative);
        if (!relative.empty()) {
            const auto fileIt = archive->fileMap.find(key);
            if (fileIt != archive->fileMap.end()) {
                result.found = true;
                result.isDirectory = false;
                result.stat = MakeEntryStat(*archive, fileIt->second);
                auto ref = std::make_shared<ArchiveFileRef>();
                ref->archive = archive;
                ref->entryIndex = fileIt->second;
                result.file = std::move(ref);
                return result;
            }
        }
        if (archive->dirMap.find(key) != archive->dirMap.end()) {
            result.found = true;
            result.isDirectory = true;
            result.stat = MakeDirectoryStat(*archive);
            return result;
        }
    }

    return result;
}

bool ListArchiveDirectory(const std::string& path, const std::vector<std::string>& hostNames, std::vector<std::string>& names) {
    const auto mounts = SnapshotArchives();
    if (mounts.empty()) {
        names.insert(names.end(), hostNames.begin(), hostNames.end());
        return false;
    }

    const std::string normalized = NormalizeMountPath(path);
    bool foundDirectory = false;
    std::unordered_set<std::string> seenExact(names.begin(), names.end());
    std::unordered_set<std::string> seenFolded;

    for (const auto& archive : mounts) {
        std::string relative;
        if (!MatchMountRelative(normalized, archive->mountPath, relative)) continue;
        const std::string key = LookupKey(*archive, relative);
        const auto dirIt = archive->dirMap.find(key);
        if (dirIt == archive->dirMap.end()) continue;
        foundDirectory = true;
        const bool ignoreCase = (archive->flags & FlagIgnoreCase) != 0;
        for (const std::string& child : dirIt->second) {
            std::string folded;
            if (ignoreCase || !seenFolded.empty()) folded = LowerAscii(child);
            const bool shadowedByFolded = !seenFolded.empty() && seenFolded.count(folded) != 0;
            if (!shadowedByFolded && seenExact.insert(child).second) {
                names.push_back(child);
            }
            if (ignoreCase) seenFolded.insert(std::move(folded));
        }
    }

    for (const std::string& hostName : hostNames) {
        const bool shadowedByFolded = !seenFolded.empty() && seenFolded.count(LowerAscii(hostName)) != 0;
        if (!shadowedByFolded && seenExact.insert(hostName).second) {
            names.push_back(hostName);
        }
    }

    return foundDirectory;
}

std::int64_t ReadArchiveFile(const ArchiveFileRef& ref, void* guestBuffer, std::uint64_t length, std::int64_t offset) {
    if (!ref.archive || ref.entryIndex >= ref.archive->entries.size()) return SCE_FIOS_ERROR_BAD_FH;
    if (offset < 0) return SCE_FIOS_ERROR_BAD_OFFSET;
    const ArchiveEntry& entry = ref.archive->entries[ref.entryIndex];
    const auto uOffset = static_cast<std::uint64_t>(offset);
    if (length == 0 || uOffset >= entry.uncompressedSize) return 0;

    const std::uint64_t toRead = std::min(length, entry.uncompressedSize - uOffset);
    constexpr std::uint64_t ChunkCap = 256u * 1024u;
    std::vector<std::uint8_t> staging(static_cast<std::size_t>(std::min(toRead, ChunkCap)));

    std::uint64_t total = 0;
    while (total < toRead) {
        const std::uint64_t chunk = std::min<std::uint64_t>(toRead - total, staging.size());
        if (const std::int32_t error = ReadEntryToHost(*ref.archive, entry, uOffset + total, chunk, staging.data()); error != SCE_FIOS_OK) {
            return total == 0 ? error : static_cast<std::int64_t>(total);
        }
        if (!CopyOut(static_cast<std::uint8_t*>(guestBuffer) + total, staging.data(), static_cast<std::size_t>(chunk))) {
            return total == 0 ? SCE_FIOS_ERROR_BAD_PTR : static_cast<std::int64_t>(total);
        }
        total += chunk;
    }

    return static_cast<std::int64_t>(total);
}

SceFiosStat StatArchiveFile(const ArchiveFileRef& ref) {
    if (!ref.archive || ref.entryIndex >= ref.archive->entries.size()) return SceFiosStat{};
    return MakeEntryStat(*ref.archive, ref.entryIndex);
}

void ClearAllArchives() {
    std::vector<std::shared_ptr<MountedArchive>> cleared;
    {
        const std::lock_guard lock(Archives().mutex);
        cleared.swap(Archives().mounts);
    }
    for (const auto& archive : cleared) {
        ReleaseArchiveHandle(archive->handle);
    }
}

} // namespace Fios

extern "C" {

SceFiosOp APS5_VABI sceFiosArchiveGetMountBufferSize(const SceFiosOpAttr* attr, const char* path, SceFiosSize* outSize) {
    return Fios::StartGetMountBufferSize(attr, path, outSize, Fios::Async);
}

SceFiosSize APS5_VABI sceFiosArchiveGetMountBufferSizeSync(const SceFiosOpAttr* attr, const char* path, SceFiosSize* outSize) {
    return Fios::SyncCount(Fios::StartGetMountBufferSize(attr, path, outSize, Fios::Inline));
}

SceFiosOp APS5_VABI sceFiosArchiveMount(const SceFiosOpAttr* attr, SceFiosFH* outArchive, const char* archivePath, const char* mountPath, const void* buffer, std::uint64_t bufferSize, const void* mountParams) {
    return Fios::StartMount(attr, outArchive, archivePath, mountPath, buffer, bufferSize, mountParams, Fios::DefaultMountOrder, Fios::Async);
}

int APS5_VABI sceFiosArchiveMountSync(const SceFiosOpAttr* attr, SceFiosFH* outArchive, const char* archivePath, const char* mountPath, const void* buffer, std::uint64_t bufferSize, const void* mountParams) {
    return Fios::SyncStatus(Fios::StartMount(attr, outArchive, archivePath, mountPath, buffer, bufferSize, mountParams, Fios::DefaultMountOrder, Fios::Inline));
}

SceFiosOp APS5_VABI sceFiosArchiveMountWithOrder(const SceFiosOpAttr* attr, SceFiosFH* outArchive, const char* archivePath, const char* mountPath, const void* buffer, std::uint64_t bufferSize, const void* mountParams, std::uint32_t order) {
    return Fios::StartMount(attr, outArchive, archivePath, mountPath, buffer, bufferSize, mountParams, order, Fios::Async);
}

int APS5_VABI sceFiosArchiveMountWithOrderSync(const SceFiosOpAttr* attr, SceFiosFH* outArchive, const char* archivePath, const char* mountPath, const void* buffer, std::uint64_t bufferSize, const void* mountParams, std::uint32_t order) {
    return Fios::SyncStatus(Fios::StartMount(attr, outArchive, archivePath, mountPath, buffer, bufferSize, mountParams, order, Fios::Inline));
}

SceFiosOp APS5_VABI sceFiosArchiveUnmount(const SceFiosOpAttr* attr, SceFiosFH archive) {
    return Fios::StartUnmount(attr, archive, Fios::Async);
}

int APS5_VABI sceFiosArchiveUnmountSync(const SceFiosOpAttr* attr, SceFiosFH archive) {
    return Fios::SyncStatus(Fios::StartUnmount(attr, archive, Fios::Inline));
}

}
