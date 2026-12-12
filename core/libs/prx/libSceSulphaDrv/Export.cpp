#include "prx/libSceSulphaDrv/include/Api.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int ErrorAlreadyInitialized = static_cast<int>(0x804D0001u);
constexpr int ErrorNotInitialized = static_cast<int>(0x804D0002u);
constexpr int ErrorInvalidArgument = static_cast<int>(0x804D0003u);
constexpr int ErrorNotConnected = static_cast<int>(0x804D0004u);

constexpr std::uint64_t ConfigSizeBase = 0x18;
constexpr std::uint64_t ConfigSizeExtended = 0x230;
constexpr std::uint64_t MinimumCapacity = 0x400;
constexpr std::uint64_t InvalidCapacitySentinel = 0xFFFFFFFFu;
constexpr std::uint32_t MaximumSetting = 3;
constexpr std::uint32_t MaximumPort = 0xFFFF;
constexpr std::uint64_t MemoryAlignment = 0x1000;
constexpr std::uint64_t DriverControlBytes = 0x1000;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct ParsedConfig {
    std::uint64_t size = 0;
    std::uint64_t capacity = 0;
    std::uint32_t setting = 0;
    std::uint32_t port = 0;
};

enum class ConfigStatus {
    Valid,
    InvalidArgument,
    Fault,
};

struct DriverState {
    std::mutex mutex;
    bool initialized = false;
    ParsedConfig config{};
    std::uint64_t neededMemory = 0;
    std::uint32_t connectedClients = 0;
    std::uint64_t messageCount = 0;
    std::uint64_t bookmarkCount = 0;
};

DriverState& State() {
    static DriverState state;
    return state;
}

template <typename TValue>
bool ReadConfigField(const void* config, std::size_t offset, TValue& value) {
    const ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(&value, static_cast<const unsigned char*>(config) + offset, sizeof(value));
}

template <typename TValue>
bool WriteGuestValue(void* destination, const TValue& value) {
    const ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, &value, sizeof(value));
}

bool CheckGuestReadable(const void* source, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestReadable_nid_no_patch(source, bytes);
}

bool CheckGuestWritable(void* destination, std::size_t bytes) {
    const ErrnoGuard guard;
    return GuestWritable_nid_no_patch(destination, bytes);
}

ConfigStatus ParseConfig(const void* config, ParsedConfig& parsed) {
    if (!ReadConfigField(config, 0x10, parsed.setting)) return ConfigStatus::Fault;
    if (parsed.setting > MaximumSetting) return ConfigStatus::InvalidArgument;
    if (!ReadConfigField(config, 0x0, parsed.size)) return ConfigStatus::Fault;
    if (parsed.size != ConfigSizeExtended && parsed.size != ConfigSizeBase) return ConfigStatus::InvalidArgument;
    if (!ReadConfigField(config, 0x8, parsed.capacity)) return ConfigStatus::Fault;
    if (parsed.capacity < MinimumCapacity || parsed.capacity == InvalidCapacitySentinel) return ConfigStatus::InvalidArgument;
    if (!ReadConfigField(config, 0x14, parsed.port)) return ConfigStatus::Fault;
    if (parsed.port > MaximumPort) return ConfigStatus::InvalidArgument;
    if (parsed.size == ConfigSizeExtended && !CheckGuestReadable(config, ConfigSizeExtended)) return ConfigStatus::Fault;
    return ConfigStatus::Valid;
}

bool ComputeNeededMemory(const ParsedConfig& config, std::uint64_t& needed) {
    constexpr std::uint64_t MaxCapacity =
        std::numeric_limits<std::uint64_t>::max() - DriverControlBytes - (MemoryAlignment - 1);
    if (config.capacity > MaxCapacity) return false;
    const std::uint64_t alignedCapacity = (config.capacity + (MemoryAlignment - 1)) & ~(MemoryAlignment - 1);
    needed = alignedCapacity + DriverControlBytes;
    return true;
}

} // namespace

extern "C" {

APS5_DUMMY_FUN
int APS5_VABI sceSulphaGetClientInfo(std::uint32_t client, void* info) {
    const ErrnoGuard guard;
    if (client > 1 || info == nullptr) return ErrorInvalidArgument;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (!state.initialized) return ErrorNotInitialized;
    if (!CheckGuestWritable(info, 1)) GuestFault_nid_no_patch(__func__);
    return ErrorNotConnected;
}

int APS5_VABI sceSulphaGetConnectedClientCount(void) {
    const ErrnoGuard guard;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (!state.initialized) return ErrorNotInitialized;
    return static_cast<int>(state.connectedClients);
}

int APS5_VABI sceSulphaGetDefaultConfig(void* config) {
    const ErrnoGuard guard;
    if (config == nullptr) return ErrorInvalidArgument;
    static constexpr std::uint64_t defaults[]{24, 0x400000, 0xFA100000003};
    if (!GuestCopyOut_nid_no_patch(config, defaults, sizeof(defaults))) return ErrorInvalidArgument;
    return 0;
}

int APS5_VABI sceSulphaGetNeededMemory(const void* config, void* neededSize) {
    const ErrnoGuard guard;
    if (config == nullptr || neededSize == nullptr) return ErrorInvalidArgument;
    ParsedConfig parsed{};
    const ConfigStatus status = ParseConfig(config, parsed);
    if (status == ConfigStatus::InvalidArgument) return ErrorInvalidArgument;
    if (status == ConfigStatus::Fault) GuestFault_nid_no_patch(__func__);
    std::uint64_t needed = 0;
    if (!ComputeNeededMemory(parsed, needed)) return ErrorInvalidArgument;
    if (!WriteGuestValue(neededSize, needed)) GuestFault_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceSulphaInit(const void* config) {
    const ErrnoGuard guard;
    if (config == nullptr) return ErrorInvalidArgument;
    ParsedConfig parsed{};
    const ConfigStatus status = ParseConfig(config, parsed);
    if (status == ConfigStatus::InvalidArgument) return ErrorInvalidArgument;
    if (status == ConfigStatus::Fault) GuestFault_nid_no_patch(__func__);
    std::uint64_t needed = 0;
    if (!ComputeNeededMemory(parsed, needed)) return ErrorInvalidArgument;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (state.initialized) return ErrorAlreadyInitialized;
    state.config = parsed;
    state.neededMemory = needed;
    state.connectedClients = 0;
    state.messageCount = 0;
    state.bookmarkCount = 0;
    state.initialized = true;
    return 0;
}

int APS5_VABI sceSulphaMessage(std::uint32_t type, const void* message) {
    const ErrnoGuard guard;
    if (type > 2 || message == nullptr) return ErrorInvalidArgument;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (!state.initialized) return ErrorNotInitialized;
    if (!CheckGuestReadable(message, 1)) GuestFault_nid_no_patch(__func__);
    ++state.messageCount;
    return 0;
}

int APS5_VABI sceSulphaSetBookmark(const void* bookmark) {
    const ErrnoGuard guard;
    if (bookmark == nullptr) return ErrorInvalidArgument;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (!state.initialized) return ErrorNotInitialized;
    if (!CheckGuestReadable(bookmark, 1)) GuestFault_nid_no_patch(__func__);
    ++state.bookmarkCount;
    return 0;
}

int APS5_VABI sceSulphaShutdown(void) {
    const ErrnoGuard guard;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (!state.initialized) return ErrorNotInitialized;
    state.initialized = false;
    state.config = {};
    state.neededMemory = 0;
    state.connectedClients = 0;
    state.messageCount = 0;
    state.bookmarkCount = 0;
    return 0;
}

}
