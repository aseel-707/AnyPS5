#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libScePfs/Kraken.hpp"
#include "prx/libScePfs/libScePfs.hpp"
#include <algorithm>
#include <array>
#include <vector>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int InvalidArgument = static_cast<int>(0x8a780001);
constexpr int UnsupportedFormat = static_cast<int>(0x8a780002);
constexpr int InvalidTable = static_cast<int>(0x8a780003);
constexpr int UnsupportedLayout = static_cast<int>(0x8a780004);
constexpr int OutOfRange = static_cast<int>(0x8a780005);

constexpr std::uint32_t PfsMagic = 0x43534650;

struct PfsHeader {
    std::uint32_t magic;
    std::uint16_t version;
    std::uint16_t indexCount;
    std::uint8_t reserved8[0xc];
    std::uint32_t blockCount;
    std::uint64_t uncompressedSize;
    std::uint8_t reserved20[8];
    std::uint8_t layoutTag;
    std::uint8_t reserved29[7];
    std::uint64_t tableOffset;
    std::uint8_t reserved38[0x10];
};

static_assert(sizeof(PfsHeader) == 0x48);

struct IndexEntry {
    std::uint64_t words[2];
};

#define Require(value) do { if (!(value)) { std::fprintf(stderr, "Require failed %s:%d\n", __FILE__, __LINE__); std::abort(); } } while (0)

template <typename T>
void Fill(T& object, std::uint8_t value) {
    std::memset(&object, value, sizeof(object));
}

void FillBytes(void* object, std::size_t bytes, std::uint8_t value) {
    std::memset(object, value, bytes);
}

PfsHeader HeaderV2(std::uint32_t blocks, std::uint64_t total, std::uint64_t tableOffset) {
    PfsHeader header{};
    Fill(header, 0xa5);
    header.magic = PfsMagic;
    header.version = 2;
    header.indexCount = 0;
    header.blockCount = blocks;
    header.uncompressedSize = total;
    header.layoutTag = 2;
    header.tableOffset = tableOffset;
    return header;
}

void UncompressedSize() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x200);
    std::uint64_t size = 0;
    Require(scePfsGetUncompressedSize(nullptr, &size) == InvalidArgument);
    Require(scePfsGetUncompressedSize(&header, nullptr) == InvalidArgument);
    header.magic = 0;
    Require(scePfsGetUncompressedSize(&header, &size) == UnsupportedFormat);
    header = HeaderV2(4, 0x80000, 0x200);
    header.version = 4;
    Require(scePfsGetUncompressedSize(&header, &size) == UnsupportedFormat);
    header.version = 2;
    header.layoutTag = 3;
    Require(scePfsGetUncompressedSize(&header, &size) == UnsupportedLayout);
    header.layoutTag = 2;
    Require(scePfsGetUncompressedSize(&header, &size) == 0);
    Require(size == 0x80000);
    header.version = 3;
    header.layoutTag = 7;
    Require(scePfsGetUncompressedSize(&header, &size) == 0);
    Require(size == 0x80000);
}

void WorkBufferSize() {
    Require(scePfsGetWorkBufferSize() == 0xed0d8);
}

void Pread() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x200);
    std::array<std::uint8_t, 0x1000> buffer{};
    std::array<std::uint8_t, 0x200> work{};
    FillBytes(buffer.data(), buffer.size(), 0xa5);
    errno = 71;
    Require(scePfsPread(nullptr, 0x1000, 0, &header, work.data()) == InvalidArgument);
    Require(scePfsPread(nullptr, 0, 0, nullptr, nullptr) == InvalidArgument);
    Require(scePfsPread(buffer.data(), 0, 0xffffffffffffffffULL, nullptr, nullptr) == 0);
    Require(scePfsPread(buffer.data(), 0x1000, 0x1000000000000ULL, &header, work.data()) == InvalidArgument);
    Require(scePfsPread(buffer.data(), 0x1000, 0, nullptr, work.data()) == InvalidArgument);
    Require(scePfsPread(buffer.data(), 0x1000, 0, &header, nullptr) == InvalidArgument);
    header.magic = 0;
    Require(scePfsPread(buffer.data(), 0x1000, 0, &header, work.data()) == UnsupportedFormat);
    header = HeaderV2(4, 0x80000, 0x200);
    Require(scePfsPread(buffer.data(), 0x2000, 0x7f000, &header, work.data()) == OutOfRange);
    Require(scePfsPread(buffer.data(), 0x1000, 0x90000, &header, work.data()) == OutOfRange);
    Require(scePfsPread(buffer.data(), 0xfffffffffffff000ULL, 0x1000, &header, work.data()) == OutOfRange);
    Require(errno == 71);
    for (std::uint8_t byte : buffer) Require(byte == 0xa5);
}

void StoredReads(std::uint16_t version, bool shortBlocks) {
    constexpr std::uint64_t half = 0x20000;
    std::array<std::uint64_t, 5> ends{0, 2 * half, 4 * half, 6 * half, 8 * half};
    if (shortBlocks && version == 2) ends.back() -= half;
    if (shortBlocks && version == 3) ends = {0, half, half + 1, 3 * half + 1, 4 * half + 6};
    const auto dataSize = ends.back();
    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;
    std::vector<std::uint8_t> image(dataOffset + dataSize);
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    const auto put = [&](std::size_t offset, const auto& value) {
        std::memcpy(image.data() + offset, &value, sizeof(value));
    };
    PfsHeader header{};
    header.magic = PfsMagic;
    header.version = version;
    header.blockCount = static_cast<std::uint32_t>(dataSize / half);
    header.uncompressedSize = dataSize;
    header.layoutTag = 2;
    header.tableOffset = tableOffset;
    if (version == 2) {
        for (unsigned i = 0; i <= header.blockCount; ++i) put(tableOffset + i * 8, dataOffset + i * half);
    } else {
        header.indexCount = 2;
        put(sizeof(header), IndexEntry{{(tableOffset << 16) | 3, 5ULL << 20}});
        put(sizeof(header) + sizeof(IndexEntry), IndexEntry{{(dataOffset << 16) | 7, dataSize << 16}});
        for (unsigned i = 0; i <= 4; ++i) {
            const auto start = ends[i];
            const auto firstSizeMinusOne = i == 4 ? 0 : std::min(ends[i + 1] - start, half) - 1;
            put(tableOffset + i * sizeof(IndexEntry), IndexEntry{{start | (1ULL << 51) | (1ULL << 55), start | (firstSizeMinusOne << 44)}});
        }
    }
    put(0, header);
    auto* data = image.data() + dataOffset;
    for (std::uint64_t i = 0; i < dataSize; ++i) data[i] = static_cast<std::uint8_t>(i * 13 + (i >> 8) * 901 + 7);

    struct Read { unsigned block; std::uint64_t offset, count; };
    const Read reads[] = {{0, 0, ends[1]}, {0, 3, 128}, {1, ends[1], 192},
                          {2, ends[2] - 5, 20}, {1, 0, ends[2]}, {3, ends[3], ends[4] - ends[3]}};
    for (const auto& read : reads) {
        std::array<std::uint64_t, 6> command{};
        Require(scePfsGetSingleBlockReadCommand(image.data(), image.data() + tableOffset, read.block, command.data()) == 0);
        std::vector<std::uint8_t> actual(read.count + 2, 0xb5);
        Require(scePfsPreadDecompressBlock(image.data() + command[1], actual.data() + 1, command.data(), read.count, read.offset, work.data()) == 0);
        const auto blockStart = ends[read.block];
        for (std::size_t i = 0; i < read.count; ++i) {
            const auto position = read.offset + i;
            Require(actual[i + 1] == (position >= blockStart && position < ends[read.block + 1] ? data[position] : 0xb5));
        }
        Require(actual.front() == 0xb5 && actual.back() == 0xb5);
        std::fill(actual.begin(), actual.end(), 0xb5);
        Require(scePfsPread(actual.data() + 1, read.count, read.offset, image.data(), work.data()) == 0);
        Require(std::memcmp(actual.data() + 1, data + read.offset, read.count) == 0);
        Require(actual.front() == 0xb5 && actual.back() == 0xb5);
    }
    if (version == 3) {
        std::array<std::uint64_t, 2> tableCommand{};
        Require(scePfsGetBlockTableReadCommand(image.data(), tableCommand.data()) == 0);
        Require(tableCommand[0] == 5 * sizeof(IndexEntry));
        const auto first = ends[2] - 1;
        std::vector<std::uint8_t> throughLast(dataSize - first);
        Require(scePfsPread(throughLast.data(), throughLast.size(), first, image.data(), work.data()) == 0);
        Require(std::memcmp(throughLast.data(), data + first, throughLast.size()) == 0);
        const auto regionIndex = sizeof(header) + sizeof(IndexEntry);
        put(regionIndex, IndexEntry{{(dataOffset << 16) | 7, (dataSize - 1) << 16}});
        std::uint8_t byte = 0xb5;
        Require(scePfsPread(&byte, 1, ends[3], image.data(), work.data()) == InvalidTable);
        Require(byte == 0xb5);
        put(regionIndex, IndexEntry{{(dataOffset << 16) | 7, dataSize << 16}});
        auto extended = header;
        ++extended.uncompressedSize;
        put(0, extended);
        std::array<std::uint8_t, 2> atEnd{};
        Require(scePfsPread(atEnd.data(), 2, dataSize - 1, image.data(), work.data()) == InvalidTable);
        put(0, header);
    }
    if (version == 2 && shortBlocks) {
        std::array<std::uint64_t, 6> command{};
        Require(scePfsGetSingleBlockReadCommand(image.data(), image.data() + tableOffset, 3, command.data()) == 0);
        std::array<std::uint8_t, 3> output{0xb5, 0xb5, 0xb5};
        const auto* last = image.data() + command[1];
        Require(scePfsPreadDecompressBlock(last, output.data(), command.data(), 3, dataSize - 1, work.data()) == 0);
        Require((output == std::array<std::uint8_t, 3>{data[dataSize - 1], 0xb5, 0xb5}));
        const auto saved = output;
        Require(scePfsPreadDecompressBlock(last, output.data(), command.data(), 1, dataSize, work.data()) == OutOfRange);
        Require(scePfsPreadDecompressBlock(last, output.data(), command.data(), 1, dataSize + 1, work.data()) == OutOfRange);
        Require(output == saved);
    }
}

void HeaderReadCommand() {
    std::array<std::uint64_t, 8> command{};
    FillBytes(command.data(), command.size() * 8, 0xa5);
    Require(scePfsGetHeaderReadCommand(nullptr) == InvalidArgument);
    Require(scePfsGetHeaderReadCommand(command.data()) == 0);
    Require(command[0] == 0x1000);
    for (std::size_t i = 1; i < 6; ++i) Require(command[i] == 0);
    Require(command[6] == 0xa5a5a5a5a5a5a5a5ULL);
    Require(command[7] == 0xa5a5a5a5a5a5a5a5ULL);
}

void BlockTableReadCommand() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x2000);
    std::array<std::uint64_t, 6> command{};
    FillBytes(command.data(), sizeof(command), 0xa5);
    Require(scePfsGetBlockTableReadCommand(nullptr, command.data()) == InvalidArgument);
    Require(scePfsGetBlockTableReadCommand(&header, nullptr) == InvalidArgument);
    header.version = 4;
    Require(scePfsGetBlockTableReadCommand(&header, command.data()) == UnsupportedFormat);
    header.version = 2;
    header.layoutTag = 3;
    Require(scePfsGetBlockTableReadCommand(&header, command.data()) == UnsupportedLayout);
    header.layoutTag = 2;
    Require(scePfsGetBlockTableReadCommand(&header, command.data()) == 0);
    Require(command[0] == (4 + 1) * 8);
    Require(command[1] == 0x2000);
    Require(command[2] == 0xa5a5a5a5a5a5a5a5ULL);
    header.version = 3;
    header.indexCount = 0;
    Require(scePfsGetBlockTableReadCommand(&header, command.data()) == InvalidTable);
}

void BlockTableReadCommandV3() {
    struct Image {
        PfsHeader header;
        IndexEntry entries[3];
    } image{};
    FillBytes(&image, sizeof(image), 0xa5);
    image.header = HeaderV2(0, 0x80000, 0);
    image.header.version = 3;
    image.header.indexCount = 3;
    image.entries[0].words[0] = 1;
    image.entries[1].words[0] = (0x4500ULL << 0x10) | 3;
    image.entries[1].words[1] = 0x2300ULL << 0x10;
    image.entries[2].words[0] = 7;
    std::array<std::uint64_t, 6> command{};
    Require(scePfsGetBlockTableReadCommand(&image, command.data()) == 0);
    Require(command[0] == 0x2300);
    Require(command[1] == 0x4500);
    image.entries[1].words[0] = 5;
    Require(scePfsGetBlockTableReadCommand(&image, command.data()) == InvalidTable);
}

void PreadBlockRangeV2() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x200);
    std::uint64_t table[5] = {0, 0x20000, 0x40000, 0x60000, 0x80000};
    std::uint32_t first = 0xaa, last = 0xaa;
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 0);
    Require(scePfsGetPreadBlockRange(0x1000, 0x30000, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 0);
    Require(scePfsGetPreadBlockRange(0x2000, 0x3f000, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 1);
    Require(scePfsGetPreadBlockRange(0x40000, 0x40000, &first, &last, &header, table) == 0);
    Require(first == 1 && last == 1);
    Require(scePfsGetPreadBlockRange(0x1, 0x7ffff, &first, &last, &header, table) == 0);
    Require(first == 1 && last == 1);
    Require(scePfsGetPreadBlockRange(0x80000, 0, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 1);
    Require(scePfsGetPreadBlockRange(0x80001, 0, &first, &last, &header, table) == OutOfRange);
    Require(scePfsGetPreadBlockRange(0x1000, 0x80000, &first, &last, &header, table) == OutOfRange);
    Require(scePfsGetPreadBlockRange(0x40001, 0x40000, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0xffffffffffffffffULL;
    Require(scePfsGetPreadBlockRange(2, 0xfffffffffffffffeULL, &first, &last, &header, table) == OutOfRange);
    Require(scePfsGetPreadBlockRange(0x40000, 0xfffffffffffe0000ULL, &first, &last, &header, table) == OutOfRange);
    Require(scePfsGetPreadBlockRange(0, 0xffffffffffffffffULL, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0x10000000000000ULL;
    Require(scePfsGetPreadBlockRange(0x10000000000000ULL, 0, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0x4000000000000ULL;
    Require(scePfsGetPreadBlockRange(0x4000000000000ULL, 0, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 0xffffffff);
    Require(scePfsGetPreadBlockRange(0, 0x4000000000000ULL, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0x3fffffffc0000ULL;
    Require(scePfsGetPreadBlockRange(0, 0x3fffffffc0000ULL, &first, &last, &header, table) == 0);
    Require(first == 0xffffffff && last == 0xfffffffe);
    header.uncompressedSize = 0x80000;
    Require(scePfsGetPreadBlockRange(0x1000, 0, nullptr, &last, &header, table) == InvalidArgument);
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, nullptr, &header, table) == InvalidArgument);
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, nullptr, table) == InvalidArgument);
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &header, nullptr) == InvalidArgument);
    header.version = 4;
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &header, table) == UnsupportedFormat);
    header.version = 2;
    header.layoutTag = 3;
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &header, table) == UnsupportedLayout);
}

void PreadBlockRangeV3() {
    PfsHeader header = HeaderV2(0, 0x80000, 0);
    header.version = 3;
    IndexEntry table[4]{};
    table[0].words[1] = 0;
    table[1].words[1] = 0x20000;
    table[2].words[1] = 0x40000;
    table[3].words[1] = 0x60000;
    std::uint32_t first = 0xaa, last = 0xaa;
    Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 0);
    Require(scePfsGetPreadBlockRange(0x1000, 0x20000, &first, &last, &header, table) == 0);
    Require(first == 1 && last == 1);
    Require(scePfsGetPreadBlockRange(0x30001, 0x1ffff, &first, &last, &header, table) == 0);
    Require(first == 0 && last == 2);
    Require(scePfsGetPreadBlockRange(0x80001, 0, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0xffffffffffffffffULL;
    Require(scePfsGetPreadBlockRange(2, 0xfffffffffffffffeULL, &first, &last, &header, table) == OutOfRange);
    Require(scePfsGetPreadBlockRange(0x40000, 0xfffffffffffe0000ULL, &first, &last, &header, table) == OutOfRange);
    header.uncompressedSize = 0x10000000000000ULL;
    Require(scePfsGetPreadBlockRange(0x10000000000000ULL, 0, &first, &last, &header, table) == OutOfRange);
}

void SingleBlockReadCommandV2() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x200);
    std::uint64_t table[8] = {0, 0x18000, 0x20000, 0x38000, 0x40000, 0x58000, 0x60000, 0x78000};
    std::array<std::uint64_t, 6> command{};
    FillBytes(command.data(), sizeof(command), 0xa5);
    Require(scePfsGetSingleBlockReadCommand(nullptr, table, 0, command.data()) == InvalidArgument);
    Require(scePfsGetSingleBlockReadCommand(&header, nullptr, 0, command.data()) == InvalidArgument);
    Require(scePfsGetSingleBlockReadCommand(&header, table, 0, nullptr) == InvalidArgument);
    Require(scePfsGetSingleBlockReadCommand(&header, table, -1, command.data()) == OutOfRange);
    Require(scePfsGetSingleBlockReadCommand(&header, table, 4, command.data()) == OutOfRange);
    header.layoutTag = 3;
    Require(scePfsGetSingleBlockReadCommand(&header, table, 0, command.data()) == UnsupportedLayout);
    header.layoutTag = 2;
    Require(scePfsGetSingleBlockReadCommand(&header, table, 1, command.data()) == 0);
    Require(command[0] == 0x40000 - 0x20000);
    Require(command[1] == 0x20000);
    Require(command[2] == 0x38000 - 0x20000);
    Require(command[3] == 0x20000);
    Require(command[4] == 0x38000);
    Require(command[5] == 1);
    Require(scePfsGetSingleBlockReadCommand(&header, table, 3, command.data()) == 0);
    Require(command[0] == 0x78000 - 0x60000);
    Require(command[1] == 0x60000);
    Require(command[5] == 3);
}

void SingleBlockReadCommandV3() {
    struct Image {
        PfsHeader header;
        IndexEntry entries[2];
    } image{};
    FillBytes(&image, sizeof(image), 0xa5);
    image.header = HeaderV2(0, 0x80000, 0);
    image.header.version = 3;
    image.header.indexCount = 2;
    image.entries[0].words[0] = (0x9000ULL << 0x10) | 3;
    image.entries[0].words[1] = 5ULL << 0x14;
    image.entries[1].words[0] = (0x60000ULL << 0x10) | 7;
    IndexEntry table[4]{};
    table[0].words[0] = 0x100;
    table[0].words[1] = 0x200;
    table[1].words[0] = 0x140;
    table[1].words[1] = 0x2a0;
    std::array<std::uint64_t, 6> command{};
    Require(scePfsGetSingleBlockReadCommand(&image, table, -1, command.data()) == OutOfRange);
    Require(scePfsGetSingleBlockReadCommand(&image, table, 0, command.data()) == 0);
    Require(command[0] == 0x140 - 0x100);
    Require(command[1] == 0x60000 + 0x100);
    Require(command[2] == ((0x2a0 - 0x200) | 0x8000000000000000ULL));
    Require(command[3] == 0x100);
    Require(command[4] == 0x200);
    Require(command[5] == 0);
    Require(scePfsGetSingleBlockReadCommand(&image, table, 4, command.data()) == OutOfRange);
    image.entries[0].words[0] = 9;
    Require(scePfsGetSingleBlockReadCommand(&image, table, 0, command.data()) == InvalidTable);
}

void Validate() {
    PfsHeader header = HeaderV2(4, 0x80000, 0x200);
    Require(scePfsValidate(nullptr, 2) == InvalidArgument);
    Require(scePfsValidate(nullptr, 0) == InvalidArgument);
    Require(scePfsValidate(&header, 0) == 0);
    Require(scePfsValidate(&header, 3) == InvalidArgument);
    Require(scePfsValidate(&header, -1) == InvalidArgument);
    header.magic = 0;
    Require(scePfsValidate(&header, 1) == UnsupportedFormat);
    header = HeaderV2(4, 0x80000, 0x200);
    header.layoutTag = 3;
    Require(scePfsValidate(&header, 1) == UnsupportedLayout);
    header.layoutTag = 2;
    Require(scePfsValidate(&header, 1) == 0);
}

void ValidateV2Table() {
    std::array<std::uint8_t, 0x200 + 8 * 5> image{};
    FillBytes(image.data(), image.size(), 0xa5);
    auto* header = reinterpret_cast<PfsHeader*>(image.data());
    *header = HeaderV2(4, 0x80000, 0x200);
    auto* entries = reinterpret_cast<std::uint64_t*>(image.data() + 0x200);
    entries[0] = 0;
    entries[1] = 0x20000;
    entries[2] = 0x40000;
    entries[3] = 0x60000;
    entries[4] = 0x80000;
    Require(scePfsValidate(header, 2) == 0);
    entries[2] = 0x60001;
    Require(scePfsValidate(header, 2) == InvalidTable);
    entries[2] = 0x40000;
    entries[3] = 0x80001;
    Require(scePfsValidate(header, 2) == InvalidTable);
    entries[3] = 0x60000;
    header->blockCount = 0;
    Require(scePfsValidate(header, 2) == 0);
}

void ValidateV3() {
    struct Image {
        PfsHeader header;
        IndexEntry index[2];
        IndexEntry table[4];
    } image{};
    FillBytes(&image, sizeof(image), 0xa5);
    image.header = HeaderV2(0, 0x100000, 0);
    image.header.version = 3;
    image.header.indexCount = 2;
    image.index[0].words[0] = (0x68ULL << 0x10) | 3;
    image.index[0].words[1] = 4ULL << 0x14;
    image.index[1].words[0] = 7;
    image.index[1].words[1] = 0x90000ULL << 0x10;
    for (int i = 0; i < 4; ++i) {
        image.table[i].words[0] = i * 0x30000;
        image.table[i].words[1] = static_cast<std::uint64_t>(i) * 0x30000 | (0x1ffffULL << 0x2c);
    }
    Require(scePfsValidate(&image, 2) == 0);
    image.table[2].words[0] = 0x30000 + 0x40001;
    Require(scePfsValidate(&image, 2) == InvalidTable);
    image.index[0].words[1] = 0x80000000ULL << 0x14;
    Require(scePfsValidate(&image, 2) == InvalidTable);
    for (const std::uint64_t bound : {0x80000001ULL, 0xffffffffULL, 0ULL, 1ULL}) {
        image.index[0].words[1] = bound << 0x14;
        Require(scePfsValidate(&image, 2) == 0);
    }
    image.index[0].words[1] = 4ULL << 0x14;
    image.table[2].words[0] = 0x60000;
    image.header.indexCount = 1;
    Require(scePfsValidate(&image, 2) == UnsupportedFormat);
    image.header.indexCount = 0;
    Require(scePfsValidate(&image, 2) == UnsupportedFormat);
}

void AppendBe16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void AppendBe24(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void AppendBe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void AppendVarint(std::vector<std::uint8_t>& out, std::uint32_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<std::uint8_t>((value & 0x7fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

std::uint32_t TestCrc24(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return (~crc) & 0xffffffu;
}

std::vector<std::uint8_t> EncodeEntropyRaw(const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out;
    if (size < 0x1000) {
        out.push_back(static_cast<std::uint8_t>(0x80u | ((size >> 8) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>(size & 0xffu));
    } else {
        out.push_back(static_cast<std::uint8_t>((size >> 16) & 0x0fu));
        out.push_back(static_cast<std::uint8_t>((size >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(size & 0xffu));
    }
    out.insert(out.end(), data, data + size);
    return out;
}

std::vector<std::uint8_t> EncodeEntropyRle(std::size_t size, std::uint8_t value) {
    std::vector<std::uint8_t> out;
    if (size < 0x1000) {
        out.push_back(static_cast<std::uint8_t>(0x80u | (5u << 4) | ((size >> 8) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>(size & 0xffu));
    } else {
        out.push_back(static_cast<std::uint8_t>((5u << 4) | ((size >> 16) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>((size >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(size & 0xffu));
    }
    out.push_back(value);
    return out;
}

std::vector<std::uint8_t> EncodeEntropyFixed2BitHuff(const std::uint8_t* data, std::size_t size,
                                                     const std::array<std::uint8_t, 4>& alphabet,
                                                     bool threeStream, bool forceLongForm = false) {
    Require(size > 0);
    std::array<std::uint8_t, 256> symToCode{};
    symToCode.fill(0xff);
    for (std::uint8_t i = 0; i < 4; ++i) symToCode[alphabet[i]] = i;

    auto packBits = [&](const std::uint8_t* ptr, std::size_t count, bool reverseBytes) {
        std::vector<std::uint8_t> packed;
        std::uint8_t cur = 0;
        unsigned bits = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint8_t code = symToCode[ptr[i]];
            Require(code != 0xff);
            cur = static_cast<std::uint8_t>((cur << 2) | code);
            bits += 2;
            if (bits == 8) {
                packed.push_back(cur);
                cur = 0;
                bits = 0;
            }
        }
        if (bits != 0) packed.push_back(static_cast<std::uint8_t>(cur << (8 - bits)));
        if (reverseBytes) std::reverse(packed.begin(), packed.end());
        return packed;
    };

    std::vector<std::uint8_t> body;
    std::uint8_t hdrCur = 0;
    unsigned hdrBits = 0;
    auto pushHdrBits = [&](std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            const std::uint8_t bit = static_cast<std::uint8_t>((value >> (count - 1 - i)) & 1u);
            hdrCur = static_cast<std::uint8_t>((hdrCur << 1) | bit);
            ++hdrBits;
            if (hdrBits == 8) {
                body.push_back(hdrCur);
                hdrCur = 0;
                hdrBits = 0;
            }
        }
    };
    pushHdrBits(0, 1);
    pushHdrBits(0, 1);
    pushHdrBits(4, 8);
    for (std::uint8_t sym : alphabet) {
        pushHdrBits(sym, 8);
        pushHdrBits(2, 4);
    }
    if (hdrBits != 0) body.push_back(static_cast<std::uint8_t>(hdrCur << (8 - hdrBits)));

    if (!threeStream) {
        const auto s = packBits(data, size, false);
        body.insert(body.end(), s.begin(), s.end());
    } else {
        const std::size_t n0 = size / 3;
        const std::size_t n1 = (size - n0) / 2;
        const std::size_t n2 = size - n0 - n1;
        const auto s0 = packBits(data, n0, false);
        const auto s1 = packBits(data + n0, n1, true);
        const auto s2 = packBits(data + n0 + n1, n2, false);
        AppendBe16(body, static_cast<std::uint16_t>(s0.size()));
        AppendBe16(body, static_cast<std::uint16_t>(s1.size()));
        body.insert(body.end(), s0.begin(), s0.end());
        body.insert(body.end(), s1.begin(), s1.end());
        body.insert(body.end(), s2.begin(), s2.end());
    }

    const unsigned type = threeStream ? 2u : 1u;
    const bool useShortForm = !forceLongForm && size <= 1024 && body.size() <= 1023;
    std::vector<std::uint8_t> out;
    if (useShortForm) {
        const std::uint32_t v = (static_cast<std::uint32_t>(size - 1) << 10) | static_cast<std::uint32_t>(body.size());
        out.push_back(static_cast<std::uint8_t>(0x80u | (type << 4) | ((v >> 16) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    } else {
        const std::uint32_t decodedMinus1 = static_cast<std::uint32_t>(size - 1);
        const std::uint32_t word = ((decodedMinus1 & 0x3fffu) << 18) | static_cast<std::uint32_t>(body.size());
        out.push_back(static_cast<std::uint8_t>((type << 4) | ((decodedMinus1 >> 14) & 0x0fu)));
        AppendBe32(out, word);
    }
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<std::uint8_t> EncodeEntropyMultiArray(std::size_t totalSize, const std::vector<std::vector<std::uint8_t>>& parts) {
    std::vector<std::uint8_t> out;
    if (totalSize < 0x1000) {
        out.push_back(static_cast<std::uint8_t>(0x80u | (6u << 4) | ((totalSize >> 8) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>(totalSize & 0xffu));
    } else {
        out.push_back(static_cast<std::uint8_t>((6u << 4) | ((totalSize >> 16) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>((totalSize >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(totalSize & 0xffu));
    }
    out.push_back(static_cast<std::uint8_t>(parts.size()));
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}

void AppendNormalQuantum(std::vector<std::uint8_t>& stream, const std::vector<std::uint8_t>& payload, bool useChecksums) {
    Require(!payload.empty());
    AppendBe24(stream, static_cast<std::uint32_t>(payload.size() - 1));
    if (useChecksums) AppendBe24(stream, TestCrc24(payload.data(), payload.size()));
    stream.insert(stream.end(), payload.begin(), payload.end());
}

void AppendSubChunk(std::vector<std::uint8_t>& quantumPayload, const std::vector<std::uint8_t>& subPayload, unsigned flags) {
    Require(!subPayload.empty());
    const std::uint32_t hdr = (flags << 18) | static_cast<std::uint32_t>(subPayload.size() - 1);
    AppendBe24(quantumPayload, hdr);
    quantumPayload.insert(quantumPayload.end(), subPayload.begin(), subPayload.end());
}

std::vector<std::uint8_t> EncodeBareNewLz(const std::vector<std::uint8_t>& lits,
                                          const std::vector<std::uint8_t>& cmds,
                                          const std::vector<std::uint8_t>& offs,
                                          const std::vector<std::uint8_t>& extras) {
    std::vector<std::uint8_t> payload;
    const auto litEnc = EncodeEntropyRaw(lits.data(), lits.size());
    const auto cmdEnc = EncodeEntropyRaw(cmds.data(), cmds.size());
    const auto offsEnc = EncodeEntropyRaw(offs.data(), offs.size());
    payload.insert(payload.end(), litEnc.begin(), litEnc.end());
    payload.insert(payload.end(), cmdEnc.begin(), cmdEnc.end());
    payload.insert(payload.end(), offsEnc.begin(), offsEnc.end());
    payload.insert(payload.end(), extras.begin(), extras.end());
    return payload;
}

std::vector<std::uint8_t> WrapFramedSubChunk(const std::vector<std::uint8_t>& subPayload, unsigned subFlags,
                                             bool restart, bool useChecksums) {
    std::vector<std::uint8_t> quantumPayload;
    AppendSubChunk(quantumPayload, subPayload, subFlags);
    std::vector<std::uint8_t> stream;
    stream.push_back(restart ? 0xcc : 0x8c);
    stream.push_back(useChecksums ? 0x86 : 0x06);
    AppendNormalQuantum(stream, quantumPayload, useChecksums);
    return stream;
}

std::vector<std::uint8_t> MakeKrakenRichHalf(std::vector<std::uint8_t>& expectedOut, bool useChecksums) {
    constexpr std::size_t half = 0x20000;
    expectedOut.assign(half, 0);
    const std::array<std::uint8_t, 4> alphabet{'A', 'B', 'C', 'D'};
    for (std::size_t i = 0; i < 0x10000; ++i) expectedOut[i] = alphabet[(i * 7 + (i >> 3)) & 3u];
    for (std::size_t i = 0; i < 0x8000; ++i) expectedOut[0x10000 + i] = alphabet[(i * 11 + 1) & 3u];
    std::memset(expectedOut.data() + 0x18000, 0x33, 0x4000);
    std::memset(expectedOut.data() + 0x1c000, 0x77, 0x4000);

    const auto p0 = EncodeEntropyFixed2BitHuff(expectedOut.data(), 0x10000, alphabet, false);
    const auto p1 = EncodeEntropyFixed2BitHuff(expectedOut.data() + 0x10000, 0x8000, alphabet, true);
    const auto p2 = EncodeEntropyRle(0x4000, 0x33);
    const auto p3 = EncodeEntropyRle(0x4000, 0x77);
    const auto multi = EncodeEntropyMultiArray(half, {p0, p1, p2, p3});
    const auto stream = WrapFramedSubChunk(multi, 2u, true, useChecksums);
    Require(stream.size() < half);
    return stream;
}

std::vector<std::uint8_t> MakeKrakenLzHalf(std::vector<std::uint8_t>& expectedOut, bool useChecksums) {
    constexpr std::size_t half = 0x20000;
    expectedOut.assign(half, 0);
    std::vector<std::uint8_t> lits{'H', 'e', 'l', 'l', 'o', ' ', 'P', 'F', 'S', '!'};
    std::vector<std::uint8_t> cmds;
    std::vector<std::uint8_t> offs;
    std::vector<std::uint8_t> extras;
    cmds.push_back(static_cast<std::uint8_t>((3u << 6) | (15u << 2) | 3u));
    AppendVarint(extras, static_cast<std::uint32_t>(lits.size() - 3));
    const std::size_t match1 = half - lits.size() - 20;
    AppendVarint(extras, static_cast<std::uint32_t>(match1 - 17));
    offs.push_back(0);
    extras.push_back(static_cast<std::uint8_t>(lits.size() - 1));
    cmds.push_back(static_cast<std::uint8_t>((0u << 6) | (15u << 2) | 0u));
    AppendVarint(extras, 20u - 17u);
    for (std::size_t i = 0; i < lits.size(); ++i) expectedOut[i] = lits[i];
    for (std::size_t i = 0; i < match1; ++i) expectedOut[lits.size() + i] = expectedOut[i];
    for (std::size_t i = 0; i < 20; ++i) expectedOut[lits.size() + match1 + i] = expectedOut[match1 + i];

    const auto lz = EncodeBareNewLz(lits, cmds, offs, extras);
    const auto stream = WrapFramedSubChunk(lz, 0u, true, useChecksums);
    Require(stream.size() < half);
    return stream;
}

std::vector<std::uint8_t> MakeKrakenSingleMemsetStream(std::uint8_t fill, bool specialForm = false) {
    std::vector<std::uint8_t> stream;
    stream.push_back(0xcc);
    stream.push_back(0x06);
    if (specialForm) {
        AppendBe24(stream, (1u << 18) | 0x3ffffu);
        stream.push_back(fill);
    } else {
        AppendNormalQuantum(stream, std::vector<std::uint8_t>{fill}, false);
    }
    return stream;
}

void CompressedReadsV2() {
    constexpr std::uint64_t half = 0x20000;
    std::vector<std::uint8_t> h0Exp;
    const auto h0Enc = MakeKrakenRichHalf(h0Exp, true);
    std::vector<std::uint8_t> h1Exp(half);
    for (std::size_t i = 0; i < half; ++i) h1Exp[i] = static_cast<std::uint8_t>(i * 17 + 3);
    std::vector<std::uint8_t> h2Exp(half);
    for (std::size_t i = 0; i < half; ++i) h2Exp[i] = static_cast<std::uint8_t>(i * 29 + 11);
    std::vector<std::uint8_t> h3Exp;
    const auto h3Enc = MakeKrakenLzHalf(h3Exp, false);
    std::vector<std::uint8_t> h4Exp(half, 0x42);
    const auto h4Enc = MakeKrakenSingleMemsetStream(0x42, true);

    std::vector<std::uint8_t> expected;
    expected.insert(expected.end(), h0Exp.begin(), h0Exp.end());
    expected.insert(expected.end(), h1Exp.begin(), h1Exp.end());
    expected.insert(expected.end(), h2Exp.begin(), h2Exp.end());
    expected.insert(expected.end(), h3Exp.begin(), h3Exp.end());
    expected.insert(expected.end(), h4Exp.begin(), h4Exp.end());

    const std::array<const std::vector<std::uint8_t>*, 5> halves{&h0Enc, &h1Exp, &h2Exp, &h3Enc, &h4Enc};
    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;
    std::vector<std::uint8_t> image(dataOffset);
    std::array<std::uint64_t, 6> offsets{};
    std::uint64_t cursor = dataOffset;
    for (std::size_t i = 0; i < halves.size(); ++i) {
        offsets[i] = cursor;
        image.insert(image.end(), halves[i]->begin(), halves[i]->end());
        cursor += halves[i]->size();
    }
    offsets[5] = cursor;

    PfsHeader header = HeaderV2(5, expected.size(), tableOffset);
    std::memcpy(image.data(), &header, sizeof(header));
    std::memcpy(image.data() + tableOffset, offsets.data(), sizeof(offsets));

    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    std::vector<std::uint8_t> actual(expected.size() + 2, 0xb5);
    Require(scePfsPread(actual.data() + 1, expected.size(), 0, image.data(), work.data()) == 0);
    Require(std::memcmp(actual.data() + 1, expected.data(), expected.size()) == 0);
    Require(actual.front() == 0xb5 && actual.back() == 0xb5);

    struct Slice { std::uint64_t offset, count; };
    const Slice slices[] = {
        {0, 128},
        {half - 19, 64},
        {2 * half - 37, 111},
        {4 * half - 5, 25},
        {4 * half + 100, half - 100},
    };
    for (const auto& s : slices) {
        std::vector<std::uint8_t> buf(s.count + 2, 0xb5);
        Require(scePfsPread(buf.data() + 1, s.count, s.offset, image.data(), work.data()) == 0);
        Require(std::memcmp(buf.data() + 1, expected.data() + s.offset, s.count) == 0);
        Require(buf.front() == 0xb5 && buf.back() == 0xb5);
    }

    std::array<std::uint64_t, 6> cmd{};
    Require(scePfsGetSingleBlockReadCommand(image.data(), image.data() + tableOffset, 2, cmd.data()) == 0);
    std::array<std::uint8_t, 4> out{0xb5, 0xb5, 0xb5, 0xb5};
    const auto* lastSrc = image.data() + cmd[1];
    Require(scePfsPreadDecompressBlock(lastSrc, out.data(), cmd.data(), 2, 5 * half - 1, work.data()) == 0);
    Require((out == std::array<std::uint8_t, 4>{0x42, 0xb5, 0xb5, 0xb5}));
    Require(scePfsPreadDecompressBlock(lastSrc, out.data(), cmd.data(), 1, 5 * half, work.data()) == OutOfRange);
    Require(scePfsPreadDecompressBlock(lastSrc, out.data(), cmd.data(), 0, 4 * half + 10, work.data()) == 0);
}

void CompressedReadsV3() {
    constexpr std::uint64_t half = 0x20000;
    const std::array<std::uint8_t, 4> alphabet{'A', 'B', 'C', 'D'};
    std::vector<std::uint8_t> b0h0Exp(half);
    for (std::size_t i = 0; i < half; ++i) b0h0Exp[i] = alphabet[(i * 7 + (i >> 3)) & 3u];
    const auto b0h0Enc = EncodeEntropyFixed2BitHuff(b0h0Exp.data(), half, alphabet, true);

    std::vector<std::uint8_t> b0h1Exp(half);
    for (std::size_t i = 0; i < half; ++i) {
        const std::uint8_t prev = i < 8 ? b0h0Exp[half - 8 + i] : b0h1Exp[i - 8];
        b0h1Exp[i] = static_cast<std::uint8_t>(prev + 5u);
    }
    std::vector<std::uint8_t> b0h1Enc;
    {
        const auto litEnc = EncodeEntropyRle(half, 5u);
        const auto cmdEnc = EncodeEntropyRaw(nullptr, 0);
        const auto offsEnc = EncodeEntropyRaw(nullptr, 0);
        b0h1Enc.insert(b0h1Enc.end(), litEnc.begin(), litEnc.end());
        b0h1Enc.insert(b0h1Enc.end(), cmdEnc.begin(), cmdEnc.end());
        b0h1Enc.insert(b0h1Enc.end(), offsEnc.begin(), offsEnc.end());
    }

    std::vector<std::uint8_t> b1h0Exp(half);
    for (std::size_t i = 0; i < half; ++i) b1h0Exp[i] = static_cast<std::uint8_t>(i * 19 + 5);
    std::vector<std::uint8_t> b1h1Exp(123, 0x6d);
    const auto b1h1Enc = EncodeEntropyRle(123, 0x6d);

    const std::vector<std::uint8_t> b2h0Enc{0x20, 0x07, 0xfc, 0x00, 0x03, 0x00, 0x50, 0x40};
    const std::vector<std::uint8_t> b2h0Exp(512, 'A');

    std::vector<std::uint8_t> b3h0Exp(half, 0x2a);
    const auto b3h0Enc = EncodeEntropyRle(half, 0x2a);
    std::vector<std::uint8_t> b3h1Exp(77);
    for (std::size_t i = 0; i < 77; ++i) b3h1Exp[i] = static_cast<std::uint8_t>(0xa0 + i);

    std::vector<std::uint8_t> expected;
    expected.insert(expected.end(), b0h0Exp.begin(), b0h0Exp.end());
    expected.insert(expected.end(), b0h1Exp.begin(), b0h1Exp.end());
    expected.insert(expected.end(), b1h0Exp.begin(), b1h0Exp.end());
    expected.insert(expected.end(), b1h1Exp.begin(), b1h1Exp.end());
    expected.insert(expected.end(), b2h0Exp.begin(), b2h0Exp.end());
    expected.insert(expected.end(), b3h0Exp.begin(), b3h0Exp.end());
    expected.insert(expected.end(), b3h1Exp.begin(), b3h1Exp.end());

    struct BlockSpec {
        const std::vector<std::uint8_t>* firstEnc;
        const std::vector<std::uint8_t>* secondEnc;
        std::uint64_t logicalSize;
        unsigned firstFlags;
        unsigned secondFlags;
    };
    const std::array<BlockSpec, 4> specs{{
        {&b0h0Enc, &b0h1Enc, 2 * half, 2u, 1u},
        {&b1h0Exp, &b1h1Enc, half + 123, 8u, 2u},
        {&b2h0Enc, nullptr, 512, 2u, 0u},
        {&b3h0Enc, &b3h1Exp, half + 77, 2u, 8u},
    }};

    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;
    std::vector<std::uint8_t> image(dataOffset);
    std::array<IndexEntry, 5> table{};
    std::uint64_t phys = 0;
    std::uint64_t logPos = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const auto& s = specs[i];
        const std::uint64_t w0 = phys |
            (static_cast<std::uint64_t>(s.firstFlags) << 48) |
            (static_cast<std::uint64_t>(s.secondFlags) << 52);
        const std::uint64_t firstSizeMinusOne = s.firstEnc->size() - 1;
        table[i] = IndexEntry{{w0, logPos | (firstSizeMinusOne << 44)}};
        image.insert(image.end(), s.firstEnc->begin(), s.firstEnc->end());
        phys += s.firstEnc->size();
        if (s.secondEnc) {
            image.insert(image.end(), s.secondEnc->begin(), s.secondEnc->end());
            phys += s.secondEnc->size();
        }
        logPos += s.logicalSize;
    }
    table[4] = IndexEntry{{phys, logPos}};

    PfsHeader header{};
    header.magic = PfsMagic;
    header.version = 3;
    header.indexCount = 2;
    header.uncompressedSize = logPos;
    std::memcpy(image.data(), &header, sizeof(header));
    const IndexEntry idx0{{(tableOffset << 16) | 3, 5ULL << 20}};
    const IndexEntry idx1{{(dataOffset << 16) | 7, phys << 16}};
    std::memcpy(image.data() + sizeof(header), &idx0, sizeof(idx0));
    std::memcpy(image.data() + sizeof(header) + sizeof(idx0), &idx1, sizeof(idx1));
    std::memcpy(image.data() + tableOffset, table.data(), sizeof(table));

    Require(scePfsValidate(image.data(), 2) == 0);

    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    std::vector<std::uint8_t> actual(expected.size() + 2, 0xb5);
    Require(scePfsPread(actual.data() + 1, expected.size(), 0, image.data(), work.data()) == 0);
    Require(std::memcmp(actual.data() + 1, expected.data(), expected.size()) == 0);
    Require(actual.front() == 0xb5 && actual.back() == 0xb5);

    const std::uint64_t crossOffset = 2 * half + half + 100;
    const std::uint64_t crossLen = 600;
    std::vector<std::uint8_t> cross(crossLen + 2, 0xb5);
    Require(scePfsPread(cross.data() + 1, crossLen, crossOffset, image.data(), work.data()) == 0);
    Require(std::memcmp(cross.data() + 1, expected.data() + crossOffset, crossLen) == 0);
    Require(cross.front() == 0xb5 && cross.back() == 0xb5);
}

void V3BareEntropyAndFiveByteHeader() {
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    const std::vector<std::uint8_t> singleSym512A{0x20, 0x07, 0xfc, 0x00, 0x03, 0x00, 0x50, 0x40};
    std::array<std::uint64_t, 6> cmd{
        singleSym512A.size(), 0, 512ULL | 0x8000000000000000ULL,
        2ULL << 48, (singleSym512A.size() - 1) << 44, 0};
    std::vector<std::uint8_t> dst(512, 0);
    Require(scePfsPreadDecompressBlock(singleSym512A.data(), dst.data(), cmd.data(), 512, 0, work.data()) == 0);
    for (std::uint8_t b : dst) Require(b == 'A');

    const std::array<std::uint8_t, 4> alphabet{'W', 'X', 'Y', 'Z'};
    std::vector<std::uint8_t> sample(257);
    for (std::size_t i = 0; i < sample.size(); ++i) sample[i] = alphabet[(i * 3 + 1) & 3u];
    for (bool threeStream : {false, true}) {
        for (bool forceLong : {false, true}) {
            const auto enc = EncodeEntropyFixed2BitHuff(sample.data(), sample.size(), alphabet, threeStream, forceLong);
            Require(((enc[0] & 0x80u) != 0) == !forceLong);
            std::array<std::uint64_t, 6> huffCmd{
                enc.size(), 0, static_cast<std::uint64_t>(sample.size()) | 0x8000000000000000ULL,
                2ULL << 48, (enc.size() - 1) << 44, 0};
            std::vector<std::uint8_t> out(sample.size(), 0);
            Require(scePfsPreadDecompressBlock(enc.data(), out.data(), huffCmd.data(), sample.size(), 0, work.data()) == 0);
            Require(out == sample);
        }
    }
}

void CrossHalfMatchHistory() {
    constexpr std::uint64_t half = 0x20000;
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());

    std::vector<std::uint8_t> firstHalf(half, 0x10);
    const std::array<std::uint8_t, 8> tail{'M', 'A', 'T', 'C', 'H', '0', '1', '2'};
    std::memcpy(firstHalf.data() + half - 8, tail.data(), 8);

    std::vector<std::uint8_t> secondLits(64);
    for (std::size_t i = 0; i < secondLits.size(); ++i) secondLits[i] = static_cast<std::uint8_t>(0x30 + i);
    std::vector<std::uint8_t> secondCmds{static_cast<std::uint8_t>((0u << 6) | (6u << 2) | 0u)};
    const auto bareSecond = EncodeBareNewLz(secondLits, secondCmds, {}, {});

    {
        std::vector<std::uint8_t> payload;
        payload.insert(payload.end(), firstHalf.begin(), firstHalf.end());
        payload.insert(payload.end(), bareSecond.begin(), bareSecond.end());

        std::array<std::uint64_t, 6> continueCmd{
            payload.size(), 0, (half + 72) | 0x8000000000000000ULL,
            (8ULL << 48) | (0ULL << 52), (half - 1) << 44, 0};
        std::vector<std::uint8_t> out(72, 0);
        Require(scePfsPreadDecompressBlock(payload.data(), out.data(), continueCmd.data(), 72, half, work.data()) == 0);
        Require(std::memcmp(out.data(), tail.data(), 8) == 0);
        Require(std::memcmp(out.data() + 8, secondLits.data(), 64) == 0);

        std::array<std::uint64_t, 6> restartCmd = continueCmd;
        restartCmd[3] = (8ULL << 48) | (4ULL << 52);
        Require(scePfsPreadDecompressBlock(payload.data(), out.data(), restartCmd.data(), 72, half, work.data()) == InvalidTable);
    }

    {
        std::vector<std::uint8_t> bareSecondFull;
        {
            const auto litEnc = EncodeEntropyRle(half - 8, 0x5a);
            const auto cmdEnc = EncodeEntropyRaw(secondCmds.data(), secondCmds.size());
            const auto offsEnc = EncodeEntropyRaw(nullptr, 0);
            bareSecondFull.insert(bareSecondFull.end(), litEnc.begin(), litEnc.end());
            bareSecondFull.insert(bareSecondFull.end(), cmdEnc.begin(), cmdEnc.end());
            bareSecondFull.insert(bareSecondFull.end(), offsEnc.begin(), offsEnc.end());
        }
        const auto framedContinue = WrapFramedSubChunk(bareSecondFull, 0u, false, false);
        const auto framedRestart = WrapFramedSubChunk(bareSecondFull, 0u, true, false);

        std::vector<std::uint8_t> contBlock;
        contBlock.insert(contBlock.end(), firstHalf.begin(), firstHalf.end());
        contBlock.insert(contBlock.end(), framedContinue.begin(), framedContinue.end());
        std::array<std::uint64_t, 6> contCmd{contBlock.size(), 0, half, 0, 0, 0};
        std::vector<std::uint8_t> out(16, 0);
        Require(scePfsPreadDecompressBlock(contBlock.data(), out.data(), contCmd.data(), 16, half, work.data()) == 0);
        Require(std::memcmp(out.data(), tail.data(), 8) == 0);
        for (std::size_t i = 8; i < 16; ++i) Require(out[i] == 0x5a);

        std::vector<std::uint8_t> restBlock;
        restBlock.insert(restBlock.end(), firstHalf.begin(), firstHalf.end());
        restBlock.insert(restBlock.end(), framedRestart.begin(), framedRestart.end());
        std::array<std::uint64_t, 6> restCmd{restBlock.size(), 0, half, 0, 0, 0};
        Require(scePfsPreadDecompressBlock(restBlock.data(), out.data(), restCmd.data(), 16, half, work.data()) == InvalidTable);
    }

    {
        std::vector<std::uint8_t> wholeMatchContinue{0x8c, 0x06};
        AppendBe24(wholeMatchContinue, 0x03ffffu);
        AppendVarint(wholeMatchContinue, static_cast<std::uint32_t>(half));

        std::vector<std::uint8_t> wholeMatchRestart{0xcc, 0x06};
        AppendBe24(wholeMatchRestart, 0x03ffffu);
        AppendVarint(wholeMatchRestart, static_cast<std::uint32_t>(half));

        std::vector<std::uint8_t> contBlock;
        contBlock.insert(contBlock.end(), firstHalf.begin(), firstHalf.end());
        contBlock.insert(contBlock.end(), wholeMatchContinue.begin(), wholeMatchContinue.end());
        std::array<std::uint64_t, 6> contCmd{contBlock.size(), 0, half, 0, 0, 0};
        std::vector<std::uint8_t> out(8, 0);
        Require(scePfsPreadDecompressBlock(contBlock.data(), out.data(), contCmd.data(), 8, 2 * half - 8, work.data()) == 0);
        Require(std::memcmp(out.data(), tail.data(), 8) == 0);

        std::vector<std::uint8_t> restBlock;
        restBlock.insert(restBlock.end(), firstHalf.begin(), firstHalf.end());
        restBlock.insert(restBlock.end(), wholeMatchRestart.begin(), wholeMatchRestart.end());
        std::array<std::uint64_t, 6> restCmd{restBlock.size(), 0, half, 0, 0, 0};
        Require(scePfsPreadDecompressBlock(restBlock.data(), out.data(), restCmd.data(), 8, 2 * half - 8, work.data()) == InvalidTable);
    }
}

void Framed256KiBQuanta() {
    constexpr std::size_t full = 0x40000;
    constexpr std::size_t half = 0x20000;
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());

    {
        const auto memsetHalf = MakeKrakenSingleMemsetStream(0x6b, true);
        std::array<std::uint64_t, 6> cmd{memsetHalf.size(), 0, memsetHalf.size(), 0, 0, 0};
        std::vector<std::uint8_t> out(half, 0);
        Require(scePfsPreadDecompressBlock(memsetHalf.data(), out.data(), cmd.data(), half, 0, work.data()) == 0);
        for (std::uint8_t b : out) Require(b == 0x6b);
    }

    {
        const auto memset256 = MakeKrakenSingleMemsetStream(0x9d, true);
        std::vector<std::uint8_t> out(full, 0);
        Require(KrakenDecompress(memset256.data(), memset256.size(), out.data(), 0, full, 0) == KrakenStatus::Ok);
        for (std::uint8_t b : out) Require(b == 0x9d);
    }

    {
        std::vector<std::uint8_t> uncompressed256;
        uncompressed256.push_back(0xec);
        uncompressed256.push_back(0x06);
        std::vector<std::uint8_t> expected(full);
        for (std::size_t i = 0; i < full; ++i) expected[i] = static_cast<std::uint8_t>((i * 23 + (i >> 8)) & 0xffu);
        uncompressed256.insert(uncompressed256.end(), expected.begin(), expected.end());
        std::vector<std::uint8_t> out(full, 0);
        Require(KrakenDecompress(uncompressed256.data(), uncompressed256.size(), out.data(), 0, full, 0) == KrakenStatus::Ok);
        Require(out == expected);
    }

    {
        constexpr std::size_t storedLen = 0x30000;
        std::vector<std::uint8_t> storedQuantum;
        storedQuantum.push_back(0xcc);
        storedQuantum.push_back(0x06);
        std::vector<std::uint8_t> expected(storedLen);
        for (std::size_t i = 0; i < storedLen; ++i) expected[i] = static_cast<std::uint8_t>((i * 31 + (i >> 7)) & 0xffu);
        AppendNormalQuantum(storedQuantum, expected, false);
        std::vector<std::uint8_t> out(storedLen, 0);
        Require(KrakenDecompress(storedQuantum.data(), storedQuantum.size(), out.data(), 0, storedLen, 0) == KrakenStatus::Ok);
        Require(out == expected);
    }

    {
        std::vector<std::uint8_t> sub0Exp(half, 0x3c);
        const auto sub0Payload = EncodeEntropyRle(half, 0x3c);

        std::vector<std::uint8_t> sub1Cmds{static_cast<std::uint8_t>((0u << 6) | (6u << 2) | 0u)};
        std::vector<std::uint8_t> sub1Payload;
        {
            const auto litEnc = EncodeEntropyRle(half - 8, 0x7e);
            const auto cmdEnc = EncodeEntropyRaw(sub1Cmds.data(), sub1Cmds.size());
            const auto offsEnc = EncodeEntropyRaw(nullptr, 0);
            sub1Payload.insert(sub1Payload.end(), litEnc.begin(), litEnc.end());
            sub1Payload.insert(sub1Payload.end(), cmdEnc.begin(), cmdEnc.end());
            sub1Payload.insert(sub1Payload.end(), offsEnc.begin(), offsEnc.end());
        }

        std::vector<std::uint8_t> quantumPayload;
        AppendSubChunk(quantumPayload, sub0Payload, 2u);
        AppendSubChunk(quantumPayload, sub1Payload, 0u);

        std::vector<std::uint8_t> stream;
        stream.push_back(0xcc);
        stream.push_back(0x86);
        AppendNormalQuantum(stream, quantumPayload, true);

        std::vector<std::uint8_t> out(full, 0);
        Require(KrakenDecompress(stream.data(), stream.size(), out.data(), 0, full, 0) == KrakenStatus::Ok);
        for (std::size_t i = 0; i < half + 8; ++i) Require(out[i] == 0x3c);
        for (std::size_t i = half + 8; i < full; ++i) Require(out[i] == 0x7e);
    }
}

void TrailingZeroLiteralCommandRejected() {
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    std::vector<std::uint8_t> dst(16, 0);

    {
        std::vector<std::uint8_t> lits{'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};
        std::vector<std::uint8_t> cmds{
            static_cast<std::uint8_t>((3u << 6) | (6u << 2) | 3u),
            0x00,
        };
        std::vector<std::uint8_t> offs{0};
        std::vector<std::uint8_t> extras;
        AppendVarint(extras, 5);
        extras.push_back(7);
        const auto badLz = EncodeBareNewLz(lits, cmds, offs, extras);
        std::array<std::uint64_t, 6> cmd{
            badLz.size(), 0, 16ULL | 0x8000000000000000ULL,
            0ULL, (badLz.size() - 1) << 44, 0};
        Require(scePfsPreadDecompressBlock(badLz.data(), dst.data(), cmd.data(), 16, 0, work.data()) == InvalidTable);
    }

    {
        std::vector<std::uint8_t> lits(16, 'Z');
        std::vector<std::uint8_t> cmds{0x03, 0x00};
        std::vector<std::uint8_t> extras;
        AppendVarint(extras, 13);
        const auto badLz = EncodeBareNewLz(lits, cmds, {}, extras);
        std::array<std::uint64_t, 6> cmd{
            badLz.size(), 0, 16ULL | 0x8000000000000000ULL,
            0ULL, (badLz.size() - 1) << 44, 0};
        Require(scePfsPreadDecompressBlock(badLz.data(), dst.data(), cmd.data(), 16, 0, work.data()) == InvalidTable);
    }
}

void DecompressErrorsAndFaults() {
    constexpr std::uint64_t half = 0x20000;
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    std::array<std::uint8_t, 64> dst{};
    std::vector<std::uint8_t> validCompressed = MakeKrakenSingleMemsetStream(0x11, false);
    std::array<std::uint64_t, 6> cmd{validCompressed.size(), 0, validCompressed.size(), 0, 0, 0};

    Require(scePfsPreadDecompressBlock(nullptr, dst.data(), cmd.data(), 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), nullptr, cmd.data(), 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), nullptr, 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), cmd.data(), 16, 0, nullptr) == InvalidArgument);

    void* bad = reinterpret_cast<void*>(std::uintptr_t{0x10});
    errno = 73;
    Require(scePfsPreadDecompressBlock(bad, dst.data(), cmd.data(), 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), bad, cmd.data(), 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), bad, 16, 0, work.data()) == InvalidArgument);
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), cmd.data(), 16, 0, bad) == InvalidArgument);
    Require(errno == 73);

    std::array<std::uint64_t, 6> shuffledCmd{
        validCompressed.size(), 0, half | 0x8000000000000000ULL,
        1ULL << 44, (validCompressed.size() - 1) << 44, 0};
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), shuffledCmd.data(), 16, 0, work.data()) == UnsupportedLayout);

    std::vector<std::uint8_t> badCodec = validCompressed;
    badCodec[1] = 0x0a;
    Require(scePfsPreadDecompressBlock(badCodec.data(), dst.data(), cmd.data(), 16, 0, work.data()) == UnsupportedFormat);

    std::vector<std::uint8_t> badMagic = validCompressed;
    badMagic[0] = 0x00;
    Require(scePfsPreadDecompressBlock(badMagic.data(), dst.data(), cmd.data(), 16, 0, work.data()) == InvalidTable);

    std::vector<std::uint8_t> truncated(validCompressed.begin(), validCompressed.end() - 1);
    std::array<std::uint64_t, 6> truncCmd{truncated.size(), 0, truncated.size(), 0, 0, 0};
    Require(scePfsPreadDecompressBlock(truncated.data(), dst.data(), truncCmd.data(), 16, 0, work.data()) == InvalidTable);

    std::vector<std::uint8_t> withCrc;
    withCrc.push_back(0xcc);
    withCrc.push_back(0x86);
    AppendNormalQuantum(withCrc, std::vector<std::uint8_t>{0x22}, true);
    withCrc[5] ^= 0x01;
    std::array<std::uint64_t, 6> crcCmd{withCrc.size(), 0, withCrc.size(), 0, 0, 0};
    Require(scePfsPreadDecompressBlock(withCrc.data(), dst.data(), crcCmd.data(), 16, 0, work.data()) == InvalidTable);

    std::array<std::uint64_t, 6> zeroExtentCmd{16, 0, 0, 0, 0, 0};
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), zeroExtentCmd.data(), 16, 0, work.data()) == InvalidTable);

    std::array<std::uint64_t, 6> smallEncodedCmd{8, 0, 16, 0, 0, 0};
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), smallEncodedCmd.data(), 16, 0, work.data()) == InvalidTable);

    std::array<std::uint64_t, 6> zeroLenV3{16, 0, 0x8000000000000000ULL, 0, 0, 0};
    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), zeroLenV3.data(), 0, 0, work.data()) == InvalidTable);

    Require(scePfsPreadDecompressBlock(validCompressed.data(), dst.data(), cmd.data(), 16, UINT64_MAX - 4, work.data()) == OutOfRange);
}

}

int main() {
    UncompressedSize();
    WorkBufferSize();
    Pread();
    for (bool shortBlocks : {false, true}) {
        StoredReads(2, shortBlocks);
        StoredReads(3, shortBlocks);
    }
    CompressedReadsV2();
    CompressedReadsV3();
    V3BareEntropyAndFiveByteHeader();
    CrossHalfMatchHistory();
    Framed256KiBQuanta();
    TrailingZeroLiteralCommandRejected();
    DecompressErrorsAndFaults();
    HeaderReadCommand();
    BlockTableReadCommand();
    BlockTableReadCommandV3();
    PreadBlockRangeV2();
    PreadBlockRangeV3();
    SingleBlockReadCommandV2();
    SingleBlockReadCommandV3();
    Validate();
    ValidateV2Table();
    ValidateV3();
    {
        PfsHeader header = HeaderV2(4, 0x80000, 0x200);
        PfsHeader headerV3 = HeaderV2(0, 0x80000, 0);
        headerV3.version = 3;
        std::uint64_t table[5] = {0, 0x20000, 0x40000, 0x60000, 0x80000};
        std::array<std::uint64_t, 6> command{};
        std::array<std::uint8_t, 0x100> buffer{};
        std::array<std::uint8_t, 0x100> work{};
        std::uint64_t size = 0;
        std::uint32_t first = 0;
        std::uint32_t last = 0;
        void* bad = reinterpret_cast<void*>(std::uintptr_t{0x10});
        errno = 71;
        Require(scePfsGetHeaderReadCommand(bad) == InvalidArgument);
        Require(scePfsGetBlockTableReadCommand(bad, command.data()) == InvalidArgument);
        Require(scePfsGetBlockTableReadCommand(&header, bad) == InvalidArgument);
        Require(scePfsGetSingleBlockReadCommand(bad, table, 0, command.data()) == InvalidArgument);
        Require(scePfsGetSingleBlockReadCommand(&header, bad, 0, command.data()) == InvalidArgument);
        Require(scePfsGetSingleBlockReadCommand(&header, table, 0, bad) == InvalidArgument);
        Require(scePfsGetUncompressedSize(bad, &size) == InvalidArgument);
        Require(scePfsGetUncompressedSize(&header, reinterpret_cast<std::uint64_t*>(bad)) == InvalidArgument);
        Require(scePfsGetPreadBlockRange(0x1000, 0, reinterpret_cast<std::uint32_t*>(bad), &last, &header, table) == InvalidArgument);
        Require(scePfsGetPreadBlockRange(0x1000, 0, &first, reinterpret_cast<std::uint32_t*>(bad), &header, table) == InvalidArgument);
        Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, bad, table) == InvalidArgument);
        Require(scePfsGetPreadBlockRange(0x1000, 0, &first, &last, &headerV3, bad) == InvalidArgument);
        Require(scePfsPread(buffer.data(), 0x100, 0, bad, work.data()) == InvalidArgument);
        Require(scePfsValidate(bad, 1) == InvalidArgument);
        Require(scePfsValidate(bad, 2) == InvalidArgument);
        Require(errno == 71);
    }
    return 0;
}
