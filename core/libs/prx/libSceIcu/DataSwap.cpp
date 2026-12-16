#include "prx/libSceIcu/include/DataSwap.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "SceTypes.hpp"
#include "dictionarydata.h"
#include "normalizer2impl.h"
#include "rbbidata.h"
#include "ucmndata.h"
#include "ucnv_bld.h"
#include "ucnv_io.h"
#include "ucol_swp.h"
#include "udataswp.h"
#include "uprops.h"
#include "uresdata.h"
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct GuestSwapper;

using GuestRead16 = std::uint16_t (APS5_VABI*)(std::uint16_t);
using GuestRead32 = std::uint32_t (APS5_VABI*)(std::uint32_t);
using GuestCompare = std::int32_t (APS5_VABI*)(const GuestSwapper*, const char*, std::int32_t, const char16_t*, std::int32_t);
using GuestWrite16 = void (APS5_VABI*)(std::uint16_t*, std::uint16_t);
using GuestWrite32 = void (APS5_VABI*)(std::uint32_t*, std::uint32_t);
using GuestSwap = std::int32_t (APS5_VABI*)(const GuestSwapper*, const void*, std::int32_t, void*, UErrorCode*);
using GuestPrint = void (APS5_VABI*)(void*, const char*, VaList*);

struct GuestSwapper {
    UBool inIsBigEndian;
    std::uint8_t inCharset;
    UBool outIsBigEndian;
    std::uint8_t outCharset;
    GuestRead16 readUInt16;
    GuestRead32 readUInt32;
    GuestCompare compareInvChars;
    GuestWrite16 writeUInt16;
    GuestWrite32 writeUInt32;
    GuestSwap swapArray16;
    GuestSwap swapArray32;
    GuestSwap swapArray64;
    GuestSwap swapInvChars;
    GuestPrint printError;
    void* printErrorContext;
};

static_assert(sizeof(GuestSwapper) == sizeof(UDataSwapper));
static_assert(offsetof(GuestSwapper, readUInt16) == offsetof(UDataSwapper, readUInt16));
static_assert(offsetof(GuestSwapper, swapInvChars) == offsetof(UDataSwapper, swapInvChars));
static_assert(offsetof(GuestSwapper, printErrorContext) == offsetof(UDataSwapper, printErrorContext));

thread_local const GuestSwapper* Guest = nullptr;
thread_local const GuestSwapper* GuestAddress = nullptr;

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

void RequireWritable(void* address, std::size_t bytes, const char* caller) {
    if (!address || bytes == 0) return;
    const int savedErrno = errno;
    const bool writable = GuestWritable_nid_no_patch(address, bytes);
    errno = savedErrno;
    if (!writable) throw std::invalid_argument(std::string(caller) + ": unwritable guest memory");
}

std::uint16_t U_CALLCONV ReadUInt16(std::uint16_t value) {
    return Guest->readUInt16(value);
}

std::uint32_t U_CALLCONV ReadUInt32(std::uint32_t value) {
    return Guest->readUInt32(value);
}

std::int32_t U_CALLCONV CompareInvChars(const UDataSwapper*, const char* outString, std::int32_t outLength,
    const UChar* localString, std::int32_t localLength) {
    return Guest->compareInvChars(GuestAddress, outString, outLength, localString, localLength);
}

void U_CALLCONV WriteUInt16(std::uint16_t* destination, std::uint16_t value) {
    Guest->writeUInt16(destination, value);
}

void U_CALLCONV WriteUInt32(std::uint32_t* destination, std::uint32_t value) {
    Guest->writeUInt32(destination, value);
}

template<GuestSwap GuestSwapper::*Member>
std::int32_t U_CALLCONV Swap(const UDataSwapper*, const void* inData, std::int32_t length, void* outData, UErrorCode* status) {
    return (Guest->*Member)(GuestAddress, inData, length, outData, status);
}

void U_CALLCONV PrintError(void* context, const char* format, va_list arguments) {
#ifdef _WIN32
    VaList list{48, 176, arguments, nullptr};
    Guest->printError(context, format, &list);
#else
    Guest->printError(context, format, reinterpret_cast<VaList*>(arguments));
#endif
}

class Session {
public:
    explicit Session(const UDataSwapper* swapper, const char* caller = "DataSwap::Session")
        : guestAddress(reinterpret_cast<const GuestSwapper*>(swapper)), previous(Guest), previousAddress(GuestAddress) {
        if (!guestAddress) return;
        ReadGuest(&localGuest, guestAddress, sizeof(localGuest), caller);
        host.inIsBigEndian = localGuest.inIsBigEndian;
        host.inCharset = localGuest.inCharset;
        host.outIsBigEndian = localGuest.outIsBigEndian;
        host.outCharset = localGuest.outCharset;
        host.readUInt16 = localGuest.readUInt16 ? ReadUInt16 : nullptr;
        host.readUInt32 = localGuest.readUInt32 ? ReadUInt32 : nullptr;
        host.compareInvChars = localGuest.compareInvChars ? CompareInvChars : nullptr;
        host.writeUInt16 = localGuest.writeUInt16 ? WriteUInt16 : nullptr;
        host.writeUInt32 = localGuest.writeUInt32 ? WriteUInt32 : nullptr;
        host.swapArray16 = localGuest.swapArray16 ? Swap<&GuestSwapper::swapArray16> : nullptr;
        host.swapArray32 = localGuest.swapArray32 ? Swap<&GuestSwapper::swapArray32> : nullptr;
        host.swapArray64 = localGuest.swapArray64 ? Swap<&GuestSwapper::swapArray64> : nullptr;
        host.swapInvChars = localGuest.swapInvChars ? Swap<&GuestSwapper::swapInvChars> : nullptr;
        host.printError = localGuest.printError ? PrintError : nullptr;
        host.printErrorContext = localGuest.printErrorContext;
        Guest = &localGuest;
        GuestAddress = guestAddress;
    }

    ~Session() {
        Guest = previous;
        GuestAddress = previousAddress;
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    const UDataSwapper* Host() const {
        return guestAddress ? &host : nullptr;
    }

private:
    const GuestSwapper* guestAddress;
    const GuestSwapper* previous;
    const GuestSwapper* previousAddress;
    GuestSwapper localGuest{};
    UDataSwapper host{};
};

bool UnsupportedNormalizationVersion(const UDataSwapper* ds, const void* inData, std::int32_t length, const void* outData,
    const UErrorCode* status) {
    if (!status || U_FAILURE(*status) || !ds || !inData || length < -1 || (length > 0 && !outData)) return false;
    if (length >= 0 && length < static_cast<std::int32_t>(sizeof(DataHeader))) return false;
    const DataHeader* header = static_cast<const DataHeader*>(inData);
    if (header->dataHeader.magic1 != 0xda || header->dataHeader.magic2 != 0x27 || header->info.sizeofUChar != 2) return false;
    const UDataInfo& info = header->info;
    return info.dataFormat[0] == 0x4e && info.dataFormat[1] == 0x72 && info.dataFormat[2] == 0x6d &&
        info.dataFormat[3] == 0x32 && info.formatVersion[0] == 5;
}

std::int32_t SwapNormalization(const UDataSwapper* ds, const void* inData, std::int32_t length, void* outData,
    UErrorCode* status) {
    if (!UnsupportedNormalizationVersion(ds, inData, length, outData, status)) {
        return unorm2_swap(ds, inData, length, outData, status);
    }
    udata_swapDataHeader(ds, inData, length, outData, status);
    if (U_FAILURE(*status)) return 0;
    const UDataInfo& info = static_cast<const DataHeader*>(inData)->info;
    udata_printError(ds, "unorm2_swap(): data format %02x.%02x.%02x.%02x (format version %02x) is not recognized as Normalizer2 data\n",
        info.dataFormat[0], info.dataFormat[1], info.dataFormat[2], info.dataFormat[3], info.formatVersion[0]);
    *status = U_UNSUPPORTED_ERROR;
    return 0;
}

template<auto Function>
std::int32_t Run(const UDataSwapper* swapper, const void* inData, std::int32_t length, void* outData, std::int32_t* status) {
    if (!status) return 0;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, status, sizeof(incoming), __func__);
    if (incoming > 0) return 0;
    const Session session(swapper, __func__);
    return Function(session.Host(), inData, length, outData, reinterpret_cast<UErrorCode*>(status));
}

std::uint16_t ReadSwappedUInt16(const UDataSwapper* ds, const std::uint8_t* ptr) {
    std::uint16_t raw = 0;
    std::memcpy(&raw, ptr, sizeof(raw));
    return ds->readUInt16(raw);
}

std::uint32_t ReadSwappedUInt32(const UDataSwapper* ds, const std::uint8_t* ptr) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, ptr, sizeof(raw));
    return ds->readUInt32(raw);
}

std::int32_t ReadSwappedInt32(const UDataSwapper* ds, const std::uint8_t* ptr) {
    std::int32_t raw = 0;
    std::memcpy(&raw, ptr, sizeof(raw));
    return udata_readInt32(ds, raw);
}

bool HasTerminatedKey(const std::uint8_t* inBundle, std::size_t keyOffset, std::size_t localKeyLimit) {
    return keyOffset < localKeyLimit && std::memchr(inBundle + keyOffset, '\0', localKeyLimit - keyOffset) != nullptr;
}

bool ValidateResBundleForSwap(
    const UDataSwapper* ds, const std::vector<std::uint8_t>& hostIn, UErrorCode& status) {
    if (hostIn.size() < sizeof(DataHeader)) return true;
    DataHeader header{};
    std::memcpy(&header, hostIn.data(), sizeof(header));
    if (header.dataHeader.magic1 != 0xda || header.dataHeader.magic2 != 0x27) return true;
    const auto headerSize = static_cast<std::uint16_t>(
        udata_readInt16(ds, static_cast<std::int16_t>(header.dataHeader.headerSize)));
    if (headerSize < sizeof(DataHeader) || static_cast<std::size_t>(headerSize) > hostIn.size()) return true;
    if (!(header.info.dataFormat[0] == 0x52 &&
          header.info.dataFormat[1] == 0x65 &&
          header.info.dataFormat[2] == 0x73 &&
          header.info.dataFormat[3] == 0x42 &&
          ((header.info.formatVersion[0] == 1 && header.info.formatVersion[1] >= 1) ||
           header.info.formatVersion[0] == 2 ||
           header.info.formatVersion[0] == 3))) {
        return true;
    }
    const std::size_t bundleBytes = hostIn.size() - static_cast<std::size_t>(headerSize);
    const std::size_t bundleLength = bundleBytes / sizeof(std::uint32_t);
    if (bundleLength < 6u) return true;
    const std::uint8_t* inBundle = hostIn.data() + headerSize;
    const Resource rootRes = ReadSwappedUInt32(ds, inBundle);
    const std::int32_t indexLength = ReadSwappedInt32(ds, inBundle + (1u + URES_INDEX_LENGTH) * 4u) & 0xff;
    if (indexLength <= URES_INDEX_MAX_TABLE_LENGTH) return true;
    const std::size_t keysBottom = 1u + static_cast<std::size_t>(indexLength);
    if (keysBottom > bundleLength) {
        status = U_INDEX_OUTOFBOUNDS_ERROR;
        return false;
    }
    const std::int32_t keysTop = ReadSwappedInt32(ds, inBundle + (1u + URES_INDEX_KEYS_TOP) * 4u);
    const std::int32_t resBottom = indexLength > URES_INDEX_16BIT_TOP
        ? ReadSwappedInt32(ds, inBundle + (1u + URES_INDEX_16BIT_TOP) * 4u)
        : keysTop;
    const std::int32_t top = ReadSwappedInt32(ds, inBundle + (1u + URES_INDEX_BUNDLE_TOP) * 4u);
    const std::int32_t maxTableLength = ReadSwappedInt32(ds, inBundle + (1u + URES_INDEX_MAX_TABLE_LENGTH) * 4u);
    if (top < 0 || static_cast<std::size_t>(top) < keysBottom || static_cast<std::size_t>(top) > bundleLength ||
        keysTop < 0 || static_cast<std::size_t>(keysTop) < keysBottom || keysTop > top ||
        resBottom < keysTop || resBottom > top || maxTableLength < 0) {
        status = U_INDEX_OUTOFBOUNDS_ERROR;
        return false;
    }
    const auto topWords = static_cast<std::size_t>(top);
    const std::size_t bundleByteLimit = topWords * sizeof(std::uint32_t);
    const std::size_t localKeyLimit =
        static_cast<std::size_t>(keysTop) > keysBottom ? static_cast<std::size_t>(keysTop) * sizeof(std::uint32_t) : 0u;
    const bool needsTableSort = header.info.formatVersion[0] == 1 && ds->inCharset != ds->outCharset;
    const std::size_t maxSortRows = static_cast<std::size_t>(std::max<std::int32_t>(maxTableLength, 200));
    std::vector<std::uint8_t> visited((topWords + 7u) / 8u, 0u);
    std::vector<Resource> worklist;
    worklist.push_back(rootRes);
    while (!worklist.empty()) {
        const Resource res = worklist.back();
        worklist.pop_back();
        const std::uint32_t type = RES_GET_TYPE(res);
        if (type == URES_TABLE16 || type == URES_STRING_V2 || type == URES_INT || type == URES_ARRAY16) {
            continue;
        }
        const auto offset = static_cast<std::size_t>(RES_GET_OFFSET(res));
        if (offset == 0) continue;
        if (offset >= topWords) {
            status = U_INDEX_OUTOFBOUNDS_ERROR;
            return false;
        }
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << (offset & 7u));
        if ((visited[offset >> 3] & bit) != 0) continue;
        visited[offset >> 3] |= bit;
        const std::size_t byteOffset = offset * sizeof(std::uint32_t);
        switch (type) {
        case URES_ALIAS:
        case URES_STRING: {
            const std::int32_t count = ReadSwappedInt32(ds, inBundle + byteOffset);
            if (count < 0 || static_cast<std::size_t>(count) > (bundleByteLimit - byteOffset - 4u) / 2u) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            break;
        }
        case URES_BINARY: {
            const std::int32_t count = ReadSwappedInt32(ds, inBundle + byteOffset);
            if (count < 0 || static_cast<std::size_t>(count) > bundleByteLimit - byteOffset - 4u) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            break;
        }
        case URES_TABLE: {
            const auto count = static_cast<std::size_t>(ReadSwappedUInt16(ds, inBundle + byteOffset));
            const std::size_t keyWords = ((1u + count) + 1u) / 2u;
            if (keyWords > topWords - offset || count > topWords - offset - keyWords) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            if (needsTableSort && count > maxSortRows) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            for (std::size_t i = 0; i < count; ++i) {
                const auto keyOffset = static_cast<std::size_t>(
                    ReadSwappedUInt16(ds, inBundle + byteOffset + (1u + i) * sizeof(std::uint16_t)));
                if (keyOffset < localKeyLimit) {
                    if (!HasTerminatedKey(inBundle, keyOffset, localKeyLimit)) {
                        status = U_INDEX_OUTOFBOUNDS_ERROR;
                        return false;
                    }
                } else if (needsTableSort) {
                    status = U_INDEX_OUTOFBOUNDS_ERROR;
                    return false;
                }
                worklist.push_back(ReadSwappedUInt32(ds, inBundle + (offset + keyWords + i) * 4u));
            }
            break;
        }
        case URES_TABLE32: {
            const std::int32_t count = ReadSwappedInt32(ds, inBundle + byteOffset);
            if (count < 0 || static_cast<std::size_t>(count) > (topWords - offset - 1u) / 2u) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            const auto uCount = static_cast<std::size_t>(count);
            if (needsTableSort && uCount > maxSortRows) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            for (std::size_t i = 0; i < uCount; ++i) {
                const std::int32_t keyOffset = ReadSwappedInt32(ds, inBundle + (offset + 1u + i) * 4u);
                if (keyOffset >= 0) {
                    if (!HasTerminatedKey(inBundle, static_cast<std::size_t>(keyOffset), localKeyLimit)) {
                        status = U_INDEX_OUTOFBOUNDS_ERROR;
                        return false;
                    }
                } else if (needsTableSort) {
                    status = U_INDEX_OUTOFBOUNDS_ERROR;
                    return false;
                }
                worklist.push_back(ReadSwappedUInt32(ds, inBundle + (offset + 1u + uCount + i) * 4u));
            }
            break;
        }
        case URES_ARRAY: {
            const std::int32_t count = ReadSwappedInt32(ds, inBundle + byteOffset);
            if (count < 0 || static_cast<std::size_t>(count) > topWords - offset - 1u) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            const auto uCount = static_cast<std::size_t>(count);
            for (std::size_t i = 0; i < uCount; ++i) {
                worklist.push_back(ReadSwappedUInt32(ds, inBundle + (offset + 1u + i) * 4u));
            }
            break;
        }
        case URES_INT_VECTOR: {
            const std::int32_t count = ReadSwappedInt32(ds, inBundle + byteOffset);
            if (count < 0 || static_cast<std::size_t>(count) > topWords - offset - 1u) {
                status = U_INDEX_OUTOFBOUNDS_ERROR;
                return false;
            }
            break;
        }
        default:
            break;
        }
    }
    return true;
}

}

extern "C" {

std::int32_t APS5_VABI ucol_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ucol_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ucol_swapInverseUCA_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ucol_swapInverseUCA>(swapper, inData, length, outData, status);
}

std::int8_t APS5_VABI ucol_looksLikeCollationBinary_nid_postfix(const UDataSwapper* swapper, const void* inData,
    std::int32_t length) {
    const Session session(swapper);
    return ucol_looksLikeCollationBinary(session.Host(), inData, length);
}

std::int32_t APS5_VABI unorm2_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<SwapNormalization>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ucnv_swapAliases_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ucnv_swapAliases>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ucnv_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ucnv_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI uchar_swapNames_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<uchar_swapNames>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI utrie_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<utrie_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ubrk_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ubrk_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI udict_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<udict_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI utrie2_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<utrie2_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI utrie_swapAnyVersion_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<utrie_swapAnyVersion>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ucptrie_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    return Run<ucptrie_swap>(swapper, inData, length, outData, status);
}

std::int32_t APS5_VABI ures_swap_nid_postfix(const UDataSwapper* swapper, const void* inData, std::int32_t length,
    void* outData, std::int32_t* status) {
    if (!status) return 0;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, status, sizeof(incoming), __func__);
    if (incoming > 0) return 0;
    if (!swapper || !inData || length < -1 || (length > 0 && !outData)) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(status, &illegalArg, sizeof(illegalArg), __func__);
        return 0;
    }
    const Session session(swapper, __func__);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    std::unique_ptr<UDataSwapper, decltype(&udata_closeSwapper)> trustedSwapper(
        udata_openSwapper(
            session.Host()->inIsBigEndian,
            session.Host()->inCharset,
            session.Host()->outIsBigEndian,
            session.Host()->outCharset,
            &localStatus),
        udata_closeSwapper);
    if (!trustedSwapper || U_FAILURE(localStatus)) {
        const auto outgoing = static_cast<std::int32_t>(
            U_FAILURE(localStatus) ? localStatus : U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
        return 0;
    }
    trustedSwapper->printError = session.Host()->printError;
    trustedSwapper->printErrorContext = session.Host()->printErrorContext;
    const UDataSwapper* ds = trustedSwapper.get();
    std::int32_t result = 0;
    if (length == -1) {
        DataHeader header{};
        ReadGuest(&header, inData, sizeof(header), __func__);
        std::size_t preflightBytes = sizeof(DataHeader);
        const std::uint16_t headerSize = static_cast<std::uint16_t>(
            udata_readInt16(ds, static_cast<std::int16_t>(header.dataHeader.headerSize)));
        if (header.dataHeader.magic1 == 0xda && header.dataHeader.magic2 == 0x27 && headerSize >= sizeof(DataHeader)) {
            const auto headerBytes = static_cast<std::size_t>(headerSize);
            preflightBytes = headerBytes + sizeof(std::int32_t);
            if (!(header.info.formatVersion[0] == 1 && header.info.formatVersion[1] == 0)) {
                preflightBytes = headerBytes + 2u * sizeof(std::int32_t);
                std::int32_t rawIndex0 = 0;
                ReadGuest(&rawIndex0, static_cast<const std::uint8_t*>(inData) + headerBytes + sizeof(std::int32_t),
                    sizeof(rawIndex0), __func__);
                const std::int32_t indexLength = udata_readInt32(ds, rawIndex0) & 0xff;
                if (indexLength > 0) {
                    preflightBytes = headerBytes + (1u + static_cast<std::size_t>(indexLength)) * sizeof(std::int32_t);
                }
            }
        }
        std::vector<std::uint8_t> hostIn(preflightBytes);
        ReadGuest(hostIn.data(), inData, preflightBytes, __func__);
        DataHeader copiedHeader{};
        std::memcpy(&copiedHeader, hostIn.data(), sizeof(copiedHeader));
        const auto copiedHeaderSize = static_cast<std::size_t>(static_cast<std::uint16_t>(
            udata_readInt16(ds, static_cast<std::int16_t>(copiedHeader.dataHeader.headerSize))));
        bool preflightBounded = true;
        if (copiedHeader.dataHeader.magic1 == 0xda && copiedHeader.dataHeader.magic2 == 0x27 &&
            copiedHeaderSize >= sizeof(DataHeader)) {
            if (copiedHeaderSize + sizeof(std::int32_t) > hostIn.size()) {
                preflightBounded = false;
            } else if (!(copiedHeader.info.formatVersion[0] == 1 && copiedHeader.info.formatVersion[1] == 0)) {
                if (copiedHeaderSize + 2u * sizeof(std::int32_t) > hostIn.size()) {
                    preflightBounded = false;
                } else {
                    const std::int32_t copiedIndexLength =
                        ReadSwappedInt32(ds, hostIn.data() + copiedHeaderSize + sizeof(std::int32_t)) & 0xff;
                    if (copiedIndexLength > 0 &&
                        copiedHeaderSize + (1u + static_cast<std::size_t>(copiedIndexLength)) * sizeof(std::int32_t) >
                            hostIn.size()) {
                        preflightBounded = false;
                    }
                }
            }
        }
        if (preflightBounded) {
            result = ures_swap(ds, hostIn.data(), -1, nullptr, &localStatus);
        } else {
            localStatus = U_INDEX_OUTOFBOUNDS_ERROR;
            result = 0;
        }
    } else if (length == 0) {
        std::uint8_t dummy = 0;
        result = ures_swap(ds, &dummy, 0, &dummy, &localStatus);
    } else {
        const auto byteCount = static_cast<std::size_t>(length);
        RequireWritable(outData, byteCount, __func__);
        std::vector<std::uint8_t> hostIn(byteCount);
        ReadGuest(hostIn.data(), inData, byteCount, __func__);
        if (ValidateResBundleForSwap(ds, hostIn, localStatus)) {
            std::vector<std::uint8_t> hostOut(byteCount);
            result = ures_swap(ds, hostIn.data(), length, hostOut.data(), &localStatus);
            if (U_SUCCESS(localStatus) && result > 0) {
                const std::size_t writeBytes = std::min<std::size_t>(static_cast<std::size_t>(result), byteCount);
                WriteGuest(outData, hostOut.data(), writeBytes, __func__);
            }
        }
    }
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    return result;
}

std::int32_t APS5_VABI uprv_ebcdicFromAscii_nid_postfix(const UDataSwapper* swapper, const void* inData,
    std::int32_t length, void* outData, std::int32_t* status) {
    if (!status) return 0;
    std::int32_t incoming = 0;
    ReadGuest(&incoming, status, sizeof(incoming), __func__);
    if (incoming > 0) return 0;
    if (!swapper || !inData || length < 0 || (length > 0 && !outData)) {
        const std::int32_t illegalArg = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        WriteGuest(status, &illegalArg, sizeof(illegalArg), __func__);
        return 0;
    }
    const Session session(swapper, __func__);
    if (length > 0) {
        const auto byteCount = static_cast<std::size_t>(length);
        RequireReadable(inData, byteCount, __func__);
        RequireWritable(outData, byteCount, __func__);
    }
    const GuestArena::HostWrite outWrite(outData, length > 0 ? static_cast<std::size_t>(length) : 0u);
    UErrorCode localStatus = static_cast<UErrorCode>(incoming);
    const std::int32_t result = uprv_ebcdicFromAscii(session.Host(), inData, length, outData, &localStatus);
    const auto outgoing = static_cast<std::int32_t>(localStatus);
    WriteGuest(status, &outgoing, sizeof(outgoing), __func__);
    return result;
}

}
