#include "prx/libSceIcu/Identified.hpp"
#include "prx/libc/include/General.hpp"
#include "cstring.h"
#include "uinvchar.h"
#include "unicode/utf16.h"
#include "uresdata.h"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace {

constexpr std::size_t MaximumGuestStringLength = 0x10000;

struct ValidatedResourceData {
    ResourceData data{};
    std::size_t byteLength = 0;
    std::size_t p16BitUnitsCount = 0;
};

std::mutex ResourceDataRegistryMutex;
std::unordered_map<const std::int32_t*, ValidatedResourceData> ResourceDataRegistry;

void ReadGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

void WriteGuest(void* destination, const void* source, std::size_t bytes, const char* caller) {
    const int savedErrno = errno;
    const bool writable = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

void RequireReadable(const void* address, std::size_t bytes, const char* caller) {
    if (!address || bytes == 0) return;
    const int savedErrno = errno;
    const bool readable = GuestReadable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!readable) throw std::invalid_argument(std::string(caller) + ": unreadable guest memory");
}

bool IsAcceptableResInfo(const UDataInfo& info) {
    return info.size >= 20 &&
        info.isBigEndian == U_IS_BIG_ENDIAN &&
        info.charsetFamily == U_CHARSET_FAMILY &&
        info.sizeofUChar == 2 &&
        info.dataFormat[0] == 0x52 &&
        info.dataFormat[1] == 0x65 &&
        info.dataFormat[2] == 0x73 &&
        info.dataFormat[3] == 0x42 &&
        info.formatVersion[0] >= 1 &&
        info.formatVersion[0] <= 3;
}

void RegisterValidatedResourceData(const ValidatedResourceData& entry) {
    if (!entry.data.pRoot) return;
    const std::lock_guard lock(ResourceDataRegistryMutex);
    ResourceDataRegistry[entry.data.pRoot] = entry;
}

ValidatedResourceData ReadValidatedResourceData(const ResourceData* pResData, const char* caller) {
    if (!pResData) throw std::invalid_argument(std::string(caller) + ": null ResourceData");
    ResourceData local{};
    ReadGuest(&local, pResData, sizeof(local), caller);
    if (!local.pRoot) throw std::invalid_argument(std::string(caller) + ": null ResourceData root");
    ValidatedResourceData entry{};
    {
        const std::lock_guard lock(ResourceDataRegistryMutex);
        const auto it = ResourceDataRegistry.find(local.pRoot);
        if (it == ResourceDataRegistry.end()) {
            throw std::invalid_argument(std::string(caller) + ": unvalidated ResourceData");
        }
        entry = it->second;
    }
    if (local.p16BitUnits != entry.data.p16BitUnits ||
        local.poolBundleKeys != entry.data.poolBundleKeys ||
        local.poolBundleStrings != entry.data.poolBundleStrings ||
        local.localKeyLimit != entry.data.localKeyLimit ||
        local.poolStringIndexLimit != entry.data.poolStringIndexLimit ||
        local.poolStringIndex16Limit != entry.data.poolStringIndex16Limit ||
        local.usesPoolBundle != entry.data.usesPoolBundle ||
        local.rootRes != entry.data.rootRes) {
        throw std::invalid_argument(std::string(caller) + ": tampered ResourceData");
    }
    RequireReadable(local.pRoot, entry.byteLength, caller);
    return entry;
}

void ValidateKey16(const ValidatedResourceData& entry, std::uint16_t keyOffset, const char* caller) {
    if (entry.data.localKeyLimit <= 0) {
        throw std::invalid_argument(std::string(caller) + ": out-of-bounds resource offset");
    }
    const auto* base = reinterpret_cast<const std::uint8_t*>(entry.data.pRoot);
    const std::size_t keyLimit = std::min<std::size_t>(
        entry.byteLength, static_cast<std::size_t>(entry.data.localKeyLimit));
    const auto keyPos = static_cast<std::size_t>(keyOffset);
    if (keyPos >= keyLimit || !std::memchr(base + keyPos, '\0', keyLimit - keyPos)) {
        throw std::invalid_argument(std::string(caller) + ": out-of-bounds resource offset");
    }
}

void ValidateKey32(const ValidatedResourceData& entry, std::int32_t keyOffset, const char* caller) {
    if (keyOffset < 0 || entry.data.localKeyLimit <= 0) {
        throw std::invalid_argument(std::string(caller) + ": out-of-bounds resource offset");
    }
    const auto* base = reinterpret_cast<const std::uint8_t*>(entry.data.pRoot);
    const std::size_t keyLimit = std::min<std::size_t>(
        entry.byteLength, static_cast<std::size_t>(entry.data.localKeyLimit));
    const auto keyPos = static_cast<std::size_t>(keyOffset);
    if (keyPos >= keyLimit || !std::memchr(base + keyPos, '\0', keyLimit - keyPos)) {
        throw std::invalid_argument(std::string(caller) + ": out-of-bounds resource offset");
    }
}

void ValidateResourceLayout(const ValidatedResourceData& entry, Resource res, const char* caller) {
    if (res == RES_BOGUS) return;
    const std::uint32_t type = RES_GET_TYPE(res);
    const std::uint32_t offset = RES_GET_OFFSET(res);
    if (type == URES_INT) return;
    if (offset == 0 && type != URES_STRING_V2 && type != URES_TABLE16 && type != URES_ARRAY16) return;
    const auto* base = reinterpret_cast<const std::uint8_t*>(entry.data.pRoot);
    auto reject = [&]() {
        throw std::invalid_argument(std::string(caller) + ": out-of-bounds resource offset");
    };
    switch (type) {
    case URES_STRING:
    case URES_ALIAS: {
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        if (byteOffset + sizeof(std::int32_t) > entry.byteLength) reject();
        std::int32_t length = 0;
        std::memcpy(&length, base + byteOffset, sizeof(length));
        if (length < 0) reject();
        const std::size_t needed = sizeof(std::int32_t) + (static_cast<std::size_t>(length) + 1u) * sizeof(char16_t);
        if (needed > entry.byteLength - byteOffset) reject();
        return;
    }
    case URES_BINARY: {
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        if (byteOffset + sizeof(std::int32_t) > entry.byteLength) reject();
        std::int32_t length = 0;
        std::memcpy(&length, base + byteOffset, sizeof(length));
        if (length < 0) reject();
        const std::size_t needed = sizeof(std::int32_t) + static_cast<std::size_t>(length);
        if (needed > entry.byteLength - byteOffset) reject();
        return;
    }
    case URES_INT_VECTOR:
    case URES_ARRAY: {
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        if (byteOffset + sizeof(std::int32_t) > entry.byteLength) reject();
        std::int32_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        if (count < 0) reject();
        const std::size_t needed = sizeof(std::int32_t) + static_cast<std::size_t>(count) * sizeof(std::uint32_t);
        if (needed > entry.byteLength - byteOffset) reject();
        return;
    }
    case URES_TABLE: {
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        if (byteOffset + sizeof(std::uint16_t) > entry.byteLength) reject();
        std::uint16_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        const std::size_t keyUnits = 1u + static_cast<std::size_t>(count) + (~static_cast<std::size_t>(count) & 1u);
        const std::size_t needed = keyUnits * sizeof(std::uint16_t) + static_cast<std::size_t>(count) * sizeof(Resource);
        if (needed > entry.byteLength - byteOffset) reject();
        return;
    }
    case URES_TABLE32: {
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        if (byteOffset + sizeof(std::int32_t) > entry.byteLength) reject();
        std::int32_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        if (count < 0) reject();
        const std::size_t needed = sizeof(std::int32_t) + static_cast<std::size_t>(count) * 8u;
        if (needed > entry.byteLength - byteOffset) reject();
        return;
    }
    case URES_TABLE16: {
        if (static_cast<std::size_t>(offset) >= entry.p16BitUnitsCount) reject();
        const std::uint16_t count = entry.data.p16BitUnits[offset];
        if (1u + 2u * static_cast<std::size_t>(count) > entry.p16BitUnitsCount - static_cast<std::size_t>(offset)) {
            reject();
        }
        return;
    }
    case URES_ARRAY16: {
        if (static_cast<std::size_t>(offset) >= entry.p16BitUnitsCount) reject();
        const std::uint16_t count = entry.data.p16BitUnits[offset];
        if (1u + static_cast<std::size_t>(count) > entry.p16BitUnitsCount - static_cast<std::size_t>(offset)) {
            reject();
        }
        return;
    }
    case URES_STRING_V2: {
        const auto signedOffset = static_cast<std::int32_t>(offset);
        if (signedOffset < entry.data.poolStringIndexLimit) reject();
        const auto localOffset = static_cast<std::size_t>(signedOffset - entry.data.poolStringIndexLimit);
        if (localOffset >= entry.p16BitUnitsCount) reject();
        const std::size_t remaining = entry.p16BitUnitsCount - localOffset;
        const std::uint16_t first = entry.data.p16BitUnits[localOffset];
        if (!U16_IS_TRAIL(first)) {
            bool terminated = false;
            for (std::size_t i = 0; i < remaining; ++i) {
                if (entry.data.p16BitUnits[localOffset + i] == 0) {
                    terminated = true;
                    break;
                }
            }
            if (!terminated) reject();
            return;
        }
        std::size_t headerUnits = 1;
        std::size_t stringLength = 0;
        if (first < 0xdfefu) {
            stringLength = static_cast<std::size_t>(first & 0x3ffu);
        } else if (first < 0xdfffu) {
            if (remaining < 2u) reject();
            headerUnits = 2;
            stringLength = (static_cast<std::size_t>(first - 0xdfefu) << 16) |
                static_cast<std::size_t>(entry.data.p16BitUnits[localOffset + 1u]);
        } else {
            if (remaining < 3u) reject();
            headerUnits = 3;
            const std::int32_t rawLen =
                (static_cast<std::int32_t>(entry.data.p16BitUnits[localOffset + 1u]) << 16) |
                static_cast<std::int32_t>(entry.data.p16BitUnits[localOffset + 2u]);
            if (rawLen < 0) reject();
            stringLength = static_cast<std::size_t>(rawLen);
        }
        if (stringLength >= remaining - headerUnits) reject();
        return;
    }
    default:
        return;
    }
}

void ValidateTableKeyAtIndex(
    const ValidatedResourceData& entry, Resource table, std::int32_t indexS, const char* caller) {
    if (table == RES_BOGUS || indexS < 0) return;
    const std::uint32_t type = RES_GET_TYPE(table);
    const std::uint32_t offset = RES_GET_OFFSET(table);
    const auto* base = reinterpret_cast<const std::uint8_t*>(entry.data.pRoot);
    switch (type) {
    case URES_TABLE: {
        if (offset == 0) return;
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        std::uint16_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        if (static_cast<std::size_t>(indexS) < static_cast<std::size_t>(count)) {
            std::uint16_t keyOffset = 0;
            std::memcpy(
                &keyOffset,
                base + byteOffset + (1u + static_cast<std::size_t>(indexS)) * sizeof(std::uint16_t),
                sizeof(keyOffset));
            ValidateKey16(entry, keyOffset, caller);
        }
        return;
    }
    case URES_TABLE16: {
        const std::uint16_t count = entry.data.p16BitUnits[offset];
        if (static_cast<std::size_t>(indexS) < static_cast<std::size_t>(count)) {
            ValidateKey16(
                entry,
                entry.data.p16BitUnits[static_cast<std::size_t>(offset) + 1u + static_cast<std::size_t>(indexS)],
                caller);
        }
        return;
    }
    case URES_TABLE32: {
        if (offset == 0) return;
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        std::int32_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        if (indexS < count) {
            std::int32_t keyOffset = 0;
            std::memcpy(
                &keyOffset,
                base + byteOffset + (1u + static_cast<std::size_t>(indexS)) * sizeof(std::int32_t),
                sizeof(keyOffset));
            ValidateKey32(entry, keyOffset, caller);
        }
        return;
    }
    default:
        return;
    }
}

void ValidateTableBinarySearchPath(
    const ValidatedResourceData& entry, Resource table, const char* key, const char* caller) {
    if (table == RES_BOGUS || !key) return;
    const std::uint32_t type = RES_GET_TYPE(table);
    const std::uint32_t offset = RES_GET_OFFSET(table);
    const auto* base = reinterpret_cast<const std::uint8_t*>(entry.data.pRoot);
    auto compareKeys = [&](const char* tableKey) {
        return entry.data.useNativeStrcmp ? std::strcmp(key, tableKey) : uprv_compareInvCharsAsAscii(key, tableKey);
    };
    switch (type) {
    case URES_TABLE: {
        if (offset == 0) return;
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        std::uint16_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        std::int32_t start = 0;
        std::int32_t limit = static_cast<std::int32_t>(count);
        while (start < limit) {
            const std::int32_t mid = (start + limit) / 2;
            std::uint16_t keyOffset = 0;
            std::memcpy(
                &keyOffset,
                base + byteOffset + (1u + static_cast<std::size_t>(mid)) * sizeof(std::uint16_t),
                sizeof(keyOffset));
            ValidateKey16(entry, keyOffset, caller);
            const char* tableKey = reinterpret_cast<const char*>(base + keyOffset);
            const int cmp = compareKeys(tableKey);
            if (cmp < 0) {
                limit = mid;
            } else if (cmp > 0) {
                start = mid + 1;
            } else {
                return;
            }
        }
        return;
    }
    case URES_TABLE16: {
        const std::uint16_t count = entry.data.p16BitUnits[offset];
        std::int32_t start = 0;
        std::int32_t limit = static_cast<std::int32_t>(count);
        while (start < limit) {
            const std::int32_t mid = (start + limit) / 2;
            const std::uint16_t keyOffset =
                entry.data.p16BitUnits[static_cast<std::size_t>(offset) + 1u + static_cast<std::size_t>(mid)];
            ValidateKey16(entry, keyOffset, caller);
            const char* tableKey = reinterpret_cast<const char*>(base + keyOffset);
            const int cmp = compareKeys(tableKey);
            if (cmp < 0) {
                limit = mid;
            } else if (cmp > 0) {
                start = mid + 1;
            } else {
                return;
            }
        }
        return;
    }
    case URES_TABLE32: {
        if (offset == 0) return;
        const std::size_t byteOffset = static_cast<std::size_t>(offset) * sizeof(std::int32_t);
        std::int32_t count = 0;
        std::memcpy(&count, base + byteOffset, sizeof(count));
        std::int32_t start = 0;
        std::int32_t limit = count;
        while (start < limit) {
            const std::int32_t mid = (start + limit) / 2;
            std::int32_t keyOffset = 0;
            std::memcpy(
                &keyOffset,
                base + byteOffset + (1u + static_cast<std::size_t>(mid)) * sizeof(std::int32_t),
                sizeof(keyOffset));
            ValidateKey32(entry, keyOffset, caller);
            const char* tableKey = reinterpret_cast<const char*>(base + keyOffset);
            const int cmp = compareKeys(tableKey);
            if (cmp < 0) {
                limit = mid;
            } else if (cmp > 0) {
                start = mid + 1;
            } else {
                return;
            }
        }
        return;
    }
    default:
        return;
    }
}

std::string ReadGuestString(const char* source, const char* caller) {
    if (!source) throw std::invalid_argument(std::string(caller) + ": null string");
    std::string copy;
    const int savedErrno = errno;
    const int error = CopyGuestString_nid_no_patch(source, MaximumGuestStringLength, copy);
    errno = savedErrno;
    if (error != 0) throw std::invalid_argument(std::string(caller) + ": unreadable guest string");
    return copy;
}

}

extern "C" {

void APS5_VABI res_read_nid_postfix(
    ResourceData* pResData, const void* pInfo, const void* inBytes, std::int32_t length, std::int32_t* errorCode) {
    if (!errorCode) return;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, errorCode, sizeof(incoming), __func__);
    if (incoming > 0) {
        if (pResData) {
            const ResourceData cleared{};
            WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
        }
        return;
    }
    if (!pResData || !pInfo) {
        if (pResData) {
            const ResourceData cleared{};
            WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
        }
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(errorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    UDataInfo localInfo{};
    ReadGuest(&localInfo, pInfo, sizeof(localInfo), __func__);
    if (!IsAcceptableResInfo(localInfo)) {
        const ResourceData cleared{};
        WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
        const std::int32_t invalidFormat = static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR);
        WriteGuest(errorCode, &invalidFormat, sizeof(invalidFormat), __func__);
        return;
    }
    if (!inBytes) GuestFault_nid_no_patch(__func__);
    if (length < -1) {
        const ResourceData cleared{};
        WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(errorCode, &illegalArg, sizeof(illegalArg), __func__);
        return;
    }
    std::size_t validatedBytes = 0;
    if (length >= 0) {
        const auto declaredBytes = static_cast<std::size_t>(length);
        RequireReadable(inBytes, std::max<std::size_t>(declaredBytes, sizeof(std::int32_t)), __func__);
        validatedBytes = declaredBytes;
    } else {
        RequireReadable(inBytes, sizeof(std::int32_t), __func__);
        validatedBytes = sizeof(std::int32_t);
        if (localInfo.formatVersion[0] == 1 && localInfo.formatVersion[1] == 0) {
            std::uint32_t rootWord = 0;
            ReadGuest(&rootWord, inBytes, sizeof(rootWord), __func__);
            if (RES_GET_OFFSET(rootWord) != 0) {
                const ResourceData cleared{};
                WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
                const std::int32_t unsupported = static_cast<std::int32_t>(U_UNSUPPORTED_ERROR);
                WriteGuest(errorCode, &unsupported, sizeof(unsupported), __func__);
                return;
            }
        } else {
            RequireReadable(inBytes, 2u * sizeof(std::int32_t), __func__);
            std::int32_t index0 = 0;
            ReadGuest(&index0, static_cast<const std::uint8_t*>(inBytes) + sizeof(std::int32_t), sizeof(index0), __func__);
            const std::int32_t indexLength = index0 & 0xff;
            if (indexLength > URES_INDEX_MAX_TABLE_LENGTH) {
                const std::size_t indexBytes = (1u + static_cast<std::size_t>(indexLength)) * sizeof(std::int32_t);
                RequireReadable(inBytes, indexBytes, __func__);
                validatedBytes = indexBytes;
                std::int32_t bundleTop = 0;
                ReadGuest(&bundleTop,
                    static_cast<const std::uint8_t*>(inBytes) + (1u + URES_INDEX_BUNDLE_TOP) * sizeof(std::int32_t),
                    sizeof(bundleTop), __func__);
                if (bundleTop <= 0 ||
                    static_cast<std::size_t>(bundleTop) > std::numeric_limits<std::size_t>::max() / sizeof(std::int32_t)) {
                    const ResourceData cleared{};
                    WriteGuest(pResData, &cleared, sizeof(cleared), __func__);
                    const std::int32_t invalidFormat = static_cast<std::int32_t>(U_INVALID_FORMAT_ERROR);
                    WriteGuest(errorCode, &invalidFormat, sizeof(invalidFormat), __func__);
                    return;
                }
                const auto topBytes = static_cast<std::size_t>(bundleTop) * sizeof(std::int32_t);
                RequireReadable(inBytes, topBytes, __func__);
                if (topBytes > validatedBytes) validatedBytes = topBytes;
            }
        }
    }
    ResourceData localData{};
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    res_read(&localData, &localInfo, inBytes, length, &localStatus);
    if (U_SUCCESS(localStatus) && localData.usesPoolBundle) {
        localData = ResourceData{};
        localStatus = U_UNSUPPORTED_ERROR;
    }
    std::size_t unitsCount = 0;
    if (U_SUCCESS(localStatus) && localData.pRoot) {
        const bool hasDerived16BitUnits =
            !(localInfo.formatVersion[0] == 1 && localInfo.formatVersion[1] == 0) &&
            validatedBytes >= (1u + URES_INDEX_16BIT_TOP + 1u) * sizeof(std::int32_t) &&
            ((localData.pRoot[1 + URES_INDEX_LENGTH] & 0xff) > URES_INDEX_16BIT_TOP) &&
            (localData.pRoot[1 + URES_INDEX_16BIT_TOP] > localData.pRoot[1 + URES_INDEX_KEYS_TOP]);
        const auto rootStart = reinterpret_cast<std::uintptr_t>(localData.pRoot);
        const auto rootEnd = rootStart + validatedBytes;
        const auto unitsAddr = reinterpret_cast<std::uintptr_t>(localData.p16BitUnits);
        if (localData.p16BitUnits && unitsAddr >= rootStart && unitsAddr <= rootEnd) {
            unitsCount = (rootEnd - unitsAddr) / sizeof(std::uint16_t);
        } else if (hasDerived16BitUnits) {
            localData = ResourceData{};
            localStatus = U_INVALID_FORMAT_ERROR;
        } else if (localData.p16BitUnits) {
            unitsCount = 1;
        }
        if (U_SUCCESS(localStatus)) {
            const ValidatedResourceData candidate{localData, validatedBytes, unitsCount};
            try {
                ValidateResourceLayout(candidate, localData.rootRes, __func__);
            } catch (const std::invalid_argument&) {
                localData = ResourceData{};
                localStatus = U_INVALID_FORMAT_ERROR;
            }
        }
    }
    WriteGuest(pResData, &localData, sizeof(localData), __func__);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(errorCode, &outgoing, sizeof(outgoing), __func__);
    if (U_SUCCESS(localStatus) && localData.pRoot) {
        RegisterValidatedResourceData({localData, validatedBytes, unitsCount});
    }
}

std::uint32_t APS5_VABI res_getResource_nid_postfix(const ResourceData* pResData, const char* key) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, entry.data.rootRes, __func__);
    if (!key) return RES_BOGUS;
    const std::string hostKey = ReadGuestString(key, __func__);
    ValidateTableBinarySearchPath(entry, entry.data.rootRes, hostKey.c_str(), __func__);
    return static_cast<std::uint32_t>(res_getResource(&entry.data, hostKey.c_str()));
}

std::int32_t APS5_VABI res_countArrayItems_nid_postfix(const ResourceData* pResData, std::uint32_t res) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(res), __func__);
    return res_countArrayItems(&entry.data, static_cast<Resource>(res));
}

std::uint32_t APS5_VABI res_getArrayItem_nid_postfix(
    const ResourceData* pResData, std::uint32_t array, std::int32_t indexS) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(array), __func__);
    return static_cast<std::uint32_t>(res_getArrayItem(&entry.data, static_cast<Resource>(array), indexS));
}

std::uint32_t APS5_VABI res_getTableItemByIndex_nid_postfix(
    const ResourceData* pResData, std::uint32_t table, std::int32_t indexS, const char** key) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(table), __func__);
    ValidateTableKeyAtIndex(entry, static_cast<Resource>(table), indexS, __func__);
    const char* localKey = nullptr;
    if (key) ReadGuest(&localKey, key, sizeof(localKey), __func__);
    const Resource result = res_getTableItemByIndex(
        &entry.data, static_cast<Resource>(table), indexS, key ? &localKey : nullptr);
    if (key && result != RES_BOGUS) WriteGuest(key, &localKey, sizeof(localKey), __func__);
    return static_cast<std::uint32_t>(result);
}

std::uint32_t APS5_VABI res_getTableItemByKey_nid_postfix(
    const ResourceData* pResData, std::uint32_t table, std::int32_t* indexS, const char** key) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(table), __func__);
    if (!key) return RES_BOGUS;
    const char* guestKeyPtr = nullptr;
    ReadGuest(&guestKeyPtr, key, sizeof(guestKeyPtr), __func__);
    if (!guestKeyPtr) return RES_BOGUS;
    const std::string hostKey = ReadGuestString(guestKeyPtr, __func__);
    ValidateTableBinarySearchPath(entry, static_cast<Resource>(table), hostKey.c_str(), __func__);
    const char* localKey = hostKey.c_str();
    std::int32_t localIndex = 0;
    if (indexS) ReadGuest(&localIndex, indexS, sizeof(localIndex), __func__);
    const Resource result = res_getTableItemByKey(
        &entry.data, static_cast<Resource>(table), &localIndex, &localKey);
    if (indexS) WriteGuest(indexS, &localIndex, sizeof(localIndex), __func__);
    if (localKey != hostKey.c_str()) WriteGuest(key, &localKey, sizeof(localKey), __func__);
    return static_cast<std::uint32_t>(result);
}

const char16_t* APS5_VABI res_getStringNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(res), __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        res_getStringNoTrace(&entry.data, static_cast<Resource>(res), pLength ? &localLength : nullptr));
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const std::uint8_t* APS5_VABI res_getBinaryNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(res), __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const std::uint8_t* result =
        res_getBinaryNoTrace(&entry.data, static_cast<Resource>(res), pLength ? &localLength : nullptr);
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const std::int32_t* APS5_VABI res_getIntVectorNoTrace_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(res), __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const std::int32_t* result =
        res_getIntVectorNoTrace(&entry.data, static_cast<Resource>(res), pLength ? &localLength : nullptr);
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

const char16_t* APS5_VABI res_getAlias_nid_postfix(
    const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength) {
    const ValidatedResourceData entry = ReadValidatedResourceData(pResData, __func__);
    ValidateResourceLayout(entry, static_cast<Resource>(res), __func__);
    std::int32_t localLength = 0;
    if (pLength) ReadGuest(&localLength, pLength, sizeof(localLength), __func__);
    const char16_t* result = reinterpret_cast<const char16_t*>(
        res_getAlias(&entry.data, static_cast<Resource>(res), pLength ? &localLength : nullptr));
    if (pLength) WriteGuest(pLength, &localLength, sizeof(localLength), __func__);
    return result;
}

}
