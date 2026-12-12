#include "prx/libSceSystemLogger2Game/include/InventoryExports.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int INVALID_ARGUMENT = static_cast<int>(0x818C0002u);
constexpr int NOT_AVAILABLE = static_cast<int>(0x818C000Eu);

constexpr std::size_t NAME_LIMIT = 0x80;
constexpr std::uint32_t EVENT_ENTRY_LIMIT = 4;

constexpr std::size_t EVENT_NAME_OFFSET = 0x00;
constexpr std::size_t EVENT_CLOCK_OFFSET = 0x90;
constexpr std::size_t EVENT_COUNT_OFFSET = 0xB8;
constexpr std::size_t EVENT_ENTRY_OFFSET = 0xD0;

bool fitsName(const char* name, std::size_t limit) {
    if (!name) return false;
    std::string text;
    const int result = CopyGuestString_nid_no_patch(name, limit + 1, text);
    return result == 0 && text.size() <= limit;
}

bool validClockSource(const char* source) {
    if (!source) return false;
    char clock[sizeof("networkClock")];
    const bool copied = GuestCopyIn_nid_no_patch(clock, source, sizeof(clock));
    return copied && (std::memcmp(clock, "networkClock", sizeof("networkClock")) == 0
        || std::memcmp(clock, "secureClock", sizeof("secureClock")) == 0
        || std::memcmp(clock, "NONE", sizeof("NONE")) == 0);
}

const void* field(const void* record, std::size_t offset) {
    const auto base = reinterpret_cast<std::uintptr_t>(record);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - base) return nullptr;
    return reinterpret_cast<const void*>(base + offset);
}

template <typename TValue>
bool load(const std::uint8_t* record, std::size_t offset, TValue& value) {
    const void* const address = field(record, offset);
    if (!address) return false;
    return GuestCopyIn_nid_no_patch(&value, address, sizeof(value));
}

int validateEvent(const std::uint8_t* record) {
    const char* clockSource = static_cast<const char*>(field(record, EVENT_CLOCK_OFFSET));
    if (!validClockSource(clockSource)) return INVALID_ARGUMENT;
    if (!fitsName(static_cast<const char*>(field(record, EVENT_NAME_OFFSET)), NAME_LIMIT)) return INVALID_ARGUMENT;
    if (!fitsName(static_cast<const char*>(field(record, EVENT_ENTRY_OFFSET)), NAME_LIMIT)) return INVALID_ARGUMENT;
    std::uint32_t count = 0;
    if (!load(record, EVENT_COUNT_OFFSET, count) || count > EVENT_ENTRY_LIMIT) return INVALID_ARGUMENT;
    return 0;
}

} // namespace

extern "C" {

int APS5_VABI sceSystemLogger2GameGetTimestamp(SceSystemLogger2Timestamp* timestamp) {
    if (!timestamp) return INVALID_ARGUMENT;
    return sceSystemLogger2GetTimestamp(timestamp);
}

int APS5_VABI sceSystemLogger2GameSetEvent(const void* event) {
    if (!event) return INVALID_ARGUMENT;
    const int result = validateEvent(static_cast<const std::uint8_t*>(event));
    if (result != 0) return result;
    return NOT_AVAILABLE;
}


APS5_DUMMY_FUN

}
