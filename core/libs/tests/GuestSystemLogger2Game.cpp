#include "prx/libSceSystemLogger2Game/include/InventoryExports.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int invalidArgument = static_cast<int>(0x818c0002u);
constexpr int notAvailable = static_cast<int>(0x818c000eu);

constexpr std::size_t recordSize = 0x200;
constexpr std::size_t timestampOffset = 0x88;
constexpr std::size_t clockOffset = 0x90;
constexpr std::size_t countOffset = 0xb8;
constexpr std::size_t entryOffset = 0xd0;

void Require(bool value, std::source_location location = std::source_location::current()) {
    if (value) return;
    std::fprintf(stderr, "libSceSystemLogger2Game check failed at line %u\n", location.line());
    std::abort();
}

unsigned char* MapGuardedPage(std::size_t& pageSize) {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    pageSize = info.dwPageSize;
    auto* pages = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, 2 * pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Require(pages != nullptr);
    DWORD previousProtection;
    Require(VirtualProtect(pages + pageSize, pageSize, PAGE_NOACCESS, &previousProtection) != 0);
#else
    const long page = sysconf(_SC_PAGESIZE);
    Require(page > 0);
    pageSize = static_cast<std::size_t>(page);
    auto* pages = static_cast<unsigned char*>(
        mmap(nullptr, 2 * pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
    Require(mprotect(pages + pageSize, pageSize, PROT_NONE) == 0);
#endif
    return pages + pageSize;
}

void UnmapGuardedPage(unsigned char* boundary, std::size_t pageSize) {
    auto* const pages = boundary - pageSize;
#ifdef _WIN32
    Require(VirtualFree(pages, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(pages, 2 * pageSize) == 0);
#endif
}

void StoreU32(std::uint8_t* record, std::size_t offset, std::uint32_t value) {
    std::memcpy(record + offset, &value, sizeof(value));
}

void SetClockSource(std::uint8_t* record, const char* source) {
    std::memset(record + clockOffset, 0, 40);
    std::memcpy(record + clockOffset, source, std::strlen(source) + 1);
}

void FillName(char* name, std::size_t length) {
    std::memset(name, 'a', length);
    name[length] = '\0';
}

template<typename TCall>
bool Faults(TCall call) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        return std::string_view(error.what()).find("faults on") != std::string_view::npos;
    }
    return false;
}

void CheckTimestamp() {
    SceSystemLogger2Timestamp timestamp{};
    std::memset(&timestamp, 0xaa, sizeof(timestamp));
    Require(sceSystemLogger2GameGetTimestamp(&timestamp) == 0);
    Require(timestamp.tick >= 62135596800000000ull);
    Require(timestamp.tick % 1000000 == 0);
    Require(std::strcmp(timestamp.clockSource, "secureClock") == 0);
    for (std::size_t index = sizeof("secureClock"); index < sizeof(timestamp.clockSource); ++index) {
        Require(timestamp.clockSource[index] == 0);
    }
}

void CheckTimestampAcrossGuardPage() {
    std::size_t pageSize = 0;
    auto* const boundary = MapGuardedPage(pageSize);
    auto* const output = boundary - 40;
    std::fill(output, boundary, 0xa5);
    errno = EDOM;
    Require(sceSystemLogger2GameGetTimestamp(reinterpret_cast<SceSystemLogger2Timestamp*>(output)) == invalidArgument);
    Require(errno == EDOM);
    Require(std::all_of(output, boundary, [](unsigned char byte) { return byte == 0xa5; }));
    UnmapGuardedPage(boundary, pageSize);
}

void CheckEventValidation() {
    alignas(16) std::uint8_t record[recordSize] = {};

    Require(sceSystemLogger2GameSetEvent(nullptr) == invalidArgument);
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);

    SceSystemLogger2Timestamp timestamp{};
    Require(sceSystemLogger2GameGetTimestamp(&timestamp) == 0);
    std::memcpy(record + timestampOffset, &timestamp, sizeof(timestamp));
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    SetClockSource(record, "networkClock");
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    SetClockSource(record, "NONE");
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    SetClockSource(record, "invalidClock");
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);
    SetClockSource(record, "secureClock");

    char name[0x82];
    FillName(name, 0x80);
    std::memcpy(record, name, 0x81);
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    FillName(name, 0x81);
    std::memcpy(record, name, 0x82);
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);
    std::memset(record, 0, 0x82);

    FillName(name, 0x80);
    std::memcpy(record + entryOffset, name, 0x81);
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    FillName(name, 0x81);
    std::memcpy(record + entryOffset, name, 0x82);
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);
    std::memset(record + entryOffset, 0, 0x82);

    StoreU32(record, countOffset, 4);
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    StoreU32(record, countOffset, 5);
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);

    StoreU32(record, countOffset, std::numeric_limits<std::uint32_t>::max());
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);
    StoreU32(record, countOffset, 0);
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);
}

void CheckEventGuestPointerFaults() {
    errno = 71;
    Require(sceSystemLogger2GameSetEvent(reinterpret_cast<const void*>(0x10)) == invalidArgument);
    Require(errno == 71);

    const auto nearMax = std::numeric_limits<std::uintptr_t>::max() - 0x40;
    errno = 71;
    Require(sceSystemLogger2GameSetEvent(reinterpret_cast<const void*>(nearMax)) == invalidArgument);
    Require(errno == 71);

    std::size_t pageSize = 0;
    auto* const boundary = MapGuardedPage(pageSize);
    auto* const record = boundary - (entryOffset + 4);
    std::fill(record, boundary, 0);
    SetClockSource(record, "NONE");
    std::memset(record + entryOffset, 'a', 3);
    Require(sceSystemLogger2GameSetEvent(record) == notAvailable);

    record[entryOffset + 3] = 'a';
    errno = EDOM;
    Require(sceSystemLogger2GameSetEvent(record) == invalidArgument);
    Require(errno == EDOM);
    UnmapGuardedPage(boundary, pageSize);
}

} // namespace

int main() {
    static_assert(sizeof(SceSystemLogger2Timestamp) == 0x30);
    Require(sceSystemLogger2GameGetTimestamp(nullptr) == invalidArgument);
    CheckTimestamp();
    Require(Faults([] { sceSystemLogger2GameGetTimestamp(reinterpret_cast<SceSystemLogger2Timestamp*>(0x10)); }));
    CheckTimestamp();
    CheckTimestampAcrossGuardPage();
    CheckEventValidation();
    CheckEventGuestPointerFaults();
}
