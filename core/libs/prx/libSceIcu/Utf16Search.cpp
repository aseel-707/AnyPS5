#include "prx/libSceIcu/Utf16Search.hpp"
#include "unicode/ustring.h"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

bool Lead(char16_t value) { return value >= 0xd800 && value <= 0xdbff; }
bool Trail(char16_t value) { return value >= 0xdc00 && value <= 0xdfff; }
bool Surrogate(char16_t value) { return value >= 0xd800 && value <= 0xdfff; }

std::vector<char16_t> ReadOperand(const char16_t* operand, std::int32_t count, const char* caller) {
    constexpr std::uintptr_t Chunk = 0x1000;
    const auto address = reinterpret_cast<std::uintptr_t>(operand);
    const std::size_t limit = count >= 0 ? static_cast<std::size_t>(count) * sizeof(char16_t) : 0;
    std::vector<unsigned char> bytes;
    bool done = false;
    while (!done) {
        const std::size_t offset = bytes.size();
        std::size_t amount = Chunk - (address + offset) % Chunk;
        if (count >= 0) {
            amount = (std::min)(amount, limit - offset);
            if (!amount) break;
        }
        bytes.resize(offset + amount);
        const int saved = errno;
        const bool copied = GuestCopyIn_nid_no_patch(bytes.data() + offset, reinterpret_cast<const void*>(address + offset), amount);
        errno = saved;
        if (!copied) throw std::invalid_argument(std::string(caller) + ": unreadable operand");
        if (count >= 0) {
            done = bytes.size() == limit;
            continue;
        }
        for (std::size_t scanned = offset & ~std::size_t{1}; scanned + sizeof(char16_t) <= bytes.size(); scanned += sizeof(char16_t)) {
            char16_t unit = 0;
            std::memcpy(&unit, bytes.data() + scanned, sizeof(unit));
            if (unit != 0) continue;
            bytes.resize(scanned + sizeof(char16_t));
            done = true;
            break;
        }
    }
    std::vector<char16_t> units(bytes.size() / sizeof(char16_t) + (bytes.empty() ? 1 : 0));
    if (!bytes.empty()) std::memcpy(units.data(), bytes.data(), bytes.size());
    return units;
}

char16_t* Find(const char16_t* text, std::int32_t count, const char16_t* needle, std::int32_t needleCount,
               bool last, const char* caller) {
    const auto sub = ReadOperand(needle, needleCount, caller);
    const auto subLength = needleCount >= 0 ? needleCount : static_cast<std::int32_t>(sub.size() - 1);
    if (subLength == 0) return const_cast<char16_t*>(text);
    const auto units = ReadOperand(text, count, caller);
    const char16_t* found = last ? u_strFindLast(units.data(), count, sub.data(), needleCount)
                                 : u_strFindFirst(units.data(), count, sub.data(), needleCount);
    return found ? const_cast<char16_t*>(text) + (found - units.data()) : nullptr;
}

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() noexcept { errno = saved; }
};

class GuestUnitReader {
public:
    GuestUnitReader(const char16_t* guest, const char* caller, std::size_t limit = std::numeric_limits<std::size_t>::max())
        : guest_(guest), caller_(caller), limit_(limit) {}

    char16_t operator[](std::size_t index) {
        if (index < base_ || index - base_ >= count_) Load(index);
        return chunk_[index - base_];
    }

private:
    static constexpr std::size_t PageBytes = 0x1000;
    static constexpr std::size_t FirstChunkUnits = 16;

    void Load(std::size_t index) {
        const auto origin = reinterpret_cast<std::uintptr_t>(guest_);
        if (index > (std::numeric_limits<std::uintptr_t>::max() - origin) / sizeof(char16_t))
            GuestFault_nid_no_patch(caller_);
        const auto address = origin + index * sizeof(char16_t);
        const std::size_t pageUnits = (std::max)(std::size_t{1}, static_cast<std::size_t>((PageBytes - address % PageBytes) / sizeof(char16_t)));
        std::size_t count = (std::min)(pageUnits, chunkUnits_);
        if (index < limit_) count = (std::min)(count, limit_ - index);
        const ErrnoGuard saved;
        if (!GuestCopyIn_nid_no_patch(chunk_, reinterpret_cast<const void*>(address), count * sizeof(char16_t)))
            GuestFault_nid_no_patch(caller_);
        base_ = index;
        count_ = count;
        chunkUnits_ = (std::min)(chunkUnits_ * 2, PageBytes / sizeof(char16_t));
    }

    const char16_t* guest_;
    const char* caller_;
    std::size_t limit_;
    char16_t chunk_[PageBytes / sizeof(char16_t)];
    std::size_t base_ = 0;
    std::size_t count_ = 0;
    std::size_t chunkUnits_ = FirstChunkUnits;
};

bool Paired(GuestUnitReader& text, std::size_t position, std::int32_t count) {
    const auto unit = text[position];
    return (Lead(unit) && (count < 0 || position + 1 < static_cast<std::size_t>(count)) && Trail(text[position + 1])) ||
           (Trail(unit) && position != 0 && Lead(text[position - 1]));
}

std::int32_t Compare(const char16_t* first, const char16_t* second, std::int32_t count, const char* function) {
    if (first == second || count == 0) return 0;
    if (!first || !second) GuestFault_nid_no_patch(function);
    const auto limit = count > 0 ? static_cast<std::size_t>(count) : std::numeric_limits<std::size_t>::max();
    GuestUnitReader leftText(first, function, limit);
    GuestUnitReader rightText(second, function, limit);
    for (std::size_t position = 0; count < 0 || position < static_cast<std::size_t>(count); ++position) {
        std::int32_t left = leftText[position];
        std::int32_t right = rightText[position];
        if (left != right) {
            if (left >= 0xd800 && right >= 0xd800) {
                if (!Paired(leftText, position, count)) left -= 0x2800;
                if (!Paired(rightText, position, count)) right -= 0x2800;
            }
            return left - right;
        }
        if (left == 0) return 0;
    }
    return 0;
}

} // namespace

namespace Icu {

void MoveGuestUnits(char16_t* destination, const char16_t* source, std::size_t count, const char* function) {
    const auto to = reinterpret_cast<std::uintptr_t>(destination);
    const auto from = reinterpret_cast<std::uintptr_t>(source);
    if (count > (UINTPTR_MAX - (std::max)(to, from)) / sizeof(char16_t)) GuestFault_nid_no_patch(function);
    const bool backward = to > from && to - from < count * sizeof(char16_t);
    char16_t chunk[GuestChunkUnits];
    for (std::size_t done = 0; done < count;) {
        const auto units = (std::min)(count - done, GuestChunkUnits);
        const auto offset = backward ? count - done - units : done;
        const ErrnoGuard saved;
        if (!GuestCopyIn_nid_no_patch(chunk, source + offset, units * sizeof(char16_t)) ||
            !GuestCopyOut_nid_no_patch(destination + offset, chunk, units * sizeof(char16_t)))
            GuestFault_nid_no_patch(function);
        done += units;
    }
}

} // namespace Icu

extern "C" {

char16_t* APS5_VABI u_memmove_nid_postfix(char16_t* destination, const char16_t* source, std::int32_t count) {
    if (count <= 0) return destination;
    if (!destination || !source) GuestFault_nid_no_patch(__func__);
    Icu::MoveGuestUnits(destination, source, static_cast<std::size_t>(count), __func__);
    return destination;
}

char16_t* APS5_VABI u_memset_nid_postfix(char16_t* destination, char16_t value, std::int32_t count) {
    if (count <= 0) return destination;
    if (!destination) GuestFault_nid_no_patch(__func__);
    const auto total = static_cast<std::size_t>(count);
    const auto base = reinterpret_cast<std::uintptr_t>(destination);
    if (total > (UINTPTR_MAX - base) / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
    char16_t chunk[Icu::GuestChunkUnits];
    std::fill_n(chunk, (std::min)(total, Icu::GuestChunkUnits), value);
    for (std::size_t done = 0; done < total;) {
        const auto units = (std::min)(total - done, Icu::GuestChunkUnits);
        const ErrnoGuard saved;
        if (!GuestCopyOut_nid_no_patch(destination + done, chunk, units * sizeof(char16_t)))
            GuestFault_nid_no_patch(__func__);
        done += units;
    }
    return destination;
}

char16_t* APS5_VABI u_memchr_nid_postfix(const char16_t* text, char16_t value, std::int32_t count) {
    if (count <= 0 || (!text && Surrogate(value))) return nullptr;
    if (!text) GuestFault_nid_no_patch(__func__);
    const auto total = static_cast<std::size_t>(count);
    GuestUnitReader reader(text, __func__, total);
    char16_t previous = 0;
    for (std::size_t index = 0; index < total; ++index) {
        const auto current = reader[index];
        if (current == value &&
            !(Lead(value) && index + 1 < total && Trail(reader[index + 1])) &&
            !(Trail(value) && index > 0 && Lead(previous)))
            return const_cast<char16_t*>(text + index);
        previous = current;
    }
    return nullptr;
}

char16_t* APS5_VABI u_memrchr_nid_postfix(const char16_t* text, char16_t value, std::int32_t count) {
    if (count <= 0 || (!text && Surrogate(value))) return nullptr;
    if (!text) GuestFault_nid_no_patch(__func__);
    const auto base = reinterpret_cast<std::uintptr_t>(text);
    const auto total = static_cast<std::size_t>(count);
    if (total > (UINTPTR_MAX - base) / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
    constexpr auto chunkBytes = Icu::GuestChunkUnits * sizeof(char16_t);
    char16_t chunk[Icu::GuestChunkUnits];
    std::size_t start = total;
    const auto unit = [&](std::size_t index) {
        if (index < start) {
            const auto address = base + index * sizeof(char16_t);
            const auto unitsInPage = (address % chunkBytes) / sizeof(char16_t) + 1;
            const auto units = (std::min)(index + 1, unitsInPage);
            start = index + 1 - units;
            const auto* source = reinterpret_cast<const void*>(base + start * sizeof(char16_t));
            const ErrnoGuard saved;
            if (!GuestCopyIn_nid_no_patch(chunk, source, units * sizeof(char16_t)))
                GuestFault_nid_no_patch("u_memrchr");
        }
        return chunk[index - start];
    };
    char16_t following = 0;
    for (auto position = total; position != 0;) {
        const auto current = unit(--position);
        if (current == value &&
            !(Lead(value) && Trail(following)) &&
            !(Trail(value) && position != 0 && Lead(unit(position - 1))))
            return const_cast<char16_t*>(text + position);
        following = current;
    }
    return nullptr;
}

char16_t* APS5_VABI u_strchr_nid_postfix(const char16_t* text, char16_t value) {
    if (!text && Surrogate(value)) return nullptr;
    if (!text) GuestFault_nid_no_patch(__func__);
    GuestUnitReader reader(text, __func__);
    char16_t previous = 0;
    for (std::size_t index = 0;; ++index) {
        const auto current = reader[index];
        if (current == value &&
            !(Lead(value) && Trail(reader[index + 1])) &&
            !(Trail(value) && index > 0 && Lead(previous)))
            return const_cast<char16_t*>(text + index);
        if (current == 0) return nullptr;
        previous = current;
    }
}

char16_t* APS5_VABI u_strrchr_nid_postfix(const char16_t* text, char16_t value) {
    if (!text && Surrogate(value)) return nullptr;
    if (!text) GuestFault_nid_no_patch(__func__);
    GuestUnitReader reader(text, __func__);
    char16_t* found = nullptr;
    char16_t previous = 0;
    for (std::size_t index = 0;; ++index) {
        const auto current = reader[index];
        if (current == value &&
            !(Lead(value) && Trail(reader[index + 1])) &&
            !(Trail(value) && index > 0 && Lead(previous)))
            found = const_cast<char16_t*>(text + index);
        if (current == 0) return found;
        previous = current;
    }
}

char16_t* APS5_VABI u_strFindFirst_nid_postfix(const char16_t* text, std::int32_t count, const char16_t* needle, std::int32_t needleCount) {
    if (!needle || needleCount < -1) return const_cast<char16_t*>(text);
    if (!text || count < -1) return nullptr;
    return Find(text, count, needle, needleCount, false, __func__);
}

char16_t* APS5_VABI u_strFindLast_nid_postfix(const char16_t* text, std::int32_t count, const char16_t* needle, std::int32_t needleCount) {
    if (!needle || needleCount < -1) return const_cast<char16_t*>(text);
    if (!text || count < -1) return nullptr;
    return Find(text, count, needle, needleCount, true, __func__);
}

std::int32_t APS5_VABI u_strcmpCodePointOrder_nid_postfix(const char16_t* first, const char16_t* second) {
    return Compare(first, second, -1, __func__);
}

std::int32_t APS5_VABI u_strncmpCodePointOrder_nid_postfix(const char16_t* first, const char16_t* second, std::int32_t count) {
    return Compare(first, second, count, __func__);
}

}
