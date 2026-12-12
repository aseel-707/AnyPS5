#include "prx/libSceRegMgr/include/Api.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int SCE_REG_MGR_ERROR_INVALID_PARAM = static_cast<int>(0x80820001);
constexpr int SCE_REG_MGR_ERROR_NOT_FOUND = static_cast<int>(0x80820002);
constexpr int SCE_REG_MGR_ERROR_OUT_OF_MEMORY = static_cast<int>(0x80820003);
constexpr int SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL = static_cast<int>(0x80820004);
constexpr int SCE_REG_MGR_ERROR_INVALID_TYPE = static_cast<int>(0x80820006);
constexpr int SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM = static_cast<int>(0x800D0202);
constexpr int SCE_REG_MGR_NONSYS_ERROR_BUFFER_TOO_BIG = static_cast<int>(0x800D0208);
constexpr std::size_t SCE_REG_MGR_NONSYS_MAX_SIZE = 0x800;
constexpr std::size_t SCE_REG_MGR_MAX_STRING_SIZE = 1024 * 1024;
constexpr std::size_t SCE_REG_MGR_MAX_BINARY_SIZE = 1024 * 1024;
constexpr std::size_t SCE_REG_MGR_MAX_BACKUP_SIZE = 16 * 1024 * 1024;
constexpr std::uint32_t SCE_REG_MGR_MAX_BACKUP_ENTRIES = 65536;
constexpr std::size_t SCE_REG_MGR_MAX_DRV_HANDLES = 64;
constexpr std::size_t SCE_REG_MGR_MAX_DRV_SNAPSHOT_BYTES = 32 * 1024 * 1024;
constexpr std::size_t SCE_REG_MGR_MAX_LOG_ENTRIES = 256;
constexpr std::size_t SCE_REG_MGR_MAX_LOG_LINE_BYTES = 96;
constexpr std::uint32_t SCE_REG_MGR_VERSION = 0x01140001u;
constexpr std::uint32_t SCE_REG_MGR_BACKUP_MAGIC = 0x4D475241u;
constexpr std::uint32_t SCE_REG_MGR_BACKUP_FORMAT_VERSION = 1u;
constexpr std::uint32_t SCE_REG_MGR_BACKUP_TAG_PS5 = 1u;
constexpr std::uint32_t SCE_REG_MGR_BACKUP_TAG_GKP = 2u;
constexpr std::uint32_t SCE_REG_MGR_BACKUP_TAG_PS4 = 3u;
constexpr std::size_t SCE_REG_MGR_BACKUP_HEADER_SIZE = 20;
constexpr std::size_t SCE_REG_MGR_BACKUP_ENTRY_HEADER_SIZE = 13;

enum EntryType {
    TypeInt = 0,
    TypeStr = 1,
    TypeBin = 2,
};

struct RegEntry {
    EntryType type = TypeInt;
    int32_t intVal = 0;
    std::string strVal;
    std::vector<uint8_t> binVal;
    uint8_t changedMask = 0;
    bool present = false;
};

struct SnapshotEntry {
    std::int64_t key = 0;
    EntryType type = TypeInt;
    std::int32_t intVal = 0;
    std::string strVal;
    std::vector<std::uint8_t> binVal;
};

struct DriverSnapshot {
    std::vector<SnapshotEntry> entries;
    std::size_t approxBytes = 0;
};

struct LogRecord {
    std::array<char, SCE_REG_MGR_MAX_LOG_LINE_BYTES> text;
    std::size_t length;
};

struct RegionMapping {
    std::int32_t code;
    const char* name;
};

constexpr std::array<RegionMapping, 12> kRegionTable = {{
    {1, "J1"},
    {2, "UC2"},
    {3, "E1"},
    {4, "U1"},
    {5, "A1"},
    {6, "H1"},
    {7, "KR2"},
    {8, "TW1"},
    {9, "RU3"},
    {10, "MX2"},
    {11, "AU1"},
    {12, "CN1"},
}};

constexpr std::array<const char*, 2> kRegistryFiles = {{
    "system.dreg",
    "system.ireg",
}};

struct ErrnoGuard {
    int saved = errno;
    ErrnoGuard() = default;
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
    ~ErrnoGuard() { errno = saved; }
};

bool CopyOutReg(void* out, const void* src, std::size_t size) {
    ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(out, src, size);
}

bool CopyInReg(void* dst, const void* src, std::size_t size) {
    ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(dst, src, size);
}

bool IsKnownConsumer(std::uint32_t consumer) {
    const std::uint32_t index = consumer - 0x0d010001u;
    return (index < 32u && (((0x8000808bu >> index) & 1u) != 0u)) || consumer == 0x0d890080u;
}

std::uint32_t ComputeFnv1a32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t hash = 2166136261u;
    for (std::size_t index = 0; index < size; ++index) {
        hash ^= data[index];
        hash *= 16777619u;
    }
    return hash;
}

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
}

void AppendLe64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffu));
    }
}

std::uint32_t ReadLe32(const std::uint8_t* data) {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

std::uint64_t ReadLe64(const std::uint8_t* data) {
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index) {
        value |= static_cast<std::uint64_t>(data[index]) << (index * 8);
    }
    return value;
}

bool CopyInBoundedCString(const char* source, std::size_t maxLen, std::string& out) {
    if (source == nullptr) return false;
    out.clear();
    ErrnoGuard guard;
    const auto address = reinterpret_cast<std::uintptr_t>(source);
    std::array<char, 64> chunk{};
    for (std::size_t offset = 0; offset <= maxLen;) {
        if (offset > UINTPTR_MAX - address) return false;
        const std::size_t remaining = maxLen + 1 - offset;
        const std::size_t count = std::min(remaining, chunk.size());
        const auto current = address + offset;
        if (count - 1 <= UINTPTR_MAX - current &&
            GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const void*>(current), count)) {
            const auto end = std::find(chunk.begin(), chunk.begin() + count, '\0');
            out.append(chunk.data(), static_cast<std::size_t>(end - chunk.begin()));
            if (end != chunk.begin() + count) return true;
            offset += count;
        } else {
            for (std::size_t index = 0; index < count; ++index) {
                char character = 0;
                if (index > UINTPTR_MAX - current ||
                    !GuestCopyIn_nid_no_patch(&character, reinterpret_cast<const void*>(current + index), 1)) {
                    return false;
                }
                if (character == '\0') return true;
                out.push_back(character);
            }
            offset += count;
        }
    }
    return false;
}

class RegistryStore {
public:
    RegistryStore() = default;

    int getInt(int64_t key, int32_t* out) {
        if (out == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end() || !it->second.present) return SCE_REG_MGR_ERROR_NOT_FOUND;
        if (it->second.type != TypeInt) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        const int32_t val = it->second.intVal;
        return CopyOutReg(out, &val, sizeof(val)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int getStr(int64_t key, char* out, int len) {
        if (out == nullptr || len < 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end() || !it->second.present) return SCE_REG_MGR_ERROR_NOT_FOUND;
        if (it->second.type != TypeStr) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        if (static_cast<size_t>(len) <= it->second.strVal.size()) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        return CopyOutReg(out, it->second.strVal.c_str(), it->second.strVal.size() + 1) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int getBin(int64_t key, void* out, int size) {
        if (out == nullptr || size < 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end() || !it->second.present) return SCE_REG_MGR_ERROR_NOT_FOUND;
        if (it->second.type != TypeBin) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        if (static_cast<size_t>(size) < it->second.binVal.size()) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        return CopyOutReg(out, it->second.binVal.data(), it->second.binVal.size()) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int checkIntVal(int64_t key, int32_t value) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end() || !it->second.present) return SCE_REG_MGR_ERROR_NOT_FOUND;
        if (it->second.type != TypeInt) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        return it->second.intVal == value ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int setInt(int64_t key, int32_t value) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto [it, inserted] = entries_.try_emplace(key);
        RegEntry& entry = it->second;
        if (!inserted && entry.present && entry.type != TypeInt) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        const bool changed = inserted || !entry.present || entry.intVal != value;
        entry.type = TypeInt;
        entry.intVal = value;
        entry.strVal.clear();
        entry.binVal.clear();
        entry.present = true;
        if (changed) {
            entry.changedMask = 0xff;
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("SET_INT", key);
        }
        return 0;
    }

    int setStr(int64_t key, const char* value, size_t length) {
        if (value == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it != entries_.end() && it->second.present && it->second.type != TypeStr) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        std::array<char, 256> bytes;
        std::string text;
        {
            ErrnoGuard guard;
            const auto address = reinterpret_cast<std::uintptr_t>(value);
            for (std::size_t offset = 0; offset < length;) {
                if (text.size() > SCE_REG_MGR_MAX_STRING_SIZE || offset > UINTPTR_MAX - address) {
                    return SCE_REG_MGR_ERROR_INVALID_PARAM;
                }
                const std::size_t count = std::min({length - offset, bytes.size(),
                    SCE_REG_MGR_MAX_STRING_SIZE + 1 - text.size()});
                const auto current = address + offset;
                if (count - 1 <= UINTPTR_MAX - current && GuestCopyIn_nid_no_patch(bytes.data(),
                        reinterpret_cast<const void*>(current), count)) {
                    const auto end = std::find(bytes.begin(), bytes.begin() + count, '\0');
                    text.append(bytes.data(), static_cast<std::size_t>(end - bytes.begin()));
                    if (end != bytes.begin() + count) break;
                    offset += count;
                } else {
                    bool terminated = false;
                    for (std::size_t index = 0; index < count; ++index) {
                        char character = 0;
                        if (index > UINTPTR_MAX - current || !GuestCopyIn_nid_no_patch(&character,
                                reinterpret_cast<const void*>(current + index), 1)) {
                            return SCE_REG_MGR_ERROR_INVALID_PARAM;
                        }
                        if (character == '\0') {
                            terminated = true;
                            break;
                        }
                        text.push_back(character);
                    }
                    if (terminated) break;
                    offset += count;
                }
            }
        }
        if (text.size() > SCE_REG_MGR_MAX_STRING_SIZE) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (it == entries_.end()) {
            RegEntry entry;
            entry.type = TypeStr;
            entry.strVal = std::move(text);
            entry.changedMask = 0xff;
            entry.present = true;
            entries_.emplace(key, std::move(entry));
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("SET_STR", key);
            return 0;
        }
        RegEntry& entry = it->second;
        const bool changed = !entry.present || entry.strVal != text;
        entry.type = TypeStr;
        entry.intVal = 0;
        if (changed) {
            entry.strVal = std::move(text);
            entry.changedMask = 0xff;
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("SET_STR", key);
        }
        entry.binVal.clear();
        entry.present = true;
        return 0;
    }

    int setBin(int64_t key, const void* value, size_t size) {
        if (value == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it != entries_.end() && it->second.present && it->second.type != TypeBin) return SCE_REG_MGR_ERROR_INVALID_TYPE;
        if (size > SCE_REG_MGR_MAX_BINARY_SIZE) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::array<std::uint8_t, 256> stackBytes;
        std::vector<std::uint8_t> heapBytes;
        std::uint8_t* data = stackBytes.data();
        if (size > stackBytes.size()) {
            heapBytes.resize(size);
            data = heapBytes.data();
        }
        if (!CopyInReg(data, value, size)) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (it == entries_.end()) {
            RegEntry entry;
            entry.type = TypeBin;
            if (!heapBytes.empty()) entry.binVal = std::move(heapBytes);
            else entry.binVal.assign(data, data + size);
            entry.changedMask = 0xff;
            entry.present = true;
            entries_.emplace(key, std::move(entry));
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("SET_BIN", key);
            return 0;
        }
        RegEntry& entry = it->second;
        const bool changed = !entry.present || entry.binVal.size() != size ||
                             (size != 0 && std::memcmp(entry.binVal.data(), data, size) != 0);
        entry.type = TypeBin;
        entry.intVal = 0;
        entry.strVal.clear();
        if (changed) {
            if (!heapBytes.empty()) entry.binVal = std::move(heapBytes);
            else entry.binVal.assign(data, data + size);
            entry.changedMask = 0xff;
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("SET_BIN", key);
        }
        entry.present = true;
        return 0;
    }

    int resetVal(uint32_t key) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it != entries_.end() && it->second.present) {
            it->second.present = false;
            std::string().swap(it->second.strVal);
            std::vector<uint8_t>().swap(it->second.binVal);
            it->second.changedMask = 0xff;
            invalidateDrvSnapshotCacheLocked();
            recordMutationLocked("RESET_VAL", key);
        }
        return 0;
    }

    int isChange(uint32_t key, uint32_t consumer) {
        if (!IsKnownConsumer(consumer)) return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it == entries_.end()) return 0;
        const auto mask = static_cast<uint8_t>(consumer);
        const bool changed = (it->second.changedMask & mask) != 0;
        it->second.changedMask &= static_cast<uint8_t>(~mask);
        return changed ? 1 : 0;
    }

    int evtGetCnt(std::uint32_t consumer, std::int32_t* outCount) {
        if (outCount == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::int32_t count = 0;
        if (IsKnownConsumer(consumer)) {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto mask = static_cast<std::uint8_t>(consumer);
            for (const auto& [key, entry] : entries_) {
                if (key >= 0 && key <= static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()) &&
                    (entry.changedMask & mask) != 0) {
                    if (count < std::numeric_limits<std::int32_t>::max()) ++count;
                }
            }
        }
        return CopyOutReg(outCount, &count, sizeof(count)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int evtGetRegId(std::uint32_t consumer, std::uint32_t* outRegIds, std::int32_t maxCount, std::int32_t* outCount) {
        if (outCount == nullptr || maxCount < 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (maxCount > 0 && outRegIds == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (!IsKnownConsumer(consumer) || maxCount == 0) {
            const std::int32_t zero = 0;
            return CopyOutReg(outCount, &zero, sizeof(zero)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        const auto mask = static_cast<std::uint8_t>(consumer);
        std::vector<std::uint32_t> keys;
        for (const auto& [key, entry] : entries_) {
            if (key >= 0 && key <= static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()) &&
                (entry.changedMask & mask) != 0) {
                keys.push_back(static_cast<std::uint32_t>(key));
            }
        }
        std::sort(keys.begin(), keys.end());
        const std::size_t take = std::min(keys.size(), static_cast<std::size_t>(maxCount));
        if (take > 0 && !CopyOutReg(outRegIds, keys.data(), take * sizeof(std::uint32_t))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        const auto written = static_cast<std::int32_t>(take);
        if (!CopyOutReg(outCount, &written, sizeof(written))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        for (std::size_t index = 0; index < take; ++index) {
            auto it = entries_.find(static_cast<std::int64_t>(keys[index]));
            if (it != entries_.end()) {
                it->second.changedMask &= static_cast<std::uint8_t>(~mask);
            }
        }
        return 0;
    }

    int backupNeedMem(std::size_t* outSize) {
        if (outSize == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t needed = 0;
        if (!computeBackupSizeLocked(needed)) return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
        return CopyOutReg(outSize, &needed, sizeof(needed)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int backupPullData(std::uint32_t tag, void* buffer, std::size_t size, std::size_t* outWritten) {
        if (buffer == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t needed = 0;
        if (!computeBackupSizeLocked(needed)) return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
        if (size < needed) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        std::vector<std::uint8_t> image;
        if (!serializeBackupLocked(tag, image)) return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
        if (!CopyOutReg(buffer, image.data(), image.size())) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (outWritten != nullptr) {
            const std::size_t written = image.size();
            if (!CopyOutReg(outWritten, &written, sizeof(written))) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        return 0;
    }

    [[gnu::noinline]] static bool parseBackupImage(
        std::uint32_t expectedTag,
        const std::vector<std::uint8_t>& image,
        std::unordered_map<std::int64_t, RegEntry>& restored) {
        const std::uint32_t magic = ReadLe32(image.data());
        const std::uint32_t version = ReadLe32(image.data() + 4);
        const std::uint32_t tag = ReadLe32(image.data() + 8);
        const std::uint32_t entryCount = ReadLe32(image.data() + 12);
        const std::uint32_t checksum = ReadLe32(image.data() + 16);
        if (magic != SCE_REG_MGR_BACKUP_MAGIC || version != SCE_REG_MGR_BACKUP_FORMAT_VERSION ||
            tag != expectedTag || entryCount > SCE_REG_MGR_MAX_BACKUP_ENTRIES) {
            return false;
        }
        const std::uint32_t computed = ComputeFnv1a32(image.data() + SCE_REG_MGR_BACKUP_HEADER_SIZE,
            image.size() - SCE_REG_MGR_BACKUP_HEADER_SIZE);
        if (computed != checksum) return false;

        restored.reserve(entryCount);
        std::size_t offset = SCE_REG_MGR_BACKUP_HEADER_SIZE;
        for (std::uint32_t index = 0; index < entryCount; ++index) {
            if (image.size() - offset < SCE_REG_MGR_BACKUP_ENTRY_HEADER_SIZE) {
                return false;
            }
            const auto key = static_cast<std::int64_t>(ReadLe64(image.data() + offset));
            const std::uint8_t rawType = image[offset + 8];
            const std::uint32_t payloadSize = ReadLe32(image.data() + offset + 9);
            offset += SCE_REG_MGR_BACKUP_ENTRY_HEADER_SIZE;
            if (image.size() - offset < payloadSize) return false;
            auto [it, inserted] = restored.try_emplace(key);
            if (!inserted) return false;
            RegEntry& entry = it->second;
            entry.present = true;
            entry.changedMask = 0xff;
            if (rawType == static_cast<std::uint8_t>(TypeInt)) {
                if (payloadSize != sizeof(std::int32_t)) return false;
                entry.type = TypeInt;
                entry.intVal = static_cast<std::int32_t>(ReadLe32(image.data() + offset));
            } else if (rawType == static_cast<std::uint8_t>(TypeStr)) {
                if (payloadSize > SCE_REG_MGR_MAX_STRING_SIZE) return false;
                entry.type = TypeStr;
                entry.strVal.assign(reinterpret_cast<const char*>(image.data() + offset), payloadSize);
            } else if (rawType == static_cast<std::uint8_t>(TypeBin)) {
                if (payloadSize > SCE_REG_MGR_MAX_BINARY_SIZE) return false;
                entry.type = TypeBin;
                entry.binVal.assign(image.data() + offset, image.data() + offset + payloadSize);
            } else {
                return false;
            }
            offset += payloadSize;
        }
        return offset == image.size();
    }

    int backupPushData(std::uint32_t expectedTag, const void* buffer, std::size_t size) {
        if (buffer == nullptr || size < SCE_REG_MGR_BACKUP_HEADER_SIZE || size > SCE_REG_MGR_MAX_BACKUP_SIZE) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        std::vector<std::uint8_t> image(size);
        if (!CopyInReg(image.data(), buffer, size)) return SCE_REG_MGR_ERROR_INVALID_PARAM;

        std::unordered_map<std::int64_t, RegEntry> restored;
        if (!parseBackupImage(expectedTag, image, restored)) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        entries_ = std::move(restored);
        invalidateDrvSnapshotCacheLocked();
        recordMutationLocked("BACKUP_PUSH", 0);
        return 0;
    }

    int getUpdateCount() {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<int>(updateCount_);
    }

    int getEntryCount() {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<int>(presentEntryCountLocked());
    }

    int drvDataOpen(std::int32_t* outHandle) {
        if (outHandle == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        if (drvSnapshots_.size() >= SCE_REG_MGR_MAX_DRV_HANDLES) return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
        std::shared_ptr<const DriverSnapshot> snapshot;
        bool isNewSnapshot = false;
        if (cachedDrvSnapshotGen_ == entriesGeneration_) {
            snapshot = cachedDrvSnapshot_.lock();
        }
        if (!snapshot) {
            std::size_t neededBytes = 0;
            if (!computeDrvSnapshotBytesLocked(neededBytes) ||
                neededBytes > SCE_REG_MGR_MAX_DRV_SNAPSHOT_BYTES ||
                retainedDrvSnapshotBytes_ > SCE_REG_MGR_MAX_DRV_SNAPSHOT_BYTES - neededBytes) {
                return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
            }
            auto built = std::make_shared<DriverSnapshot>();
            built->entries.reserve(presentEntryCountLocked());
            for (const auto& [key, entry] : entries_) {
                if (!entry.present) continue;
                SnapshotEntry item;
                item.key = key;
                item.type = entry.type;
                item.intVal = entry.intVal;
                item.strVal = entry.strVal;
                item.binVal = entry.binVal;
                built->entries.push_back(std::move(item));
            }
            std::sort(built->entries.begin(), built->entries.end(),
                [](const SnapshotEntry& lhs, const SnapshotEntry& rhs) {
                    return lhs.key < rhs.key;
                });
            built->approxBytes = neededBytes;
            snapshot = std::move(built);
            isNewSnapshot = true;
        }
        std::int32_t handle = nextDrvHandle_;
        while (handle <= 0 || drvSnapshots_.find(handle) != drvSnapshots_.end()) {
            handle = (handle == std::numeric_limits<std::int32_t>::max()) ? 1 : handle + 1;
        }
        auto [insertedIt, inserted] = drvSnapshots_.emplace(handle, snapshot);
        if (!inserted) return SCE_REG_MGR_ERROR_OUT_OF_MEMORY;
        bool committed = false;
        struct SnapshotRollback {
            std::unordered_map<std::int32_t, std::shared_ptr<const DriverSnapshot>>& map;
            std::unordered_map<std::int32_t, std::shared_ptr<const DriverSnapshot>>::iterator it;
            bool& committed;
            ~SnapshotRollback() {
                if (!committed) map.erase(it);
            }
        } rollback{drvSnapshots_, insertedIt, committed};
        if (!CopyOutReg(outHandle, &handle, sizeof(handle))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        committed = true;
        if (isNewSnapshot) {
            retainedDrvSnapshotBytes_ += snapshot->approxBytes;
            cachedDrvSnapshot_ = snapshot;
            cachedDrvSnapshotGen_ = entriesGeneration_;
        }
        nextDrvHandle_ = (handle == std::numeric_limits<std::int32_t>::max()) ? 1 : handle + 1;
        return 0;
    }

    int drvDataCheckGet(std::int32_t handle, std::int32_t index, std::int64_t* outKey,
                        std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize) {
        if (handle <= 0 || index < 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = drvSnapshots_.find(handle);
        if (it == drvSnapshots_.end() || !it->second) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (static_cast<std::size_t>(index) >= it->second->entries.size()) return SCE_REG_MGR_ERROR_NOT_FOUND;
        const SnapshotEntry& item = it->second->entries[static_cast<std::size_t>(index)];
        const std::size_t payloadSize = snapshotPayloadSize(item);
        if (outData != nullptr && size < payloadSize) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        if (outKey != nullptr && !CopyOutReg(outKey, &item.key, sizeof(item.key))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outType != nullptr) {
            const auto typeVal = static_cast<std::int32_t>(item.type);
            if (!CopyOutReg(outType, &typeVal, sizeof(typeVal))) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outSize != nullptr && !CopyOutReg(outSize, &payloadSize, sizeof(payloadSize))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outData != nullptr && !copySnapshotPayloadOut(item, outData)) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        return 0;
    }

    int drvDataClose(std::int32_t handle) {
        if (handle <= 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = drvSnapshots_.find(handle);
        if (it == drvSnapshots_.end()) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::shared_ptr<const DriverSnapshot> released = std::move(it->second);
        drvSnapshots_.erase(it);
        if (released && released.use_count() == 1) {
            if (retainedDrvSnapshotBytes_ >= released->approxBytes) {
                retainedDrvSnapshotBytes_ -= released->approxBytes;
            } else {
                retainedDrvSnapshotBytes_ = 0;
            }
        }
        return 0;
    }

    int toolDataCheckGet(std::int64_t key, std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end() || !it->second.present) return SCE_REG_MGR_ERROR_NOT_FOUND;
        const RegEntry& entry = it->second;
        const std::size_t payloadSize = entryPayloadSize(entry);
        if (outData != nullptr && size < payloadSize) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        if (outType != nullptr) {
            const auto typeVal = static_cast<std::int32_t>(entry.type);
            if (!CopyOutReg(outType, &typeVal, sizeof(typeVal))) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outSize != nullptr && !CopyOutReg(outSize, &payloadSize, sizeof(payloadSize))) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outData != nullptr && !copyEntryPayloadOut(entry, outData)) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        return 0;
    }

    int toolGetInfo(void* outInfo, std::size_t size) {
        if (outInfo == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        if (size < sizeof(SceRegMgrToolInfo)) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        SceRegMgrToolInfo info{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            info.version = SCE_REG_MGR_VERSION;
            info.entryCount = static_cast<std::uint32_t>(presentEntryCountLocked());
            info.updateCount = updateCount_;
            info.initLevel = initLevel_;
            info.hddStopped = hddStopped_ ? 1u : 0u;
            info.initReinst = initReinst_ ? 1u : 0u;
            info.loggingEnabled = loggingEnabled_ ? 1u : 0u;
            info.logCount = static_cast<std::uint32_t>(logCount_);
        }
        return CopyOutReg(outInfo, &info, sizeof(info)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
    }

    int logStart() {
        std::lock_guard<std::mutex> lock(mutex_);
        loggingEnabled_ = true;
        appendLogLocked("LOG_START", 9);
        return 0;
    }

    int logPull(char* outBuffer, std::size_t size, std::size_t* outWritten) {
        if (outBuffer == nullptr || size == 0) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        std::string combined;
        std::size_t drained = 0;
        for (std::size_t index = 0; index < logCount_; ++index) {
            const LogRecord& record = logRing_[(logHead_ + index) % SCE_REG_MGR_MAX_LOG_ENTRIES];
            const std::size_t addLen = record.length + 1;
            if (combined.size() + addLen >= size) {
                if (drained == 0) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
                break;
            }
            combined.append(record.text.data(), record.length);
            combined.push_back('\n');
            ++drained;
        }
        if (!CopyOutReg(outBuffer, combined.c_str(), combined.size() + 1)) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outWritten != nullptr) {
            const std::size_t written = combined.size();
            if (!CopyOutReg(outWritten, &written, sizeof(written))) {
                return SCE_REG_MGR_ERROR_INVALID_PARAM;
            }
        }
        logHead_ = (logHead_ + drained) % SCE_REG_MGR_MAX_LOG_ENTRIES;
        logCount_ -= drained;
        return 0;
    }

    int printInfo(char* outBuffer, std::size_t size, std::size_t* outWritten) {
        std::string summary;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            char buffer[160]{};
            const int written = std::snprintf(
                buffer,
                sizeof(buffer),
                "version=0x%08x entries=%u updates=%u initLevel=%d hddStopped=%u logging=%u",
                SCE_REG_MGR_VERSION,
                static_cast<unsigned>(presentEntryCountLocked()),
                static_cast<unsigned>(updateCount_),
                static_cast<int>(initLevel_),
                hddStopped_ ? 1u : 0u,
                loggingEnabled_ ? 1u : 0u);
            if (written > 0) summary.assign(buffer, static_cast<std::size_t>(written));
        }
        if (outBuffer == nullptr) {
            if (outWritten == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
            const std::size_t needed = summary.size() + 1;
            return CopyOutReg(outWritten, &needed, sizeof(needed)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (size <= summary.size()) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
        if (!CopyOutReg(outBuffer, summary.c_str(), summary.size() + 1)) {
            return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        if (outWritten != nullptr) {
            const std::size_t written = summary.size();
            if (!CopyOutReg(outWritten, &written, sizeof(written))) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
        return 0;
    }

    int setInitLevel(std::int32_t level) {
        if (level < 0 || level > 3) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        initLevel_ = level;
        recordMutationLocked("SET_INIT_LEVEL", level);
        return 0;
    }

    int cntlStart() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!hasNvsSnapshot_) {
            captureNvsSnapshotLocked();
        }
        hddStopped_ = false;
        recordMutationLocked("CNTL_START", 0);
        return 0;
    }

    int cntlStopHdd() {
        std::lock_guard<std::mutex> lock(mutex_);
        captureNvsSnapshotLocked();
        hddStopped_ = true;
        recordMutationLocked("CNTL_STOP_HDD", 0);
        return 0;
    }

    int cntlDeleteReg() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        invalidateDrvSnapshotCacheLocked();
        recordMutationLocked("CNTL_DELETE_REG", 0);
        return 0;
    }

    int cntSetInitReinst(std::int32_t enabled) {
        if (enabled != 0 && enabled != 1) return SCE_REG_MGR_ERROR_INVALID_PARAM;
        std::lock_guard<std::mutex> lock(mutex_);
        initReinst_ = (enabled != 0);
        recordMutationLocked("CNT_SET_INIT_REINST", enabled);
        return 0;
    }

    int recoverRegNvs() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!hasNvsSnapshot_) return SCE_REG_MGR_ERROR_NOT_FOUND;
        std::unordered_map<int64_t, RegEntry> staged = nvsSnapshot_;
        for (auto& [key, entry] : staged) {
            (void)key;
            if (entry.present) entry.changedMask = 0xff;
        }
        entries_.swap(staged);
        invalidateDrvSnapshotCacheLocked();
        hddStopped_ = false;
        recordMutationLocked("RECOVER_REG_NVS", 0);
        return 0;
    }

private:
    static std::size_t entryPayloadSize(const RegEntry& entry) {
        if (entry.type == TypeInt) return sizeof(std::int32_t);
        if (entry.type == TypeStr) return entry.strVal.size() + 1;
        return entry.binVal.size();
    }

    static std::size_t snapshotPayloadSize(const SnapshotEntry& entry) {
        if (entry.type == TypeInt) return sizeof(std::int32_t);
        if (entry.type == TypeStr) return entry.strVal.size() + 1;
        return entry.binVal.size();
    }

    static bool copyEntryPayloadOut(const RegEntry& entry, void* outData) {
        if (entry.type == TypeInt) {
            return CopyOutReg(outData, &entry.intVal, sizeof(entry.intVal));
        }
        if (entry.type == TypeStr) {
            return CopyOutReg(outData, entry.strVal.c_str(), entry.strVal.size() + 1);
        }
        if (entry.binVal.empty()) return true;
        return CopyOutReg(outData, entry.binVal.data(), entry.binVal.size());
    }

    static bool copySnapshotPayloadOut(const SnapshotEntry& entry, void* outData) {
        if (entry.type == TypeInt) {
            return CopyOutReg(outData, &entry.intVal, sizeof(entry.intVal));
        }
        if (entry.type == TypeStr) {
            return CopyOutReg(outData, entry.strVal.c_str(), entry.strVal.size() + 1);
        }
        if (entry.binVal.empty()) return true;
        return CopyOutReg(outData, entry.binVal.data(), entry.binVal.size());
    }

    std::size_t presentEntryCountLocked() const {
        std::size_t count = 0;
        for (const auto& [key, entry] : entries_) {
            (void)key;
            if (entry.present) ++count;
        }
        return count;
    }

    bool computeBackupSizeLocked(std::size_t& outSize) const {
        std::size_t total = SCE_REG_MGR_BACKUP_HEADER_SIZE;
        std::size_t count = 0;
        for (const auto& [key, entry] : entries_) {
            (void)key;
            if (!entry.present) continue;
            if (++count > SCE_REG_MGR_MAX_BACKUP_ENTRIES) return false;
            std::size_t payload = 0;
            if (entry.type == TypeInt) payload = sizeof(std::int32_t);
            else if (entry.type == TypeStr) payload = entry.strVal.size();
            else payload = entry.binVal.size();
            const std::size_t entryBytes = SCE_REG_MGR_BACKUP_ENTRY_HEADER_SIZE + payload;
            if (entryBytes > SCE_REG_MGR_MAX_BACKUP_SIZE - total) return false;
            total += entryBytes;
        }
        outSize = total;
        return true;
    }

    bool serializeBackupLocked(std::uint32_t tag, std::vector<std::uint8_t>& out) const {
        std::size_t totalSize = 0;
        if (!computeBackupSizeLocked(totalSize)) return false;
        std::vector<std::pair<std::int64_t, const RegEntry*>> ordered;
        for (const auto& [key, entry] : entries_) {
            if (entry.present) ordered.emplace_back(key, &entry);
        }
        std::sort(ordered.begin(), ordered.end(), [](const auto& lhs, const auto& rhs) {
            return lhs.first < rhs.first;
        });
        out.clear();
        out.reserve(totalSize);
        AppendLe32(out, SCE_REG_MGR_BACKUP_MAGIC);
        AppendLe32(out, SCE_REG_MGR_BACKUP_FORMAT_VERSION);
        AppendLe32(out, tag);
        AppendLe32(out, static_cast<std::uint32_t>(ordered.size()));
        AppendLe32(out, 0u);
        for (const auto& [key, entry] : ordered) {
            AppendLe64(out, static_cast<std::uint64_t>(key));
            out.push_back(static_cast<std::uint8_t>(entry->type));
            if (entry->type == TypeInt) {
                AppendLe32(out, sizeof(std::int32_t));
                AppendLe32(out, static_cast<std::uint32_t>(entry->intVal));
            } else if (entry->type == TypeStr) {
                AppendLe32(out, static_cast<std::uint32_t>(entry->strVal.size()));
                out.insert(out.end(), entry->strVal.begin(), entry->strVal.end());
            } else {
                AppendLe32(out, static_cast<std::uint32_t>(entry->binVal.size()));
                out.insert(out.end(), entry->binVal.begin(), entry->binVal.end());
            }
        }
        const std::uint32_t checksum = ComputeFnv1a32(out.data() + SCE_REG_MGR_BACKUP_HEADER_SIZE,
            out.size() - SCE_REG_MGR_BACKUP_HEADER_SIZE);
        out[16] = static_cast<std::uint8_t>(checksum & 0xffu);
        out[17] = static_cast<std::uint8_t>((checksum >> 8) & 0xffu);
        out[18] = static_cast<std::uint8_t>((checksum >> 16) & 0xffu);
        out[19] = static_cast<std::uint8_t>((checksum >> 24) & 0xffu);
        return true;
    }

    void invalidateDrvSnapshotCacheLocked() noexcept {
        ++entriesGeneration_;
        cachedDrvSnapshot_.reset();
    }

    bool computeDrvSnapshotBytesLocked(std::size_t& outBytes) const noexcept {
        std::size_t total = 0;
        for (const auto& [key, entry] : entries_) {
            (void)key;
            if (!entry.present) continue;
            const std::size_t payload =
                (entry.type == TypeStr) ? entry.strVal.size() :
                (entry.type == TypeBin) ? entry.binVal.size() : 0u;
            const std::size_t itemBytes = sizeof(SnapshotEntry) + payload;
            if (itemBytes > std::numeric_limits<std::size_t>::max() - total) return false;
            total += itemBytes;
        }
        outBytes = total;
        return true;
    }

    void captureNvsSnapshotLocked() {
        std::unordered_map<int64_t, RegEntry> staged;
        staged.reserve(presentEntryCountLocked());
        for (const auto& [key, entry] : entries_) {
            if (entry.present) staged.emplace(key, entry);
        }
        nvsSnapshot_.swap(staged);
        hasNvsSnapshot_ = true;
    }

    void appendLogLocked(const char* message, std::size_t length) noexcept {
        if (!loggingEnabled_ || message == nullptr) return;
        const std::size_t clamped = std::min(length, logRing_[0].text.size() - 1);
        std::size_t slot = 0;
        if (logCount_ >= SCE_REG_MGR_MAX_LOG_ENTRIES) {
            slot = logHead_;
            logHead_ = (logHead_ + 1) % SCE_REG_MGR_MAX_LOG_ENTRIES;
        } else {
            slot = (logHead_ + logCount_) % SCE_REG_MGR_MAX_LOG_ENTRIES;
            ++logCount_;
        }
        LogRecord& record = logRing_[slot];
        std::memcpy(record.text.data(), message, clamped);
        record.text[clamped] = '\0';
        record.length = clamped;
    }

    [[gnu::noinline]] void recordMutationLocked(const char* op, std::int64_t key) noexcept {
        ++updateCount_;
        if (!loggingEnabled_) return;
        char buffer[SCE_REG_MGR_MAX_LOG_LINE_BYTES]{};
        const int written = std::snprintf(buffer, sizeof(buffer), "%s:0x%llx",
            op, static_cast<unsigned long long>(static_cast<std::uint64_t>(key)));
        if (written > 0) {
            const std::size_t len = std::min(static_cast<std::size_t>(written), sizeof(buffer) - 1);
            appendLogLocked(buffer, len);
        }
    }

    std::mutex mutex_;
    std::unordered_map<int64_t, RegEntry> entries_;
    std::unordered_map<std::int32_t, std::shared_ptr<const DriverSnapshot>> drvSnapshots_;
    std::weak_ptr<const DriverSnapshot> cachedDrvSnapshot_;
    std::uint64_t entriesGeneration_ = 0;
    std::uint64_t cachedDrvSnapshotGen_ = 0;
    std::size_t retainedDrvSnapshotBytes_ = 0;
    std::unordered_map<int64_t, RegEntry> nvsSnapshot_;
    std::array<LogRecord, SCE_REG_MGR_MAX_LOG_ENTRIES> logRing_;
    std::size_t logHead_ = 0;
    std::size_t logCount_ = 0;
    std::uint32_t updateCount_ = 0;
    std::int32_t nextDrvHandle_ = 1;
    std::int32_t initLevel_ = 0;
    bool hddStopped_ = false;
    bool initReinst_ = false;
    bool loggingEnabled_ = false;
    bool hasNvsSnapshot_ = false;
};

RegistryStore gStore;

} // namespace

extern "C" {

int APS5_VABI sceRegMgrGetBin(std::int64_t optionId, void* data, int size) {
    return gStore.getBin(optionId, data, size);
}

int APS5_VABI sceRegMgrGetInt(std::int64_t optionId, int32_t* outInt) {
    return gStore.getInt(optionId, outInt);
}

int APS5_VABI sceRegMgrGetStr(std::int64_t optionId, char* outString, int stringLength) {
    return gStore.getStr(optionId, outString, stringLength);
}
int APS5_VABI sceRegMgrSetBin(std::uint32_t optionId, const void* data, std::size_t size) {
    if (size == 0) throw std::runtime_error("sceRegMgrSetBin: a zero-length write is unmeasured");
    return gStore.setBin(optionId, data, size);
}
int APS5_VABI sceRegMgrSetInt(int32_t optionId, int32_t inInt) {
    return gStore.setInt(static_cast<std::uint32_t>(optionId), inInt);
}
int APS5_VABI sceRegMgrSetStr(int32_t optionId, const char* inStirng, std::size_t stringLength) {
    if (stringLength == 0) throw std::runtime_error("sceRegMgrSetStr: a zero-length write is unmeasured");
    return gStore.setStr(static_cast<std::uint32_t>(optionId), inStirng, stringLength);
}
std::int32_t APS5_VABI sceRegMgrNonSysGetInt(std::int64_t key, std::int32_t type, std::int32_t* data) {
    (void)type;
    if (data == nullptr) return SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM;
    return gStore.getInt(key, data);
}

int APS5_VABI sceRegMgrCheckError(void) {
    return 0;
}

int APS5_VABI sceRegMgrCheckIntVal(std::int64_t optionId, std::int32_t value) {
    return gStore.checkIntVal(optionId, value);
}

int APS5_VABI sceRegMgrGetBinInitVal(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrGetIntInitVal(std::uint32_t optionId, std::int32_t* outInt) {
    (void)optionId;
    (void)outInt;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceRegMgrGetStrInitVal(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrGetVersion(void) {
    return static_cast<int>(SCE_REG_MGR_VERSION);
}

int APS5_VABI sceRegMgrIsChange(std::uint32_t optionId, std::uint32_t consumer) {
    return gStore.isChange(optionId, consumer);
}

int APS5_VABI sceRegMgrEvtGetCnt(std::uint32_t eventId, std::int32_t* outCount) {
    return gStore.evtGetCnt(eventId, outCount);
}

int APS5_VABI sceRegMgrEvtGetRegId(std::uint32_t eventId, std::uint32_t* outRegIds, std::int32_t maxCount, std::int32_t* outCount) {
    return gStore.evtGetRegId(eventId, outRegIds, maxCount, outCount);
}

int APS5_VABI sceRegMgrResetVal(std::int32_t optionId, std::int32_t unk) {
    (void)unk;
    return gStore.resetVal(static_cast<std::uint32_t>(optionId));
}

int APS5_VABI sceRegMgrSetInitLevel(std::int32_t level) {
    return gStore.setInitLevel(level);
}

int APS5_VABI sceRegMgrSrvCnvRegionInt(const char* regionStr, std::int32_t* outRegion) {
    if (regionStr == nullptr || outRegion == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
    std::string text;
    if (!CopyInBoundedCString(regionStr, 15, text)) return SCE_REG_MGR_ERROR_INVALID_PARAM;
    for (const RegionMapping& entry : kRegionTable) {
        if (text == entry.name) {
            return CopyOutReg(outRegion, &entry.code, sizeof(entry.code)) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
    }
    return SCE_REG_MGR_ERROR_NOT_FOUND;
}

int APS5_VABI sceRegMgrSrvCnvRegionStr(std::int32_t region, char* outStr, std::size_t size) {
    if (outStr == nullptr) return SCE_REG_MGR_ERROR_INVALID_PARAM;
    for (const RegionMapping& entry : kRegionTable) {
        if (entry.code == region) {
            const std::size_t length = std::strlen(entry.name);
            if (size <= length) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
            return CopyOutReg(outStr, entry.name, length + 1) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
        }
    }
    return SCE_REG_MGR_ERROR_NOT_FOUND;
}

int APS5_VABI sceRegMgrSrvGetMachineType(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrSrvGetQAFforReg(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrSrvGetRealMachineType(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrSrvGetRegion(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrSrvGetRegionStr(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrBackupNeedMem(std::size_t* outSize) {
    return gStore.backupNeedMem(outSize);
}

int APS5_VABI sceRegMgrBackupPullData(void* buffer, std::size_t size, std::size_t* outWritten) {
    return gStore.backupPullData(SCE_REG_MGR_BACKUP_TAG_PS5, buffer, size, outWritten);
}

int APS5_VABI sceRegMgrBackupPushData(const void* buffer, std::size_t size) {
    return gStore.backupPushData(SCE_REG_MGR_BACKUP_TAG_PS5, buffer, size);
}

int APS5_VABI sceRegMgrBackupPullDataGkp(void* buffer, std::size_t size, std::size_t* outWritten) {
    return gStore.backupPullData(SCE_REG_MGR_BACKUP_TAG_GKP, buffer, size, outWritten);
}

int APS5_VABI sceRegMgrBackupPushDataGkp(const void* buffer, std::size_t size) {
    return gStore.backupPushData(SCE_REG_MGR_BACKUP_TAG_GKP, buffer, size);
}

int APS5_VABI sceRegMgrCntlStart(void) {
    return gStore.cntlStart();
}

int APS5_VABI sceRegMgrCntlDeleteReg(void) {
    return gStore.cntlDeleteReg();
}

int APS5_VABI sceRegMgrCntlGetFilesCount(void) {
    return static_cast<int>(kRegistryFiles.size());
}

int APS5_VABI sceRegMgrCntlGetFileName(std::int32_t index, char* outName, std::size_t size) {
    if (outName == nullptr || index < 0 || static_cast<std::size_t>(index) >= kRegistryFiles.size()) {
        return SCE_REG_MGR_ERROR_INVALID_PARAM;
    }
    const char* name = kRegistryFiles[static_cast<std::size_t>(index)];
    const std::size_t length = std::strlen(name);
    if (size <= length) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
    return CopyOutReg(outName, name, length + 1) ? 0 : SCE_REG_MGR_ERROR_INVALID_PARAM;
}

int APS5_VABI sceRegMgrCntSetInitReinst(std::int32_t enabled) {
    return gStore.cntSetInitReinst(enabled);
}

int APS5_VABI sceRegMgrIsInitOK(void) {
    return 1;
}

int APS5_VABI sceRegMgrGetInitError(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrRecoverRegNvs(void) {
    return gStore.recoverRegNvs();
}

int APS5_VABI sceRegMgrNonSysCheckError(void) {
    return 0;
}

int APS5_VABI sceRegMgrNonSysGetBin(std::int64_t key, std::int32_t type, void* data, std::size_t size) {
    (void)type;
    if (data == nullptr) return SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM;
    if (size > SCE_REG_MGR_NONSYS_MAX_SIZE) return SCE_REG_MGR_NONSYS_ERROR_BUFFER_TOO_BIG;
    if (size == 0) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
    return gStore.getBin(key, data, static_cast<int>(size));
}

int APS5_VABI sceRegMgrNonSysGetStr(std::int64_t key, std::int32_t type, char* data, std::size_t size) {
    (void)type;
    if (data == nullptr) return SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM;
    if (size > SCE_REG_MGR_NONSYS_MAX_SIZE) return SCE_REG_MGR_NONSYS_ERROR_BUFFER_TOO_BIG;
    if (size == 0) return SCE_REG_MGR_ERROR_BUFFER_TOO_SMALL;
    return gStore.getStr(key, data, static_cast<int>(size));
}

int APS5_VABI sceRegMgrNonSysSetBin(std::int64_t key, std::int32_t type, const void* data, std::size_t size) {
    (void)type;
    if (data == nullptr) return SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM;
    if (size > SCE_REG_MGR_NONSYS_MAX_SIZE) return SCE_REG_MGR_NONSYS_ERROR_BUFFER_TOO_BIG;
    return gStore.setBin(key, data, size);
}

int APS5_VABI sceRegMgrNonSysSetInt(std::int64_t key, std::int32_t type, std::int32_t value) {
    (void)type;
    return gStore.setInt(key, value);
}

int APS5_VABI sceRegMgrNonSysSetStr(std::int64_t key, std::int32_t type, const char* data, std::size_t size) {
    (void)type;
    if (data == nullptr) return SCE_REG_MGR_NONSYS_ERROR_INVALID_PARAM;
    if (size > SCE_REG_MGR_NONSYS_MAX_SIZE) return SCE_REG_MGR_NONSYS_ERROR_BUFFER_TOO_BIG;
    return gStore.setStr(key, data, size);
}

int APS5_VABI sceRegMgrGetVersionForPS4(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrBackupNeedMemForPS4(std::size_t* outSize) {
    return gStore.backupNeedMem(outSize);
}

int APS5_VABI sceRegMgrBackupPullDataForPS4(void* buffer, std::size_t size, std::size_t* outWritten) {
    return gStore.backupPullData(SCE_REG_MGR_BACKUP_TAG_PS4, buffer, size, outWritten);
}

int APS5_VABI sceRegMgrBackupPushDataForPS4(const void* buffer, std::size_t size) {
    return gStore.backupPushData(SCE_REG_MGR_BACKUP_TAG_PS4, buffer, size);
}

int APS5_VABI sceRegMgrEvtGetCntForPS4(std::uint32_t eventId, std::int32_t* outCount) {
    return gStore.evtGetCnt(eventId, outCount);
}

int APS5_VABI sceRegMgrEvtGetRegIdForPS4(std::uint32_t eventId, std::uint32_t* outRegIds, std::int32_t maxCount, std::int32_t* outCount) {
    return gStore.evtGetRegId(eventId, outRegIds, maxCount, outCount);
}

char* APS5_VABI sceRegMgrStrncpy(char* destination, const char* source, std::size_t size) {
    if (destination == nullptr || source == nullptr)
        return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
    if (size == 0) return destination;
    ErrnoGuard guard;
    const auto dstAddress = reinterpret_cast<std::uintptr_t>(destination);
    const auto srcAddress = reinterpret_cast<std::uintptr_t>(source);
    std::array<char, 4096> chunk{};
    bool terminated = false;
    std::size_t offset = 0;
    while (offset < size && !terminated) {
        if (offset > UINTPTR_MAX - srcAddress || offset > UINTPTR_MAX - dstAddress) {
            return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
        }
        const std::size_t count = std::min(size - offset, chunk.size());
        const auto currentSrc = srcAddress + offset;
        std::size_t readCount = count;
        if (count - 1 <= UINTPTR_MAX - currentSrc &&
            GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const void*>(currentSrc), count)) {
            const auto end = std::find(chunk.begin(), chunk.begin() + count, '\0');
            if (end != chunk.begin() + count) {
                readCount = static_cast<std::size_t>(end - chunk.begin()) + 1;
                terminated = true;
            }
        } else {
            readCount = 0;
            for (std::size_t index = 0; index < count; ++index) {
                char character = 0;
                if (index > UINTPTR_MAX - currentSrc ||
                    !GuestCopyIn_nid_no_patch(&character, reinterpret_cast<const void*>(currentSrc + index), 1)) {
                    return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
                }
                chunk[index] = character;
                ++readCount;
                if (character == '\0') {
                    terminated = true;
                    break;
                }
            }
        }
        if (readCount - 1 > UINTPTR_MAX - (dstAddress + offset) ||
            !GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(dstAddress + offset), chunk.data(), readCount)) {
            return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
        }
        offset += readCount;
    }
    if (offset < size) {
        chunk.fill('\0');
        while (offset < size) {
            if (offset > UINTPTR_MAX - dstAddress) {
                return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
            }
            const std::size_t count = std::min(size - offset, chunk.size());
            if (!GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(dstAddress + offset), chunk.data(), count)) {
                return reinterpret_cast<char*>(static_cast<std::uintptr_t>(1));
            }
            offset += count;
        }
    }
    return destination;
}

void* APS5_VABI sceRegMgrMemset(void* destination, int value, std::size_t size) {
    if (destination == nullptr) return reinterpret_cast<void*>(static_cast<std::uintptr_t>(1));
    if (size == 0) return destination;
    std::array<std::uint8_t, 4096> fill{};
    fill.fill(static_cast<std::uint8_t>(value));
    ErrnoGuard guard;
    const auto base = reinterpret_cast<std::uintptr_t>(destination);
    for (std::size_t offset = 0; offset < size;) {
        if (offset > UINTPTR_MAX - base) {
            return reinterpret_cast<void*>(static_cast<std::uintptr_t>(1));
        }
        const std::size_t count = std::min(size - offset, fill.size());
        if (!GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(base + offset), fill.data(), count)) {
            return reinterpret_cast<void*>(static_cast<std::uintptr_t>(1));
        }
        offset += count;
    }
    return destination;
}

int APS5_VABI sceRegMgrSetbin(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceRegMgrToolGetUpdateCnt(void) {
    return gStore.getUpdateCount();
}

int APS5_VABI sceRegMgrToolGetEntryCnt(void) {
    return gStore.getEntryCount();
}

int APS5_VABI sceRegMgrToolDataCheckGet(std::int64_t key, std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize) {
    return gStore.toolDataCheckGet(key, outType, outData, size, outSize);
}

int APS5_VABI sceRegMgrDrvGetUpdateCnt(void) {
    return gStore.getUpdateCount();
}

int APS5_VABI sceRegMgrDrvGetEntCnt(void) {
    return gStore.getEntryCount();
}

int APS5_VABI sceRegMgrDrvDataOpen(std::int32_t* outHandle) {
    return gStore.drvDataOpen(outHandle);
}

int APS5_VABI sceRegMgrDrvDataCheckGet(std::int32_t handle, std::int32_t index, std::int64_t* outKey,
                                       std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize) {
    return gStore.drvDataCheckGet(handle, index, outKey, outType, outData, size, outSize);
}

int APS5_VABI sceRegMgrDrvDataClose(std::int32_t handle) {
    return gStore.drvDataClose(handle);
}

int APS5_VABI sceRegMgrToolGetInfo(void* outInfo, std::size_t size) {
    return gStore.toolGetInfo(outInfo, size);
}

int APS5_VABI sceRegMgrLogPull(char* outBuffer, std::size_t size, std::size_t* outWritten) {
    return gStore.logPull(outBuffer, size, outWritten);
}

int APS5_VABI sceRegMgrCntlStopHdd(void) {
    return gStore.cntlStopHdd();
}

int APS5_VABI sceRegMgrPrintInfo(char* outBuffer, std::size_t size, std::size_t* outWritten) {
    return gStore.printInfo(outBuffer, size, outWritten);
}

int APS5_VABI sceRegMgrLogStart(void) {
    return gStore.logStart();
}

}
