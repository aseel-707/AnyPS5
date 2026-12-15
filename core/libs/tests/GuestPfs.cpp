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


void AppendBe24(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void AppendLe16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void AppendLe24(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
}

struct TestBitWriterMsb {
    std::vector<std::uint8_t> bytes;
    std::uint8_t cur = 0;
    unsigned bits = 0;

    void Put(std::uint32_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            cur = static_cast<std::uint8_t>((cur << 1) | ((v >> (n - 1u - i)) & 1u));
            if (++bits == 8u) {
                bytes.push_back(cur);
                cur = 0;
                bits = 0;
            }
        }
    }

    void Flush() {
        if (bits != 0u) {
            bytes.push_back(static_cast<std::uint8_t>(cur << (8u - bits)));
            cur = 0;
            bits = 0;
        }
    }
};

struct TestBitWriterLsb {
    std::vector<std::uint8_t> bytes;
    std::uint8_t cur = 0;
    unsigned bits = 0;

    void Put(std::uint32_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            cur = static_cast<std::uint8_t>(cur | (((v >> i) & 1u) << bits));
            if (++bits == 8u) {
                bytes.push_back(cur);
                cur = 0;
                bits = 0;
            }
        }
    }

    void Flush() {
        if (bits != 0u) {
            bytes.push_back(cur);
            cur = 0;
            bits = 0;
        }
    }
};

std::uint32_t ReverseTestBits(std::uint32_t v, unsigned n) {
    std::uint32_t r = 0;
    for (unsigned i = 0; i < n; ++i) r = (r << 1) | ((v >> i) & 1u);
    return r;
}

std::vector<std::uint8_t> FrameKrakenQuantum(const std::vector<std::uint8_t>& payload, bool restart = true) {
    std::vector<std::uint8_t> out;
    out.push_back(restart ? 0x8cu : 0x0cu);
    out.push_back(0x06u);
    AppendBe24(out, static_cast<std::uint32_t>(payload.size() - 1u));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

std::vector<std::uint8_t> MarkNewLzSubchunk(std::uint8_t mode, const std::vector<std::uint8_t>& body) {
    const std::uint32_t hdr = 0x800000u |
        ((static_cast<std::uint32_t>(mode) & 0xfu) << 19) |
        (static_cast<std::uint32_t>(body.size()) & 0x7ffffu);
    std::vector<std::uint8_t> out;
    AppendBe24(out, hdr);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<std::uint8_t> RawEntropyShortOrLong(const std::vector<std::uint8_t>& data, bool forceLong = false) {
    std::vector<std::uint8_t> out;
    if (!forceLong && data.size() < 0x1000u) {
        out.push_back(static_cast<std::uint8_t>(0x80u | ((data.size() >> 8) & 0x0fu)));
        out.push_back(static_cast<std::uint8_t>(data.size() & 0xffu));
    } else {
        out.push_back(static_cast<std::uint8_t>((data.size() >> 16) & 0x0fu));
        out.push_back(static_cast<std::uint8_t>((data.size() >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(data.size() & 0xffu));
    }
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

std::vector<std::uint8_t> LongEntropyFrame(std::uint8_t type, std::size_t decodedLen,
                                           const std::vector<std::uint8_t>& body) {
    const std::uint32_t dm1 = static_cast<std::uint32_t>(decodedLen - 1u);
    const std::uint32_t w = ((dm1 & 0x3fffu) << 18) | static_cast<std::uint32_t>(body.size());
    std::vector<std::uint8_t> out;
    out.push_back(static_cast<std::uint8_t>((type << 4) | ((dm1 >> 14) & 0x0fu)));
    out.push_back(static_cast<std::uint8_t>((w >> 24) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((w >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((w >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(w & 0xffu));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<std::uint8_t> PackHuff3Streams(const std::uint8_t* data, std::size_t n,
                                           const std::uint8_t* symCode, const std::uint8_t* symLen) {
    TestBitWriterLsb s0;
    TestBitWriterLsb s1;
    TestBitWriterLsb s2;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t s = data[i];
        const std::uint32_t c = ReverseTestBits(symCode[s], symLen[s]);
        if (i % 3u == 0u) s0.Put(c, symLen[s]);
        else if (i % 3u == 1u) s1.Put(c, symLen[s]);
        else s2.Put(c, symLen[s]);
    }
    s0.Flush();
    s1.Flush();
    s2.Flush();
    std::reverse(s1.bytes.begin(), s1.bytes.end());
    std::vector<std::uint8_t> out;
    AppendLe16(out, static_cast<std::uint16_t>(s0.bytes.size()));
    out.insert(out.end(), s0.bytes.begin(), s0.bytes.end());
    out.insert(out.end(), s2.bytes.begin(), s2.bytes.end());
    out.insert(out.end(), s1.bytes.begin(), s1.bytes.end());
    return out;
}

std::vector<std::uint8_t> BuildSparseHuffman(const std::vector<std::uint8_t>& data,
                                             const std::vector<std::uint8_t>& syms,
                                             unsigned codeLen, bool sixStream) {
    const unsigned codelenBits = codeLen == 1u ? 0u : 1u;
    TestBitWriterMsb hdr;
    hdr.Put(0u, 1u);
    hdr.Put(0u, 1u);
    hdr.Put(static_cast<std::uint32_t>(syms.size()), 8u);
    hdr.Put(codelenBits, 3u);
    std::array<std::uint8_t, 256> symCode{};
    std::array<std::uint8_t, 256> symLen{};
    for (std::size_t i = 0; i < syms.size(); ++i) {
        hdr.Put(syms[i], 8u);
        if (codelenBits > 0u) hdr.Put(codeLen - 1u, codelenBits);
        symCode[syms[i]] = static_cast<std::uint8_t>(i);
        symLen[syms[i]] = static_cast<std::uint8_t>(codeLen);
    }
    hdr.Flush();
    std::vector<std::uint8_t> body = hdr.bytes;
    if (!sixStream) {
        const auto streams = PackHuff3Streams(data.data(), data.size(), symCode.data(), symLen.data());
        body.insert(body.end(), streams.begin(), streams.end());
        return LongEntropyFrame(2u, data.size(), body);
    }
    const std::size_t half = (data.size() + 1u) >> 1;
    const auto left = PackHuff3Streams(data.data(), half, symCode.data(), symLen.data());
    const auto right = PackHuff3Streams(data.data() + half, data.size() - half, symCode.data(), symLen.data());
    AppendLe24(body, static_cast<std::uint32_t>(left.size()));
    body.insert(body.end(), left.begin(), left.end());
    body.insert(body.end(), right.begin(), right.end());
    return LongEntropyFrame(4u, data.size(), body);
}

std::vector<std::uint8_t> BuildNewLzBody(const std::vector<std::uint8_t>& seed8,
                                         const std::vector<std::uint8_t>& lits,
                                         const std::vector<std::uint8_t>& cmds,
                                         const std::vector<std::uint32_t>& offs,
                                         const std::vector<std::uint32_t>& lens,
                                         bool scaledOffs) {
    std::vector<std::uint8_t> body;
    body.insert(body.end(), seed8.begin(), seed8.end());
    const auto litEnt = RawEntropyShortOrLong(lits, true);
    const auto cmdEnt = RawEntropyShortOrLong(cmds, false);
    body.insert(body.end(), litEnt.begin(), litEnt.end());
    body.insert(body.end(), cmdEnt.begin(), cmdEnt.end());

    std::vector<std::uint8_t> packedOffs;
    std::vector<std::uint8_t> packedOffsExtra;
    TestBitWriterMsb bsA;
    TestBitWriterMsb bsB;

    const auto writeGamma = [](TestBitWriterMsb& bw, std::uint32_t v) {
        const std::uint32_t val = v + 1u;
        unsigned k = 0;
        while ((val >> (k + 1u)) != 0u) ++k;
        bw.Put(0u, k);
        bw.Put(val, k + 1u);
    };

    const auto writeReadLength = [](TestBitWriterMsb& bw, std::uint32_t u) {
        const std::uint32_t val = u + 64u;
        unsigned k = 0;
        while ((val >> (k + 1u)) != 0u) ++k;
        const unsigned n = k - 6u;
        bw.Put(0u, n);
        bw.Put(val, n + 7u);
    };

    std::vector<std::uint8_t> packedLens;
    std::vector<std::uint32_t> u32Lens;
    for (std::uint32_t l : lens) {
        const std::uint32_t v = l - 3u;
        if (v < 255u) {
            packedLens.push_back(static_cast<std::uint8_t>(v));
        } else {
            packedLens.push_back(255u);
            u32Lens.push_back(v - 255u);
        }
    }
    writeGamma(bsB, static_cast<std::uint32_t>(u32Lens.size()));

    if (!scaledOffs) {
        for (std::size_t i = 0; i < offs.size(); ++i) {
            const std::uint32_t d = offs[i];
            const std::uint32_t q = (d + 248u) >> 4;
            const std::uint32_t low = (d + 248u) & 0xfu;
            unsigned n = 0;
            while ((q >> (n + 1u)) != 0u) ++n;
            const std::uint8_t v = static_cast<std::uint8_t>(((n - 4u) << 4) | low);
            const std::uint32_t x = q - (1u << n);
            packedOffs.push_back(v);
            TestBitWriterMsb& bw = (i % 2u == 0u) ? bsA : bsB;
            bw.Put(x, n);
        }
        const auto offEnt = RawEntropyShortOrLong(packedOffs, true);
        body.insert(body.end(), offEnt.begin(), offEnt.end());
    } else {
        body.push_back(static_cast<std::uint8_t>(127u + 3u));
        for (std::size_t i = 0; i < offs.size(); ++i) {
            const std::uint32_t d = offs[i];
            const std::uint32_t low = d % 3u;
            const std::uint32_t raw = (d / 3u) + 8u;
            unsigned shift = 0;
            while ((raw >> shift) >= 16u) ++shift;
            const std::uint32_t top = (raw >> shift) - 8u;
            const std::uint32_t extra = raw & ((1u << shift) - 1u);
            packedOffs.push_back(static_cast<std::uint8_t>((shift << 3) | top));
            packedOffsExtra.push_back(static_cast<std::uint8_t>(low));
            TestBitWriterMsb& bw = (i % 2u == 0u) ? bsA : bsB;
            bw.Put(extra, shift);
        }
        const auto offEnt = RawEntropyShortOrLong(packedOffs, false);
        const auto extEnt = RawEntropyShortOrLong(packedOffsExtra, false);
        body.insert(body.end(), offEnt.begin(), offEnt.end());
        body.insert(body.end(), extEnt.begin(), extEnt.end());
    }

    const auto lenEnt = RawEntropyShortOrLong(packedLens, false);
    body.insert(body.end(), lenEnt.begin(), lenEnt.end());

    for (std::size_t i = 0; i < u32Lens.size(); ++i) {
        TestBitWriterMsb& bw = (i % 2u == 0u) ? bsA : bsB;
        writeReadLength(bw, u32Lens[i]);
    }

    bsA.Flush();
    bsB.Flush();
    std::reverse(bsB.bytes.begin(), bsB.bytes.end());
    body.insert(body.end(), bsA.bytes.begin(), bsA.bytes.end());
    body.insert(body.end(), bsB.bytes.begin(), bsB.bytes.end());
    return body;
}

std::vector<std::uint8_t> BuildV3SingleHalfImage(std::uint8_t boundaryByte,
                                                 const std::vector<std::uint8_t>& halfPayload,
                                                 std::size_t uncompressedLen) {
    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;
    std::vector<std::uint8_t> image(dataOffset + halfPayload.size(), 0);
    const auto put = [&](std::size_t offset, const auto& value) {
        std::memcpy(image.data() + offset, &value, sizeof(value));
    };
    PfsHeader header{};
    header.magic = PfsMagic;
    header.version = 3;
    header.indexCount = 2;
    header.blockCount = 1;
    header.uncompressedSize = uncompressedLen;
    header.layoutTag = 2;
    header.tableOffset = tableOffset;
    put(0, header);
    put(sizeof(header), IndexEntry{{(tableOffset << 16) | 3u, 2ULL << 20}});
    put(sizeof(header) + sizeof(IndexEntry), IndexEntry{{(dataOffset << 16) | 7u, static_cast<std::uint64_t>(halfPayload.size()) << 16}});
    const std::uint64_t entry0Word0 = (static_cast<std::uint64_t>(boundaryByte) << 48);
    const std::uint64_t entry0Word1 = (static_cast<std::uint64_t>(halfPayload.size() - 1u) << 44);
    put(tableOffset, IndexEntry{{entry0Word0, entry0Word1}});
    put(tableOffset + sizeof(IndexEntry), IndexEntry{{static_cast<std::uint64_t>(halfPayload.size()), static_cast<std::uint64_t>(uncompressedLen)}});
    std::memcpy(image.data() + dataOffset, halfPayload.data(), halfPayload.size());
    return image;
}

void CompressedReadsV2() {
    constexpr std::size_t half = 0x20000;
    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;

    std::vector<std::uint8_t> expected(3 * half);
    for (std::size_t i = 0; i < half; ++i) expected[i] = static_cast<std::uint8_t>((i * 19u + (i >> 6)) & 0xffu);
    for (std::size_t i = 0; i < half; ++i) expected[half + i] = ((i * 5u + (i >> 3)) & 1u) ? 'B' : 'A';
    std::fill(expected.begin() + 2 * half, expected.end(), 0x5au);

    std::vector<std::uint8_t> comp0;
    comp0.push_back(0xccu);
    comp0.push_back(0x06u);
    comp0.insert(comp0.end(), expected.begin(), expected.begin() + half);
    Require(comp0.size() > half);

    std::vector<std::uint8_t> half1Plain(expected.begin() + half, expected.begin() + 2 * half);
    const auto comp1 = FrameKrakenQuantum(BuildSparseHuffman(half1Plain, {'A', 'B'}, 1u, false));
    Require(comp1.size() < half);

    const std::vector<std::uint8_t> comp2{0x8cu, 0x06u, 0x07u, 0xffu, 0xffu, 0x5au};

    std::vector<std::uint8_t> stored0(expected.begin(), expected.begin() + half);
    const std::array<std::uint64_t, 4> offsets{
        dataOffset,
        dataOffset + stored0.size(),
        dataOffset + stored0.size() + comp1.size(),
        dataOffset + stored0.size() + comp1.size() + comp2.size()
    };

    std::vector<std::uint8_t> image(offsets.back(), 0);
    const auto put = [&](std::size_t offset, const auto& value) {
        std::memcpy(image.data() + offset, &value, sizeof(value));
    };
    PfsHeader header = HeaderV2(3, expected.size(), tableOffset);
    put(0, header);
    for (std::size_t i = 0; i < offsets.size(); ++i) put(tableOffset + i * 8u, offsets[i]);
    std::memcpy(image.data() + offsets[0], stored0.data(), stored0.size());
    std::memcpy(image.data() + offsets[1], comp1.data(), comp1.size());
    std::memcpy(image.data() + offsets[2], comp2.data(), comp2.size());

    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());
    std::vector<std::uint8_t> actual(expected.size() + 2u, 0xb5u);
    Require(scePfsPread(actual.data() + 1, expected.size(), 0, image.data(), work.data()) == 0);
    Require(std::memcmp(actual.data() + 1, expected.data(), expected.size()) == 0);
    Require(actual.front() == 0xb5u && actual.back() == 0xb5u);

    std::array<std::uint8_t, 512> slice{};
    Require(scePfsPread(slice.data(), slice.size(), half - 256u, image.data(), work.data()) == 0);
    Require(std::memcmp(slice.data(), expected.data() + half - 256u, slice.size()) == 0);

    std::vector<std::uint8_t> emptySecondHalf = image;
    const std::uint64_t badEnd = offsets[1];
    std::memcpy(emptySecondHalf.data() + tableOffset + 16u, &badEnd, sizeof(badEnd));
    std::array<std::uint64_t, 6> cmd{};
    Require(scePfsGetSingleBlockReadCommand(emptySecondHalf.data(), emptySecondHalf.data() + tableOffset, 0, cmd.data()) == InvalidTable);
    std::array<std::uint8_t, 64> untouched{};
    untouched.fill(0xa5u);
    Require(scePfsPread(untouched.data(), untouched.size(), 0, emptySecondHalf.data(), work.data()) == InvalidTable);
    for (std::uint8_t byte : untouched) Require(byte == 0xa5u);
}

void CompressedReadsV3() {
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());

    {
        const std::vector<std::uint8_t> longSingle{0x20u, 0x07u, 0xfcu, 0x00u, 0x03u, 0x00u, 0x50u, 0x40u};
        const auto img = BuildV3SingleHalfImage(0x00u, longSingle, 512u);
        std::vector<std::uint8_t> out(512u, 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        for (std::uint8_t b : out) Require(b == 'A');
    }

    {
        const std::vector<std::uint8_t> shortSingle{0xa7u, 0xf0u, 0x03u, 0x00u, 0x50u, 0x40u};
        const auto img = BuildV3SingleHalfImage(0x00u, shortSingle, 512u);
        std::vector<std::uint8_t> out(512u, 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        for (std::uint8_t b : out) Require(b == 'A');
    }

    {
        const std::vector<std::uint8_t> bare128k{0x27u, 0xffu, 0xfcu, 0x00u, 0x03u, 0x00u, 0x50u, 0x40u};
        const auto img = BuildV3SingleHalfImage(0x00u, bare128k, 0x20000u);
        std::vector<std::uint8_t> out(0x20000u, 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        for (std::uint8_t b : out) Require(b == 'A');
    }

    {
        std::vector<std::uint8_t> exp(240u);
        const std::array<std::uint8_t, 4> syms{'A', 'C', 'G', 'T'};
        for (std::size_t i = 0; i < exp.size(); ++i) exp[i] = syms[(i * 7u + (i >> 3)) & 3u];
        const auto huff6 = BuildSparseHuffman(exp, {'A', 'C', 'G', 'T'}, 2u, true);
        const auto img = BuildV3SingleHalfImage(0x00u, huff6, exp.size());
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(out == exp);
    }

    {
        TestBitWriterMsb hdr;
        hdr.Put(0u, 1u);
        hdr.Put(0u, 2u);
        hdr.Put(0u, 1u);
        hdr.Put(0u, 3u);
        hdr.Put(8u, 4u);
        hdr.Put('X', 8u);
        hdr.Put(128u, 8u);
        hdr.Put('Y', 8u);
        hdr.Flush();
        std::vector<std::uint8_t> body = hdr.bytes;
        const std::array<std::uint8_t, 15> payload{
            0x12u, 0x85u, 0x33u, 0xa7u, 0x5cu, 0x91u, 0x2au, 0x6fu,
            0x44u, 0xd2u, 0x7bu, 0xe0u, 0x19u, 0x83u, 0x55u
        };
        body.insert(body.end(), payload.begin(), payload.end());
        const auto tans = LongEntropyFrame(1u, 85u, body);
        const std::array<std::uint8_t, 85> expectedTans{
            0x58, 0x58, 0x58, 0x58, 0x59, 0x59, 0x59, 0x58, 0x58, 0x59,
            0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x59, 0x59, 0x58, 0x58,
            0x59, 0x58, 0x58, 0x59, 0x59, 0x58, 0x59, 0x59, 0x59, 0x59,
            0x59, 0x59, 0x59, 0x58, 0x58, 0x59, 0x58, 0x58, 0x59, 0x59,
            0x59, 0x58, 0x59, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58,
            0x59, 0x59, 0x59, 0x58, 0x59, 0x58, 0x58, 0x58, 0x59, 0x59,
            0x58, 0x59, 0x58, 0x58, 0x58, 0x59, 0x59, 0x59, 0x58, 0x59,
            0x59, 0x58, 0x58, 0x59, 0x58, 0x59, 0x59, 0x59, 0x58, 0x58,
            0x36, 0x44, 0xaa, 0x9b, 0x2c
        };
        const auto img = BuildV3SingleHalfImage(0x00u, tans, expectedTans.size());
        std::vector<std::uint8_t> out(expectedTans.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(std::memcmp(out.data(), expectedTans.data(), expectedTans.size()) == 0);
    }

    {
        std::vector<std::uint8_t> exp{'A', 'B', 'C'};
        exp.insert(exp.end(), 8u, 0u);
        exp.push_back('X');
        exp.push_back('Y');
        exp.insert(exp.end(), 12u, 0u);
        const std::vector<std::uint8_t> rleBody{0x00u, 'A', 'B', 'C', 'X', 'Y', 0xcdu, 0x8cu};
        const auto rle = LongEntropyFrame(3u, exp.size(), rleBody);
        const auto img = BuildV3SingleHalfImage(0x00u, rle, exp.size());
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(out == exp);
    }

    {
        std::vector<std::uint8_t> exp(300u, 'A');
        exp.resize(500u, 'B');
        const auto c0 = LongEntropyFrame(3u, 300u, {'A'});
        const auto c1 = LongEntropyFrame(3u, 200u, {'B'});
        std::vector<std::uint8_t> body{2u};
        body.insert(body.end(), c0.begin(), c0.end());
        body.insert(body.end(), c1.begin(), c1.end());
        const auto rec = LongEntropyFrame(5u, exp.size(), body);
        const auto img = BuildV3SingleHalfImage(0x00u, rec, exp.size());
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(out == exp);
    }

    {
        const std::vector<std::uint8_t> seed{'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};
        std::vector<std::uint8_t> exp = seed;
        const std::vector<std::uint8_t> lit1{'1', '2', '3', '4', '5'};
        exp.insert(exp.end(), lit1.begin(), lit1.end());
        for (int i = 0; i < 314; ++i) exp.push_back(exp[exp.size() - 13u]);
        exp.push_back('x');
        exp.push_back('y');
        for (int i = 0; i < 12; ++i) exp.push_back(exp[exp.size() - 20u]);
        for (int i = 0; i < 10; ++i) exp.push_back(exp[exp.size() - 20u]);
        const std::vector<std::uint8_t> tail{'T', 'A', 'I', 'L', 'E', 'N', 'D', '!'};
        exp.insert(exp.end(), tail.begin(), tail.end());

        std::vector<std::uint8_t> lits = lit1;
        lits.push_back('x');
        lits.push_back('y');
        lits.insert(lits.end(), tail.begin(), tail.end());
        const std::vector<std::uint8_t> cmds{
            static_cast<std::uint8_t>((3u << 6) | (15u << 2) | 3u),
            static_cast<std::uint8_t>((3u << 6) | (10u << 2) | 2u),
            static_cast<std::uint8_t>((0u << 6) | (8u << 2) | 0u),
        };
        const auto body = BuildNewLzBody(seed, lits, cmds, {13u, 20u}, {5u, 300u}, false);
        const auto img = BuildV3SingleHalfImage(0x02u, body, exp.size());
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(out == exp);
    }

    {
        const std::vector<std::uint8_t> seed{'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};
        std::vector<std::uint8_t> exp = seed;
        exp.push_back(static_cast<std::uint8_t>(exp[0] + 1u));
        exp.push_back(static_cast<std::uint8_t>(exp[1] + 2u));
        for (int i = 0; i < 64; ++i) exp.push_back(exp[exp.size() - 10u]);
        std::vector<std::uint8_t> tailDeltas(16u);
        for (std::size_t i = 0; i < 16u; ++i) {
            tailDeltas[i] = static_cast<std::uint8_t>(i + 3u);
            exp.push_back(static_cast<std::uint8_t>(exp[exp.size() - 10u] + tailDeltas[i]));
        }
        std::vector<std::uint8_t> lits{1u, 2u};
        lits.insert(lits.end(), tailDeltas.begin(), tailDeltas.end());
        const std::vector<std::uint8_t> cmds{
            static_cast<std::uint8_t>((3u << 6) | (15u << 2) | 2u),
        };
        const auto body = BuildNewLzBody(seed, lits, cmds, {10u}, {50u}, true);
        const auto img = BuildV3SingleHalfImage(0x03u, body, exp.size());
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(scePfsPread(out.data(), out.size(), 0, img.data(), work.data()) == 0);
        Require(out == exp);
    }
}

void CrossHalfMatchHistoryV3() {
    constexpr std::size_t half = 0x20000;
    constexpr std::uint64_t tableOffset = 0x100;
    constexpr std::uint64_t dataOffset = 0x1000;
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());

    std::vector<std::uint8_t> half0(half);
    for (std::size_t i = 0; i < half; ++i) half0[i] = static_cast<std::uint8_t>((i * 13u + 5u) & 0xffu);

    std::vector<std::uint8_t> half1Expected;
    for (int i = 0; i < 64; ++i) half1Expected.push_back(half0[half - 16u + (i % 16)]);
    const std::vector<std::uint8_t> tail{'C', 'R', 'O', 'S', 'S', 'H', 'L', 'F'};
    half1Expected.insert(half1Expected.end(), tail.begin(), tail.end());

    const std::vector<std::uint8_t> cmds{
        static_cast<std::uint8_t>((3u << 6) | (15u << 2) | 0u),
    };
    const auto half1Body = BuildNewLzBody({}, tail, cmds, {16u}, {50u}, true);

    auto makeTwoHalfImage = [&](std::uint8_t boundaryByte) {
        std::vector<std::uint8_t> image(dataOffset + half0.size() + half1Body.size(), 0);
        const auto put = [&](std::size_t offset, const auto& value) {
            std::memcpy(image.data() + offset, &value, sizeof(value));
        };
        PfsHeader header{};
        header.magic = PfsMagic;
        header.version = 3;
        header.indexCount = 2;
        header.blockCount = 2;
        header.uncompressedSize = half + half1Expected.size();
        header.layoutTag = 2;
        header.tableOffset = tableOffset;
        put(0, header);
        put(sizeof(header), IndexEntry{{(tableOffset << 16) | 3u, 2ULL << 20}});
        put(sizeof(header) + sizeof(IndexEntry), IndexEntry{{(dataOffset << 16) | 7u, static_cast<std::uint64_t>(half0.size() + half1Body.size()) << 16}});
        const std::uint64_t entry0Word0 = (1ULL << 51) | (static_cast<std::uint64_t>(boundaryByte) << 52);
        const std::uint64_t entry0Word1 = (static_cast<std::uint64_t>(half - 1u) << 44);
        put(tableOffset, IndexEntry{{entry0Word0, entry0Word1}});
        put(tableOffset + sizeof(IndexEntry), IndexEntry{{static_cast<std::uint64_t>(half0.size() + half1Body.size()), static_cast<std::uint64_t>(half + half1Expected.size())}});
        std::memcpy(image.data() + dataOffset, half0.data(), half0.size());
        std::memcpy(image.data() + dataOffset + half0.size(), half1Body.data(), half1Body.size());
        return image;
    };

    const auto continuing = makeTwoHalfImage(0x02u);
    std::vector<std::uint8_t> out(half1Expected.size(), 0xcd);
    Require(scePfsPread(out.data(), out.size(), half, continuing.data(), work.data()) == 0);
    Require(out == half1Expected);

    const auto restarted = makeTwoHalfImage(0x06u);
    std::fill(out.begin(), out.end(), 0xa5u);
    Require(scePfsPread(out.data(), out.size(), half, restarted.data(), work.data()) == InvalidTable);
    for (std::uint8_t b : out) Require(b == 0xa5u);
}

void FramedKrakenQuantaAndErrors() {
    std::vector<std::uint8_t> work(scePfsGetWorkBufferSize());

    {
        std::vector<std::uint8_t> exp(0x40000u);
        std::fill(exp.begin(), exp.begin() + 0x20000u, 'K');
        for (std::size_t i = 0; i < 0x20000u; ++i) exp[0x20000u + i] = ((i * 3u + (i >> 5)) & 1u) ? 'Q' : 'P';
        const auto sub0 = LongEntropyFrame(3u, 0x20000u, {'K'});
        std::vector<std::uint8_t> sub1Exp(exp.begin() + 0x20000u, exp.end());
        const auto sub1 = BuildSparseHuffman(sub1Exp, {'P', 'Q'}, 1u, false);
        std::vector<std::uint8_t> qPayload;
        qPayload.insert(qPayload.end(), sub0.begin(), sub0.end());
        qPayload.insert(qPayload.end(), sub1.begin(), sub1.end());
        const auto framed = FrameKrakenQuantum(qPayload);
        std::vector<std::uint8_t> out(exp.size(), 0xcd);
        Require(KrakenDecompress(framed.data(), framed.size(), out.data(), 0, out.size(), 0) == KrakenStatus::Ok);
        Require(out == exp);
    }

    {
        std::vector<std::uint8_t> buf(0x40100u, 0);
        for (std::size_t i = 0; i < 0x40000u; ++i) buf[i] = static_cast<std::uint8_t>((i * 17u + 3u) & 0xffu);
        const std::vector<std::uint8_t> wmCont{0x0cu, 0x06u, 0x03u, 0xffu, 0xffu, 0x00u, 0x07u};
        Require(KrakenDecompress(wmCont.data(), wmCont.size(), buf.data(), 0x40000u, 256u, 0) == KrakenStatus::Ok);
        for (std::size_t i = 0; i < 256u; ++i) Require(buf[0x40000u + i] == buf[0x40000u - 8u + i]);
        const std::vector<std::uint8_t> wmRestart{0x8cu, 0x06u, 0x03u, 0xffu, 0xffu, 0x00u, 0x07u};
        Require(KrakenDecompress(wmRestart.data(), wmRestart.size(), buf.data(), 0x40000u, 256u, 0) == KrakenStatus::InvalidStream);
    }

    {
        const std::vector<std::uint8_t> oneByteNormalQuantum{0x8cu, 0x06u, 0x00u, 0x00u, 0x00u, 0x5au};
        std::vector<std::uint8_t> out(256u, 0xcd);
        Require(KrakenDecompress(oneByteNormalQuantum.data(), oneByteNormalQuantum.size(), out.data(), 0, out.size(), 0) == KrakenStatus::InvalidStream);
    }

    {
        const std::vector<std::uint8_t> checksumFlagged{0x8cu, 0x86u, 0x07u, 0xffu, 0xffu, 0x5au};
        std::vector<std::uint8_t> out(256u, 0xcd);
        Require(KrakenDecompress(checksumFlagged.data(), checksumFlagged.size(), out.data(), 0, out.size(), 0) == KrakenStatus::UnsupportedCodec);
        std::array<std::uint64_t, 6> cmd{checksumFlagged.size(), 0, checksumFlagged.size(), 0, 0, 0};
        Require(scePfsPreadDecompressBlock(checksumFlagged.data(), out.data(), cmd.data(), 16u, 0, work.data()) == UnsupportedFormat);
    }

    {
        const std::vector<std::uint8_t> nonKrakenCodec{0x8cu, 0x0cu, 0x07u, 0xffu, 0xffu, 0x5au};
        std::vector<std::uint8_t> out(256u, 0xcd);
        Require(KrakenDecompress(nonKrakenCodec.data(), nonKrakenCodec.size(), out.data(), 0, out.size(), 0) == KrakenStatus::UnsupportedCodec);
        std::array<std::uint64_t, 6> cmd{nonKrakenCodec.size(), 0, nonKrakenCodec.size(), 0, 0, 0};
        Require(scePfsPreadDecompressBlock(nonKrakenCodec.data(), out.data(), cmd.data(), 16u, 0, work.data()) == UnsupportedFormat);
    }

    {
        const std::vector<std::uint8_t> valid{0x8cu, 0x06u, 0x07u, 0xffu, 0xffu, 0x5au};
        std::array<std::uint64_t, 6> cmd{valid.size(), 0, valid.size(), 0, 0, 0};
        std::array<std::uint8_t, 16> dst{};
        dst.fill(0xa5u);
        std::vector<std::uint8_t> badMagic = valid;
        badMagic[0] = 0x00u;
        Require(scePfsPreadDecompressBlock(badMagic.data(), dst.data(), cmd.data(), 16u, 0, work.data()) == InvalidTable);
        std::vector<std::uint8_t> truncated(valid.begin(), valid.end() - 1);
        std::array<std::uint64_t, 6> truncCmd{truncated.size(), 0, truncated.size(), 0, 0, 0};
        Require(scePfsPreadDecompressBlock(truncated.data(), dst.data(), truncCmd.data(), 16u, 0, work.data()) == InvalidTable);
        std::array<std::uint64_t, 6> zeroExtentCmd{16u, 0, 0, 0, 0, 0};
        Require(scePfsPreadDecompressBlock(valid.data(), dst.data(), zeroExtentCmd.data(), 16u, 0, work.data()) == InvalidTable);
        std::array<std::uint64_t, 6> smallEncodedCmd{8u, 0, 16u, 0, 0, 0};
        Require(scePfsPreadDecompressBlock(valid.data(), dst.data(), smallEncodedCmd.data(), 16u, 0, work.data()) == InvalidTable);
        std::array<std::uint64_t, 6> zeroLenV3{16u, 0, 0x8000000000000000ULL, 0, 0, 0};
        Require(scePfsPreadDecompressBlock(valid.data(), dst.data(), zeroLenV3.data(), 0, 0, work.data()) == InvalidTable);
        Require(scePfsPreadDecompressBlock(valid.data(), dst.data(), cmd.data(), 16u, UINT64_MAX - 4u, work.data()) == OutOfRange);
        for (std::uint8_t b : dst) Require(b == 0xa5u);
    }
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
    CrossHalfMatchHistoryV3();
    FramedKrakenQuantaAndErrors();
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
