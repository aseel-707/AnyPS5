#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() noexcept { errno = saved; }
};

bool ValidSpan(const void* pointer, std::size_t bytes) {
    if (bytes == 0) return true;
    if (!pointer) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return bytes - 1 <= std::numeric_limits<std::uintptr_t>::max() - address;
}

std::size_t Bytes(std::size_t units, const char* function) {
    if (units > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(function);
    return units * sizeof(char16_t);
}

void CopyInUnits(char16_t* destination, const char16_t* source, std::size_t units, const char* function) {
    const auto bytes = Bytes(units, function);
    if (!ValidSpan(source, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard saved;
    if (!GuestCopyIn_nid_no_patch(destination, source, bytes)) GuestFault_nid_no_patch(function);
}

void WriteUnits(char16_t* destination, const char16_t* source, std::size_t units, const char* function) {
    const auto bytes = Bytes(units, function);
    if (!ValidSpan(destination, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard saved;
    const GuestArena::HostWrite access(destination, bytes);
    if (!access.Open() || !GuestWritable_nid_no_patch(destination, bytes) ||
        !GuestCopyOut_nid_no_patch(destination, source, bytes))
        GuestFault_nid_no_patch(function);
}

std::vector<char16_t> ReadTerminated(const char16_t* source, const char* function) {
    constexpr std::uintptr_t pageBytes = 0x1000;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::array<char16_t, pageBytes / sizeof(char16_t)> chunk{};
    std::vector<char16_t> result;
    for (;;) {
        if (result.size() > (std::numeric_limits<std::uintptr_t>::max() - base) / sizeof(char16_t))
            GuestFault_nid_no_patch(function);
        const auto address = base + result.size() * sizeof(char16_t);
        const auto count = (std::max)(std::size_t{1}, static_cast<std::size_t>((pageBytes - address % pageBytes) / sizeof(char16_t)));
        CopyInUnits(chunk.data(), reinterpret_cast<const char16_t*>(address), count, function);
        const auto end = std::find(chunk.begin(), chunk.begin() + count, char16_t{0});
        if (end != chunk.begin() + count) {
            result.insert(result.end(), chunk.begin(), end + 1);
            return result;
        }
        result.insert(result.end(), chunk.begin(), chunk.begin() + count);
    }
}

std::vector<char16_t> ReadBounded(const char16_t* source, std::size_t limit, bool includeTerminator, const char* function) {
    constexpr std::uintptr_t pageBytes = 0x1000;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::array<char16_t, pageBytes / sizeof(char16_t)> chunk{};
    std::vector<char16_t> result;
    while (result.size() < limit) {
        if (result.size() > (std::numeric_limits<std::uintptr_t>::max() - base) / sizeof(char16_t))
            GuestFault_nid_no_patch(function);
        const auto address = base + result.size() * sizeof(char16_t);
        const auto pageUnits = (std::max)(std::size_t{1}, static_cast<std::size_t>((pageBytes - address % pageBytes) / sizeof(char16_t)));
        const auto count = (std::min)(limit - result.size(), pageUnits);
        CopyInUnits(chunk.data(), reinterpret_cast<const char16_t*>(address), count, function);
        const auto end = std::find(chunk.begin(), chunk.begin() + count, char16_t{0});
        if (end != chunk.begin() + count) {
            result.insert(result.end(), chunk.begin(), includeTerminator ? end + 1 : end);
            return result;
        }
        result.insert(result.end(), chunk.begin(), chunk.begin() + count);
    }
    return result;
}

std::size_t FindTerminatorOffset(const char16_t* source, const char* function) {
    constexpr std::uintptr_t pageBytes = 0x1000;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::array<char16_t, pageBytes / sizeof(char16_t)> chunk{};
    std::size_t offset = 0;
    for (;;) {
        if (offset > (std::numeric_limits<std::uintptr_t>::max() - base) / sizeof(char16_t))
            GuestFault_nid_no_patch(function);
        const auto address = base + offset * sizeof(char16_t);
        const auto count = (std::max)(std::size_t{1}, static_cast<std::size_t>((pageBytes - address % pageBytes) / sizeof(char16_t)));
        CopyInUnits(chunk.data(), reinterpret_cast<const char16_t*>(address), count, function);
        const auto end = std::find(chunk.begin(), chunk.begin() + count, char16_t{0});
        if (end != chunk.begin() + count) return offset + static_cast<std::size_t>(end - chunk.begin());
        offset += count;
    }
}

} // namespace

extern "C" {

char16_t* APS5_VABI u_strcpy_nid_postfix(char16_t* destination, const char16_t* source) {
    if (!destination || !source) GuestFault_nid_no_patch(__func__);
    const auto units = ReadTerminated(source, __func__);
    WriteUnits(destination, units.data(), units.size(), __func__);
    return destination;
}

char16_t* APS5_VABI u_strncpy_nid_postfix(char16_t* destination, const char16_t* source, std::int32_t count) {
    if (count <= 0) return destination;
    if (!destination || !source) GuestFault_nid_no_patch(__func__);
    const auto units = ReadBounded(source, static_cast<std::size_t>(count), true, __func__);
    WriteUnits(destination, units.data(), units.size(), __func__);
    return destination;
}

char16_t* APS5_VABI u_strcat_nid_postfix(char16_t* destination, const char16_t* source) {
    if (!destination || !source) GuestFault_nid_no_patch(__func__);
    const auto endOffset = FindTerminatorOffset(destination, __func__);
    const auto units = ReadTerminated(source, __func__);
    WriteUnits(destination + endOffset, units.data(), units.size(), __func__);
    return destination;
}

char16_t* APS5_VABI u_strncat_nid_postfix(char16_t* destination, const char16_t* source, std::int32_t count) {
    if (count <= 0) return destination;
    if (!destination || !source) GuestFault_nid_no_patch(__func__);
    const auto endOffset = FindTerminatorOffset(destination, __func__);
    auto units = ReadBounded(source, static_cast<std::size_t>(count), false, __func__);
    units.push_back(0);
    WriteUnits(destination + endOffset, units.data(), units.size(), __func__);
    return destination;
}

char16_t* APS5_VABI u_memcpy_nid_postfix(char16_t* destination, const char16_t* source, std::int32_t count) {
    if (count > 0) {
        if (!destination || !source) GuestFault_nid_no_patch(__func__);
        Icu::MoveGuestUnits(destination, source, static_cast<std::size_t>(count), __func__);
    }
    return destination;
}

}
