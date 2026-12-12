#include "prx/libSceIcu/ConverterCallbacks.hpp"
#include "prx/libSceIcu/include/InventoryExports.hpp"
#include "prx/libSceIcu/include/LegacyExports.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/ucnv.h"
#include "ucnv_io.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

constexpr auto HostOpen = &ucnv_open;
constexpr auto HostClose = &ucnv_close;
constexpr auto HostGetName = &ucnv_getName;
constexpr auto HostReset = &ucnv_reset;
constexpr auto HostSetFallback = &ucnv_setFallback;
constexpr auto HostSetSubstChars = &ucnv_setSubstChars;
constexpr auto HostFromUnicode = &ucnv_fromUnicode;
constexpr auto HostToUnicode = &ucnv_toUnicode;
constexpr auto HostToUChars = &ucnv_toUChars;
constexpr auto HostConvertEx = &ucnv_convertEx;

struct RestoreErrno {
    int saved = errno;
    ~RestoreErrno() { errno = saved; }
};

void CopyIn(void* destination, const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    const RestoreErrno restore;
    if (!GuestCopyIn_nid_no_patch(destination, source, bytes)) GuestFault_nid_no_patch(caller);
}

void CopyOut(void* destination, const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    const RestoreErrno restore;
    if (!GuestCopyOut_nid_no_patch(destination, source, bytes)) GuestFault_nid_no_patch(caller);
}

void RequireReadable(const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    const RestoreErrno restore;
    if (!GuestReadable_nid_no_patch(source, bytes)) GuestFault_nid_no_patch(caller);
}

void RequireWritable(void* destination, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    const RestoreErrno restore;
    if (!GuestWritable_nid_no_patch(destination, bytes)) GuestFault_nid_no_patch(caller);
}

std::int32_t ReadStatus(std::int32_t* error, const char* caller) {
    std::int32_t status = 0;
    CopyIn(&status, error, sizeof(status), caller);
    return status;
}

void WriteStatusIfChanged(std::int32_t* error, std::int32_t status, std::int32_t previous, const char* caller) {
    if (status == previous) return;
    CopyOut(error, &status, sizeof(status), caller);
}

std::string CopyGuestCString(const char* source, const char* caller) {
    std::string result;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offset = 0;
    for (;;) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto current = base + offset;
        const std::size_t pageRemaining = 4096 - current % 4096;
        const std::size_t count = pageRemaining < 256 ? pageRemaining : 256;
        char buffer[256];
        CopyIn(buffer, reinterpret_cast<const void*>(current), count, caller);
        const auto* end = static_cast<const char*>(std::memchr(buffer, 0, count));
        result.append(buffer, end ? static_cast<std::size_t>(end - buffer) : count);
        if (end) return result;
        offset += count;
    }
}

std::u16string CopyGuestU16String(const char16_t* source, const char* caller) {
    std::u16string result;
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offsetUnits = 0;
    for (;;) {
        if (offsetUnits > (std::numeric_limits<std::uintptr_t>::max() - base) / sizeof(char16_t))
            GuestFault_nid_no_patch(caller);
        const auto current = base + offsetUnits * sizeof(char16_t);
        const std::size_t pageRemainingBytes = 4096 - current % 4096;
        const std::size_t pageUnits = std::max<std::size_t>(1, pageRemainingBytes / sizeof(char16_t));
        const std::size_t count = std::min<std::size_t>(pageUnits, 128);
        char16_t buffer[128];
        CopyIn(buffer, reinterpret_cast<const void*>(current), count * sizeof(char16_t), caller);
        const auto* end = std::find(buffer, buffer + count, char16_t{0});
        result.append(buffer, static_cast<std::size_t>(end - buffer));
        if (end != buffer + count) return result;
        offsetUnits += count;
    }
}

bool CopyGuestConverterName(const char* source, std::string& result, const char* caller) {
    result.clear();
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offset = 0;
    bool seenComma = false;
    for (;;) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) GuestFault_nid_no_patch(caller);
        const auto current = base + offset;
        const std::size_t pageRemaining = 4096 - current % 4096;
        std::size_t count = pageRemaining < 256 ? pageRemaining : 256;
        if (!seenComma) {
            const std::size_t baseRemaining = static_cast<std::size_t>(UCNV_MAX_CONVERTER_NAME_LENGTH) - result.size();
            if (baseRemaining == 0) return false;
            if (count > baseRemaining) count = baseRemaining;
        }
        char buffer[256];
        CopyIn(buffer, reinterpret_cast<const void*>(current), count, caller);
        const auto* end = static_cast<const char*>(std::memchr(buffer, 0, count));
        const std::size_t chunkLen = end ? static_cast<std::size_t>(end - buffer) : count;
        if (!seenComma) {
            const auto* comma = static_cast<const char*>(std::memchr(buffer, UCNV_OPTION_SEP_CHAR, chunkLen));
            if (comma) seenComma = true;
        }
        result.append(buffer, chunkLen);
        if (end) return true;
        if (!seenComma && result.size() >= static_cast<std::size_t>(UCNV_MAX_CONVERTER_NAME_LENGTH)) return false;
        offset += count;
    }
}

bool CopyGuestConverterNameU16(const char16_t* source, std::u16string& result, const char* caller) {
    result.clear();
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offsetUnits = 0;
    for (;;) {
        if (offsetUnits > (std::numeric_limits<std::uintptr_t>::max() - base) / sizeof(char16_t))
            GuestFault_nid_no_patch(caller);
        const std::size_t remaining = static_cast<std::size_t>(UCNV_MAX_CONVERTER_NAME_LENGTH) - result.size();
        if (remaining == 0) return false;
        const auto current = base + offsetUnits * sizeof(char16_t);
        const std::size_t pageRemainingBytes = 4096 - current % 4096;
        const std::size_t pageUnits = std::max<std::size_t>(1, pageRemainingBytes / sizeof(char16_t));
        const std::size_t count = std::min<std::size_t>({pageUnits, std::size_t{128}, remaining});
        char16_t buffer[128];
        CopyIn(buffer, reinterpret_cast<const void*>(current), count * sizeof(char16_t), caller);
        const auto* end = std::find(buffer, buffer + count, char16_t{0});
        result.append(buffer, static_cast<std::size_t>(end - buffer));
        if (end != buffer + count) return true;
        if (result.size() >= static_cast<std::size_t>(UCNV_MAX_CONVERTER_NAME_LENGTH)) return false;
        offsetUnits += count;
    }
}

std::size_t CopyCountForTerminatedResult(std::int32_t result, std::int32_t capacity, UErrorCode status) {
    if (result < 0 || capacity <= 0) return 0;
    const auto written = std::min(static_cast<std::size_t>(result), static_cast<std::size_t>(capacity));
    if (U_SUCCESS(status) && result < capacity) return written + 1;
    return written;
}

bool CanUseGetNextUCharLookahead(const UConverter* converter, const char* data, std::size_t length) {
    if (length == 0) return false;
    UErrorCode pendingStatus = U_ZERO_ERROR;
    if (ucnv_toUCountPending(converter, &pendingStatus) != 0 || U_FAILURE(pendingStatus)) return false;
    const auto type = ucnv_getType(converter);
    if (type == UCNV_LATIN_1) return true;
    if (type == UCNV_US_ASCII) return static_cast<unsigned char>(data[0]) < 0x80;
    if (type == UCNV_UTF8) {
        const auto b0 = static_cast<unsigned char>(data[0]);
        if (b0 < 0x80) return true;
        if (b0 >= 0xC2 && b0 <= 0xDF) {
            return length >= 2 && (static_cast<unsigned char>(data[1]) & 0xC0) == 0x80;
        }
        if (b0 >= 0xE0 && b0 <= 0xEF) {
            if (length < 3) return false;
            const auto b1 = static_cast<unsigned char>(data[1]);
            const auto b2 = static_cast<unsigned char>(data[2]);
            if ((b2 & 0xC0) != 0x80) return false;
            if (b0 == 0xE0) return b1 >= 0xA0 && b1 <= 0xBF;
            if (b0 == 0xED) return b1 >= 0x80 && b1 <= 0x9F;
            return (b1 & 0xC0) == 0x80;
        }
        if (b0 >= 0xF0 && b0 <= 0xF4) {
            if (length < 4) return false;
            const auto b1 = static_cast<unsigned char>(data[1]);
            const auto b2 = static_cast<unsigned char>(data[2]);
            const auto b3 = static_cast<unsigned char>(data[3]);
            if ((b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
            if (b0 == 0xF0) return b1 >= 0x90 && b1 <= 0xBF;
            if (b0 == 0xF4) return b1 >= 0x80 && b1 <= 0x8F;
            return (b1 & 0xC0) == 0x80;
        }
        return false;
    }
    if (type == UCNV_UTF16_BigEndian || type == UCNV_UTF16_LittleEndian) {
        if (length < 2) return false;
        const bool be = type == UCNV_UTF16_BigEndian;
        const auto readUnit = [data, be](std::size_t off) -> std::uint16_t {
            const auto b0 = static_cast<std::uint16_t>(static_cast<unsigned char>(data[off]));
            const auto b1 = static_cast<std::uint16_t>(static_cast<unsigned char>(data[off + 1]));
            return be ? static_cast<std::uint16_t>((b0 << 8) | b1) : static_cast<std::uint16_t>(b0 | (b1 << 8));
        };
        const std::uint16_t first = readUnit(0);
        if (first < 0xD800 || first > 0xDFFF) return true;
        if (first <= 0xDBFF && length >= 4) {
            const std::uint16_t second = readUnit(2);
            return second >= 0xDC00 && second <= 0xDFFF;
        }
        return false;
    }
    if (type == UCNV_UTF32_BigEndian || type == UCNV_UTF32_LittleEndian) {
        if (length < 4) return false;
        const auto b0 = static_cast<std::uint32_t>(static_cast<unsigned char>(data[0]));
        const auto b1 = static_cast<std::uint32_t>(static_cast<unsigned char>(data[1]));
        const auto b2 = static_cast<std::uint32_t>(static_cast<unsigned char>(data[2]));
        const auto b3 = static_cast<std::uint32_t>(static_cast<unsigned char>(data[3]));
        const std::uint32_t cp = type == UCNV_UTF32_BigEndian
                                     ? ((b0 << 24) | (b1 << 16) | (b2 << 8) | b3)
                                     : (b0 | (b1 << 8) | (b2 << 16) | (b3 << 24));
        return cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF);
    }
    return false;
}

}

#undef ucnv_open
#undef ucnv_close
#undef ucnv_getName
#undef ucnv_reset
#undef ucnv_setFallback
#undef ucnv_setSubstChars
#undef ucnv_fromUnicode
#undef ucnv_toUnicode
#undef ucnv_toUChars
#undef ucnv_convertEx

extern "C" {

UConverter* APS5_VABI ucnv_open(const char* converterName, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return nullptr;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    std::string nameCopy;
    const char* hostName = nullptr;
    if (converterName) {
        if (!CopyGuestConverterName(converterName, nameCopy, __func__)) {
            WriteStatusIfChanged(err, static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR), incoming, __func__);
            return nullptr;
        }
        hostName = nameCopy.c_str();
    }
    auto status = static_cast<UErrorCode>(incoming);
    UConverter* result = HostOpen(hostName, &status);
    if (static_cast<std::int32_t>(status) != incoming) {
        const auto finalStatus = static_cast<std::int32_t>(status);
        if (!GuestCopyOut_nid_no_patch(err, &finalStatus, sizeof(finalStatus))) {
            HostClose(result);
            GuestFault_nid_no_patch(__func__);
        }
    }
    return result;
}

void APS5_VABI ucnv_close(UConverter* converter) {
    const RestoreErrno restore;
    if (!converter) return;
    struct ReleaseGuard {
        UConverter* handle;
        ~ReleaseGuard() { ReleaseConverterCallbacks_nid_no_patch(handle); }
    } releaseGuard{converter};
    HostClose(converter);
}

const char* APS5_VABI ucnv_getName(const UConverter* converter, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return nullptr;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    auto status = static_cast<UErrorCode>(incoming);
    const char* name = HostGetName(converter, &status);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
    return name;
}

void APS5_VABI ucnv_reset(UConverter* converter) {
    const RestoreErrno restore;
    HostReset(converter);
}

void APS5_VABI ucnv_setFallback(UConverter* cnv, std::int8_t usesFallback) {
    const RestoreErrno restore;
    if (!cnv) GuestFault_nid_no_patch(__func__);
    HostSetFallback(cnv, usesFallback != 0);
}

void APS5_VABI ucnv_setSubstChars(UConverter* converter, const char* subChars, std::int8_t len, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    std::array<char, 128> hostSub{};
    const char* hostSubPtr = nullptr;
    if (subChars && len > 0) {
        CopyIn(hostSub.data(), subChars, static_cast<std::size_t>(len), __func__);
        hostSubPtr = hostSub.data();
    } else if (subChars) {
        hostSubPtr = hostSub.data();
    }
    auto status = static_cast<UErrorCode>(incoming);
    HostSetSubstChars(converter, hostSubPtr, len, &status);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_fromUnicode(UConverter* converter, char** target, const char* targetLimit,
                                const char16_t** source, const char16_t* sourceLimit, std::int32_t* offsets,
                                std::int8_t flush, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!converter || !target || !source) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    char* guestTarget = nullptr;
    const char16_t* guestSource = nullptr;
    CopyIn(&guestTarget, target, sizeof(guestTarget), __func__);
    CopyIn(&guestSource, source, sizeof(guestSource), __func__);
    if (!guestTarget || !targetLimit || targetLimit < guestTarget ||
        (guestSource == nullptr) != (sourceLimit == nullptr) ||
        (guestSource && sourceLimit < guestSource)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    const auto sourceCount = guestSource ? static_cast<std::size_t>(sourceLimit - guestSource) : std::size_t{0};
    const auto targetCount = static_cast<std::size_t>(targetLimit - guestTarget);
    if (sourceCount > std::numeric_limits<std::size_t>::max() / sizeof(char16_t) ||
        (offsets && targetCount > std::numeric_limits<std::size_t>::max() / sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    RequireReadable(guestSource, sourceCount * sizeof(char16_t), __func__);
    RequireWritable(guestTarget, targetCount, __func__);
    if (offsets) RequireWritable(offsets, targetCount * sizeof(std::int32_t), __func__);

    std::vector<char16_t> hostSource(sourceCount);
    if (sourceCount > 0) CopyIn(hostSource.data(), guestSource, sourceCount * sizeof(char16_t), __func__);
    std::vector<char> hostTarget(targetCount);
    std::vector<std::int32_t> hostOffsets(offsets ? targetCount : 0);

    char* targetCursor = hostTarget.data();
    const char* targetEnd = targetCursor + targetCount;
    const char16_t* sourceCursor = hostSource.data();
    const char16_t* sourceEnd = sourceCursor + sourceCount;
    char dummyTarget = 0;
    char16_t dummySource = 0;
    if (targetCount == 0) {
        targetCursor = &dummyTarget;
        targetEnd = &dummyTarget;
    }
    if (sourceCount == 0) {
        sourceCursor = &dummySource;
        sourceEnd = &dummySource;
    }
    char* const targetStart = targetCursor;
    const char16_t* const sourceStart = sourceCursor;

    HostFromUnicode(converter, &targetCursor, targetEnd, &sourceCursor, sourceEnd,
                    offsets && targetCount > 0 ? hostOffsets.data() : nullptr, flush != 0, &status);

    const auto written = static_cast<std::size_t>(targetCursor - targetStart);
    const auto consumed = static_cast<std::size_t>(sourceCursor - sourceStart);
    if (written > 0) {
        CopyOut(guestTarget, hostTarget.data(), written, __func__);
        if (offsets) CopyOut(offsets, hostOffsets.data(), written * sizeof(std::int32_t), __func__);
    }
    if (written > 0) {
        char* updatedTarget = guestTarget + written;
        CopyOut(target, &updatedTarget, sizeof(updatedTarget), __func__);
    }
    if (consumed > 0) {
        const char16_t* updatedSource = guestSource + consumed;
        CopyOut(source, &updatedSource, sizeof(updatedSource), __func__);
    }
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_toUnicode(UConverter* converter, char16_t** target, const char16_t* targetLimit,
                              const char** source, const char* sourceLimit, std::int32_t* offsets,
                              std::int8_t flush, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!converter || !target || !source) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    char16_t* guestTarget = nullptr;
    const char* guestSource = nullptr;
    CopyIn(&guestTarget, target, sizeof(guestTarget), __func__);
    CopyIn(&guestSource, source, sizeof(guestSource), __func__);
    if (!guestTarget || !targetLimit || targetLimit < guestTarget ||
        (guestSource == nullptr) != (sourceLimit == nullptr) ||
        (guestSource && sourceLimit < guestSource)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    const auto sourceCount = guestSource ? static_cast<std::size_t>(sourceLimit - guestSource) : std::size_t{0};
    const auto targetCount = static_cast<std::size_t>(targetLimit - guestTarget);
    if (targetCount > std::numeric_limits<std::size_t>::max() / sizeof(char16_t) ||
        (offsets && targetCount > std::numeric_limits<std::size_t>::max() / sizeof(std::int32_t))) {
        GuestFault_nid_no_patch(__func__);
    }
    RequireReadable(guestSource, sourceCount, __func__);
    RequireWritable(guestTarget, targetCount * sizeof(char16_t), __func__);
    if (offsets) RequireWritable(offsets, targetCount * sizeof(std::int32_t), __func__);

    std::vector<char> hostSource(sourceCount);
    if (sourceCount > 0) CopyIn(hostSource.data(), guestSource, sourceCount, __func__);
    std::vector<char16_t> hostTarget(targetCount);
    std::vector<std::int32_t> hostOffsets(offsets ? targetCount : 0);

    char16_t* targetCursor = hostTarget.data();
    const char16_t* targetEnd = targetCursor + targetCount;
    const char* sourceCursor = hostSource.data();
    const char* sourceEnd = sourceCursor + sourceCount;
    char16_t dummyTarget = 0;
    char dummySource = 0;
    if (targetCount == 0) {
        targetCursor = &dummyTarget;
        targetEnd = &dummyTarget;
    }
    if (sourceCount == 0) {
        sourceCursor = &dummySource;
        sourceEnd = &dummySource;
    }
    char16_t* const targetStart = targetCursor;
    const char* const sourceStart = sourceCursor;

    HostToUnicode(converter, &targetCursor, targetEnd, &sourceCursor, sourceEnd,
                  offsets && targetCount > 0 ? hostOffsets.data() : nullptr, flush != 0, &status);

    const auto written = static_cast<std::size_t>(targetCursor - targetStart);
    const auto consumed = static_cast<std::size_t>(sourceCursor - sourceStart);
    if (written > 0) {
        CopyOut(guestTarget, hostTarget.data(), written * sizeof(char16_t), __func__);
        if (offsets) CopyOut(offsets, hostOffsets.data(), written * sizeof(std::int32_t), __func__);
    }
    if (written > 0) {
        char16_t* updatedTarget = guestTarget + written;
        CopyOut(target, &updatedTarget, sizeof(updatedTarget), __func__);
    }
    if (consumed > 0) {
        const char* updatedSource = guestSource + consumed;
        CopyOut(source, &updatedSource, sizeof(updatedSource), __func__);
    }
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

std::int32_t APS5_VABI ucnv_toUChars(UConverter* cnv, char16_t* dest, std::int32_t destCapacity,
                                     const char* src, std::int32_t srcLength, std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    if (!cnv || destCapacity < 0 || (destCapacity > 0 && !dest) || srcLength < -1 || (srcLength > 0 && !src)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return 0;
    }
    std::string hostSrcString;
    std::vector<char> hostSrcBytes;
    const char* hostSrcPtr = nullptr;
    std::int32_t hostSrcLen = srcLength;
    if (src) {
        if (srcLength < 0) {
            hostSrcString = CopyGuestCString(src, __func__);
            hostSrcPtr = hostSrcString.c_str();
            hostSrcLen = -1;
        } else if (srcLength > 0) {
            const auto count = static_cast<std::size_t>(srcLength);
            RequireReadable(src, count, __func__);
            hostSrcBytes.resize(count);
            CopyIn(hostSrcBytes.data(), src, count, __func__);
            hostSrcPtr = hostSrcBytes.data();
        } else {
            hostSrcPtr = "";
        }
    }
    std::vector<char16_t> hostDest;
    if (dest && destCapacity > 0) {
        const auto cap = static_cast<std::size_t>(destCapacity);
        if (cap > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
        RequireWritable(dest, cap * sizeof(char16_t), __func__);
        hostDest.resize(cap);
    }
    const std::int32_t result = HostToUChars(cnv, destCapacity > 0 ? hostDest.data() : nullptr, destCapacity,
                                             hostSrcPtr, hostSrcLen, &status);
    const std::size_t toCopy = CopyCountForTerminatedResult(result, destCapacity, status);
    if (dest && toCopy > 0) CopyOut(dest, hostDest.data(), toCopy * sizeof(char16_t), __func__);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

void APS5_VABI ucnv_convertEx(UConverter* targetCnv, UConverter* sourceCnv, char** target, const char* targetLimit,
                              const char** source, const char* sourceLimit, char16_t* pivotStart,
                              char16_t** pivotSource, char16_t** pivotTarget, const char16_t* pivotLimit,
                              std::int8_t reset, std::int8_t flush, std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!targetCnv || !sourceCnv || !target || !source) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    char* guestTarget = nullptr;
    const char* guestSource = nullptr;
    CopyIn(&guestTarget, target, sizeof(guestTarget), __func__);
    CopyIn(&guestSource, source, sizeof(guestSource), __func__);
    if (!guestTarget || !targetLimit || !guestSource || targetLimit < guestTarget ||
        (sourceLimit != nullptr && sourceLimit < guestSource)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }

    const bool hasPivot = pivotStart != nullptr;
    char16_t* guestPivotSource = nullptr;
    char16_t* guestPivotTarget = nullptr;
    std::vector<char16_t> hostPivot;
    char16_t* hostPivotSource = nullptr;
    char16_t* hostPivotTarget = nullptr;
    if (hasPivot) {
        if (!pivotSource || !pivotTarget || !pivotLimit || pivotLimit <= pivotStart) {
            status = U_ILLEGAL_ARGUMENT_ERROR;
            WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
            return;
        }
        CopyIn(&guestPivotSource, pivotSource, sizeof(guestPivotSource), __func__);
        CopyIn(&guestPivotTarget, pivotTarget, sizeof(guestPivotTarget), __func__);
        if (!reset) {
            if (!guestPivotSource || !guestPivotTarget || guestPivotSource < pivotStart ||
                guestPivotTarget < guestPivotSource || pivotLimit < guestPivotTarget) {
                status = U_ILLEGAL_ARGUMENT_ERROR;
                WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
                return;
            }
        }
        const auto pivotCap = static_cast<std::size_t>(pivotLimit - pivotStart);
        if (pivotCap > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
        RequireWritable(pivotStart, pivotCap * sizeof(char16_t), __func__);
        hostPivot.resize(pivotCap);
        if (!reset) {
            const auto srcOffset = static_cast<std::size_t>(guestPivotSource - pivotStart);
            const auto liveCount = static_cast<std::size_t>(guestPivotTarget - guestPivotSource);
            if (liveCount > 0) {
                CopyIn(hostPivot.data() + srcOffset, guestPivotSource, liveCount * sizeof(char16_t), __func__);
            }
            hostPivotSource = hostPivot.data() + srcOffset;
            hostPivotTarget = hostPivot.data() + srcOffset + liveCount;
        } else {
            hostPivotSource = hostPivot.data();
            hostPivotTarget = hostPivot.data();
        }
    }

    std::string hostSourceString;
    std::vector<char> hostSourceBytes;
    const char* sourceCursor = nullptr;
    std::size_t sourceCount = 0;
    if (sourceLimit == nullptr) {
        hostSourceString = CopyGuestCString(guestSource, __func__);
        sourceCount = hostSourceString.size();
        sourceCursor = hostSourceString.data();
    } else {
        sourceCount = static_cast<std::size_t>(sourceLimit - guestSource);
        RequireReadable(guestSource, sourceCount, __func__);
        hostSourceBytes.resize(sourceCount);
        if (sourceCount > 0) CopyIn(hostSourceBytes.data(), guestSource, sourceCount, __func__);
        sourceCursor = hostSourceBytes.data();
    }
    const auto targetCount = static_cast<std::size_t>(targetLimit - guestTarget);
    RequireWritable(guestTarget, targetCount, __func__);
    std::vector<char> hostTarget(targetCount);

    char* targetCursor = hostTarget.data();
    const char* targetEnd = targetCursor + targetCount;
    const char* sourceEnd = sourceCursor + sourceCount;
    char dummyTarget = 0;
    char dummySource = 0;
    if (targetCount == 0) {
        targetCursor = &dummyTarget;
        targetEnd = &dummyTarget;
    }
    if (sourceCount == 0) {
        sourceCursor = &dummySource;
        sourceEnd = &dummySource;
    }
    char* const targetStart = targetCursor;
    const char* const sourceStart = sourceCursor;

    HostConvertEx(targetCnv, sourceCnv, &targetCursor, targetEnd, &sourceCursor, sourceEnd,
                  hasPivot ? hostPivot.data() : nullptr,
                  hasPivot ? &hostPivotSource : nullptr,
                  hasPivot ? &hostPivotTarget : nullptr,
                  hasPivot ? hostPivot.data() + hostPivot.size() : nullptr,
                  reset != 0, flush != 0, &status);

    const auto written = static_cast<std::size_t>(targetCursor - targetStart);
    const auto consumed = static_cast<std::size_t>(sourceCursor - sourceStart);
    const bool wroteTerminator = flush != 0 && U_SUCCESS(status) && written < targetCount;
    const std::size_t copyBytes = written + (wroteTerminator ? std::size_t{1} : std::size_t{0});
    if (copyBytes > 0) {
        CopyOut(guestTarget, hostTarget.data(), copyBytes, __func__);
    }
    if (written > 0) {
        char* updatedTarget = guestTarget + written;
        CopyOut(target, &updatedTarget, sizeof(updatedTarget), __func__);
    }
    if (consumed > 0) {
        const char* updatedSource = guestSource + consumed;
        CopyOut(source, &updatedSource, sizeof(updatedSource), __func__);
    }
    if (hasPivot) {
        const auto newSrcOff = static_cast<std::size_t>(hostPivotSource - hostPivot.data());
        const auto newTgtOff = static_cast<std::size_t>(hostPivotTarget - hostPivot.data());
        if (newTgtOff > newSrcOff) {
            CopyOut(pivotStart + newSrcOff, hostPivot.data() + newSrcOff,
                    (newTgtOff - newSrcOff) * sizeof(char16_t), __func__);
        }
        char16_t* updatedPivotSource = pivotStart + newSrcOff;
        char16_t* updatedPivotTarget = pivotStart + newTgtOff;
        CopyOut(pivotSource, &updatedPivotSource, sizeof(updatedPivotSource), __func__);
        CopyOut(pivotTarget, &updatedPivotTarget, sizeof(updatedPivotTarget), __func__);
    }
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
}

UConverter* APS5_VABI ucnv_openU_nid_postfix(const char16_t* name, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return nullptr;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    std::u16string nameCopy;
    const char16_t* hostName = nullptr;
    if (name) {
        if (!CopyGuestConverterNameU16(name, nameCopy, __func__)) {
            WriteStatusIfChanged(err, static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR), incoming, __func__);
            return nullptr;
        }
        hostName = nameCopy.c_str();
    }
    auto status = static_cast<UErrorCode>(incoming);
    UConverter* result = ucnv_openU(hostName, &status);
    if (static_cast<std::int32_t>(status) != incoming) {
        const auto finalStatus = static_cast<std::int32_t>(status);
        if (!GuestCopyOut_nid_no_patch(err, &finalStatus, sizeof(finalStatus))) {
            HostClose(result);
            GuestFault_nid_no_patch(__func__);
        }
    }
    return result;
}

UConverter* APS5_VABI ucnv_openCCSID_nid_postfix(std::int32_t codepage, std::int32_t platform, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return nullptr;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    auto status = static_cast<UErrorCode>(incoming);
    UConverter* result = ucnv_openCCSID(codepage, static_cast<UConverterPlatform>(platform), &status);
    if (static_cast<std::int32_t>(status) != incoming) {
        const auto finalStatus = static_cast<std::int32_t>(status);
        if (!GuestCopyOut_nid_no_patch(err, &finalStatus, sizeof(finalStatus))) {
            HostClose(result);
            GuestFault_nid_no_patch(__func__);
        }
    }
    return result;
}

UConverter* APS5_VABI ucnv_safeClone_nid_postfix(const UConverter* cnv, void* stackBuffer, std::int32_t* pBufferSize,
                                                 std::int32_t* status) {
    const RestoreErrno restore;
    if (!status) return nullptr;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    auto hostStatus = static_cast<UErrorCode>(incoming);
    if (!cnv) {
        hostStatus = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(status, static_cast<std::int32_t>(hostStatus), incoming, __func__);
        return nullptr;
    }
    std::int32_t hostBufferSize = 0;
    std::int32_t* hostBufferSizePtr = nullptr;
    if (pBufferSize) {
        CopyIn(&hostBufferSize, pBufferSize, sizeof(hostBufferSize), __func__);
        hostBufferSizePtr = &hostBufferSize;
    }
    const std::int32_t incomingBufferSize = hostBufferSize;
    (void)stackBuffer;
    UConverter* cloned = ucnv_safeClone(cnv, nullptr, hostBufferSizePtr, &hostStatus);
    if (cloned) CloneConverterCallbacks_nid_no_patch(cloned);
    if (pBufferSize && hostBufferSize != incomingBufferSize) {
        if (!GuestCopyOut_nid_no_patch(pBufferSize, &hostBufferSize, sizeof(hostBufferSize))) {
            if (cloned) {
                HostClose(cloned);
                ReleaseConverterCallbacks_nid_no_patch(cloned);
            }
            GuestFault_nid_no_patch(__func__);
        }
    }
    if (static_cast<std::int32_t>(hostStatus) != incoming) {
        const auto finalStatus = static_cast<std::int32_t>(hostStatus);
        if (!GuestCopyOut_nid_no_patch(status, &finalStatus, sizeof(finalStatus))) {
            if (cloned) {
                HostClose(cloned);
                ReleaseConverterCallbacks_nid_no_patch(cloned);
            }
            GuestFault_nid_no_patch(__func__);
        }
    }
    return cloned;
}

void APS5_VABI ucnv_resetFromUnicode_nid_postfix(UConverter* converter) {
    const RestoreErrno restore;
    ucnv_resetFromUnicode(converter);
}

void APS5_VABI ucnv_resetToUnicode_nid_postfix(UConverter* converter) {
    const RestoreErrno restore;
    ucnv_resetToUnicode(converter);
}

std::int8_t APS5_VABI ucnv_getMaxCharSize_nid_postfix(const UConverter* converter) {
    if (!converter) GuestFault_nid_no_patch(__func__);
    return ucnv_getMaxCharSize(converter);
}

std::int8_t APS5_VABI ucnv_getMinCharSize_nid_postfix(const UConverter* converter) {
    if (!converter) GuestFault_nid_no_patch(__func__);
    return ucnv_getMinCharSize(converter);
}

std::int32_t APS5_VABI ucnv_getType_nid_postfix(const UConverter* converter) {
    if (!converter) GuestFault_nid_no_patch(__func__);
    return static_cast<std::int32_t>(ucnv_getType(converter));
}

std::int32_t APS5_VABI ucnv_getCCSID_nid_postfix(const UConverter* converter, std::int32_t* err) {
    if (!err) return -1;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return -1;
    auto status = static_cast<UErrorCode>(incoming);
    const std::int32_t result = ucnv_getCCSID(converter, &status);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_getPlatform_nid_postfix(const UConverter* converter, std::int32_t* err) {
    if (!err) return static_cast<std::int32_t>(UCNV_UNKNOWN);
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return static_cast<std::int32_t>(UCNV_UNKNOWN);
    auto status = static_cast<UErrorCode>(incoming);
    const auto result = static_cast<std::int32_t>(ucnv_getPlatform(converter, &status));
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

void APS5_VABI ucnv_getStarters_nid_postfix(const UConverter* converter, std::int8_t* starters, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    if (!converter) GuestFault_nid_no_patch(__func__);
    auto status = static_cast<UErrorCode>(incoming);
    if (!starters) {
        ucnv_getStarters(converter, nullptr, &status);
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    RequireWritable(starters, 256, __func__);
    UBool hostStarters[256]{};
    ucnv_getStarters(converter, hostStarters, &status);
    if (U_SUCCESS(status)) CopyOut(starters, hostStarters, sizeof(hostStarters), __func__);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_getSubstChars_nid_postfix(const UConverter* converter, char* subChars, std::int8_t* len,
                                              std::int32_t* err) {
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!len) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    std::int8_t hostLen = 0;
    CopyIn(&hostLen, len, sizeof(hostLen), __func__);
    const std::int8_t incomingLen = hostLen;
    std::array<char, 128> hostBuffer{};
    char* hostBufPtr = subChars ? hostBuffer.data() : nullptr;
    ucnv_getSubstChars(converter, hostBufPtr, &hostLen, &status);
    if (U_SUCCESS(status) && subChars && hostLen > 0) {
        CopyOut(subChars, hostBuffer.data(), static_cast<std::size_t>(hostLen), __func__);
    }
    if (hostLen != incomingLen) CopyOut(len, &hostLen, sizeof(hostLen), __func__);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_setSubstString_nid_postfix(UConverter* cnv, const char16_t* s, std::int32_t length,
                                               std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!cnv || (s == nullptr && length != 0) || length < -1) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    std::u16string hostStr;
    std::vector<char16_t> hostBuf;
    const char16_t* hostPtr = nullptr;
    if (s) {
        if (length < 0) {
            hostStr = CopyGuestU16String(s, __func__);
            hostPtr = hostStr.c_str();
        } else if (length > 0) {
            const auto count = static_cast<std::size_t>(length);
            if (count > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
            RequireReadable(s, count * sizeof(char16_t), __func__);
            hostBuf.resize(count);
            CopyIn(hostBuf.data(), s, count * sizeof(char16_t), __func__);
            hostPtr = hostBuf.data();
        } else {
            hostPtr = u"";
        }
    }
    ucnv_setSubstString(cnv, hostPtr, length, &status);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_getInvalidChars_nid_postfix(const UConverter* converter, char* errBytes, std::int8_t* len,
                                                std::int32_t* err) {
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!len) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    std::int8_t hostLen = 0;
    CopyIn(&hostLen, len, sizeof(hostLen), __func__);
    const std::int8_t incomingLen = hostLen;
    std::array<char, 128> hostBuffer{};
    char* hostBufPtr = errBytes ? hostBuffer.data() : nullptr;
    ucnv_getInvalidChars(converter, hostBufPtr, &hostLen, &status);
    if (U_SUCCESS(status) && errBytes && hostLen > 0) {
        CopyOut(errBytes, hostBuffer.data(), static_cast<std::size_t>(hostLen), __func__);
    }
    if (hostLen != incomingLen) CopyOut(len, &hostLen, sizeof(hostLen), __func__);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

void APS5_VABI ucnv_getInvalidUChars_nid_postfix(const UConverter* converter, char16_t* errUChars, std::int8_t* len,
                                                 std::int32_t* err) {
    if (!err) return;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return;
    auto status = static_cast<UErrorCode>(incoming);
    if (!len) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return;
    }
    std::int8_t hostLen = 0;
    CopyIn(&hostLen, len, sizeof(hostLen), __func__);
    const std::int8_t incomingLen = hostLen;
    std::array<char16_t, 128> hostBuffer{};
    char16_t* hostBufPtr = errUChars ? hostBuffer.data() : nullptr;
    ucnv_getInvalidUChars(converter, hostBufPtr, &hostLen, &status);
    if (U_SUCCESS(status) && errUChars && hostLen > 0) {
        CopyOut(errUChars, hostBuffer.data(), static_cast<std::size_t>(hostLen) * sizeof(char16_t), __func__);
    }
    if (hostLen != incomingLen) CopyOut(len, &hostLen, sizeof(hostLen), __func__);
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
}

std::int8_t APS5_VABI ucnv_usesFallback_nid_postfix(const UConverter* cnv) {
    if (!cnv) GuestFault_nid_no_patch(__func__);
    return ucnv_usesFallback(cnv) ? 1 : 0;
}

std::int8_t APS5_VABI ucnv_isAmbiguous_nid_postfix(const UConverter* cnv) {
    if (!cnv) GuestFault_nid_no_patch(__func__);
    return ucnv_isAmbiguous(cnv) ? 1 : 0;
}

std::int8_t APS5_VABI ucnv_isFixedWidth_nid_postfix(UConverter* cnv, std::int32_t* status) {
    if (!status) return 0;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto hostStatus = static_cast<UErrorCode>(incoming);
    const UBool result = ucnv_isFixedWidth(cnv, &hostStatus);
    WriteStatusIfChanged(status, static_cast<std::int32_t>(hostStatus), incoming, __func__);
    return result ? 1 : 0;
}

std::int32_t APS5_VABI ucnv_fromUCountPending_nid_postfix(const UConverter* cnv, std::int32_t* status) {
    if (!status) return -1;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return -1;
    auto hostStatus = static_cast<UErrorCode>(incoming);
    const std::int32_t result = ucnv_fromUCountPending(cnv, &hostStatus);
    WriteStatusIfChanged(status, static_cast<std::int32_t>(hostStatus), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_toUCountPending_nid_postfix(const UConverter* cnv, std::int32_t* status) {
    if (!status) return -1;
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return -1;
    auto hostStatus = static_cast<UErrorCode>(incoming);
    const std::int32_t result = ucnv_toUCountPending(cnv, &hostStatus);
    WriteStatusIfChanged(status, static_cast<std::int32_t>(hostStatus), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_getNextUChar_nid_postfix(UConverter* converter, const char** source,
                                                     const char* sourceLimit, std::int32_t* err) {
    const RestoreErrno restore;
    if (!err) return 0xffff;
    const std::int32_t incoming = ReadStatus(err, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0xffff;
    auto status = static_cast<UErrorCode>(incoming);
    if (!converter || !source) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return 0xffff;
    }
    const char* guestSource = nullptr;
    CopyIn(&guestSource, source, sizeof(guestSource), __func__);
    if ((guestSource == nullptr) != (sourceLimit == nullptr) ||
        (guestSource && sourceLimit < guestSource)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return 0xffff;
    }
    const auto sourceCount = guestSource ? static_cast<std::size_t>(sourceLimit - guestSource) : std::size_t{0};
    if (sourceCount > 0x7fffffffu) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
        return 0xffff;
    }

    constexpr std::size_t kLookaheadBytes = 64;
    std::array<char, kLookaheadBytes> stackSource{};
    std::vector<char> hostSource;
    char dummySource = 0;
    const char* sourceCursor = &dummySource;
    const char* sourceEnd = &dummySource;

    if (sourceCount > 0 && sourceCount <= kLookaheadBytes) {
        CopyIn(stackSource.data(), guestSource, sourceCount, __func__);
        sourceCursor = stackSource.data();
        sourceEnd = sourceCursor + sourceCount;
    } else if (sourceCount > kLookaheadBytes) {
        const auto addr = reinterpret_cast<std::uintptr_t>(guestSource);
        const std::size_t pageRemaining = 4096 - addr % 4096;
        const std::size_t lookaheadLen = pageRemaining >= 8
                                             ? std::min<std::size_t>(kLookaheadBytes, pageRemaining)
                                             : kLookaheadBytes;
        CopyIn(stackSource.data(), guestSource, lookaheadLen, __func__);
        if (CanUseGetNextUCharLookahead(converter, stackSource.data(), lookaheadLen)) {
            sourceCursor = stackSource.data();
            sourceEnd = sourceCursor + lookaheadLen;
        } else {
            RequireReadable(guestSource, sourceCount, __func__);
            hostSource.resize(sourceCount);
            CopyIn(hostSource.data(), guestSource, sourceCount, __func__);
            sourceCursor = hostSource.data();
            sourceEnd = sourceCursor + sourceCount;
        }
    }

    const char* const sourceStart = sourceCursor;
    const UChar32 result = ucnv_getNextUChar(converter, &sourceCursor, sourceEnd, &status);
    const auto consumed = static_cast<std::size_t>(sourceCursor - sourceStart);
    if (consumed > 0) {
        const char* updatedSource = guestSource + consumed;
        CopyOut(source, &updatedSource, sizeof(updatedSource), __func__);
    }
    WriteStatusIfChanged(err, static_cast<std::int32_t>(status), incoming, __func__);
    return static_cast<std::int32_t>(result);
}

std::int32_t APS5_VABI ucnv_fromUChars_nid_postfix(UConverter* cnv, char* dest, std::int32_t destCapacity,
                                                   const char16_t* src, std::int32_t srcLength,
                                                   std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    if (!cnv || destCapacity < 0 || (destCapacity > 0 && !dest) || srcLength < -1 || (srcLength > 0 && !src)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return 0;
    }
    std::u16string hostSrcString;
    std::vector<char16_t> hostSrcUnits;
    const char16_t* hostSrcPtr = nullptr;
    std::int32_t hostSrcLen = srcLength;
    if (src) {
        if (srcLength < 0) {
            hostSrcString = CopyGuestU16String(src, __func__);
            hostSrcPtr = hostSrcString.c_str();
            hostSrcLen = -1;
        } else if (srcLength > 0) {
            const auto count = static_cast<std::size_t>(srcLength);
            if (count > std::numeric_limits<std::size_t>::max() / sizeof(char16_t)) GuestFault_nid_no_patch(__func__);
            RequireReadable(src, count * sizeof(char16_t), __func__);
            hostSrcUnits.resize(count);
            CopyIn(hostSrcUnits.data(), src, count * sizeof(char16_t), __func__);
            hostSrcPtr = hostSrcUnits.data();
        } else {
            hostSrcPtr = u"";
        }
    }
    std::vector<char> hostDest;
    if (dest && destCapacity > 0) {
        const auto cap = static_cast<std::size_t>(destCapacity);
        RequireWritable(dest, cap, __func__);
        hostDest.resize(cap);
    }
    const std::int32_t result = ucnv_fromUChars(cnv, destCapacity > 0 ? hostDest.data() : nullptr, destCapacity,
                                                hostSrcPtr, hostSrcLen, &status);
    const std::size_t toCopy = CopyCountForTerminatedResult(result, destCapacity, status);
    if (dest && toCopy > 0) CopyOut(dest, hostDest.data(), toCopy, __func__);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_convert_nid_postfix(const char* toConverterName, const char* fromConverterName,
                                                char* target, std::int32_t targetCapacity, const char* source,
                                                std::int32_t sourceLength, std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    if (targetCapacity < 0 || (targetCapacity > 0 && !target) || sourceLength < -1 || (sourceLength > 0 && !source)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return 0;
    }
    std::string toNameCopy;
    std::string fromNameCopy;
    const char* hostToName = nullptr;
    const char* hostFromName = nullptr;
    if (toConverterName) {
        if (!CopyGuestConverterName(toConverterName, toNameCopy, __func__)) {
            WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR), incoming, __func__);
            return 0;
        }
        hostToName = toNameCopy.c_str();
    }
    if (fromConverterName) {
        if (!CopyGuestConverterName(fromConverterName, fromNameCopy, __func__)) {
            WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR), incoming, __func__);
            return 0;
        }
        hostFromName = fromNameCopy.c_str();
    }
    std::string hostSrcString;
    std::vector<char> hostSrcBytes;
    const char* hostSrcPtr = nullptr;
    std::int32_t hostSrcLen = sourceLength;
    if (source) {
        if (sourceLength < 0) {
            hostSrcString = CopyGuestCString(source, __func__);
            hostSrcPtr = hostSrcString.c_str();
            hostSrcLen = -1;
        } else if (sourceLength > 0) {
            const auto count = static_cast<std::size_t>(sourceLength);
            RequireReadable(source, count, __func__);
            hostSrcBytes.resize(count);
            CopyIn(hostSrcBytes.data(), source, count, __func__);
            hostSrcPtr = hostSrcBytes.data();
        } else {
            hostSrcPtr = "";
        }
    }
    std::vector<char> hostTarget;
    if (target && targetCapacity > 0) {
        const auto cap = static_cast<std::size_t>(targetCapacity);
        RequireWritable(target, cap, __func__);
        hostTarget.resize(cap);
    }
    const std::int32_t result = ucnv_convert(hostToName, hostFromName,
                                             targetCapacity > 0 ? hostTarget.data() : nullptr, targetCapacity,
                                             hostSrcPtr, hostSrcLen, &status);
    const std::size_t toCopy = CopyCountForTerminatedResult(result, targetCapacity, status);
    if (target && toCopy > 0) CopyOut(target, hostTarget.data(), toCopy, __func__);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_fromAlgorithmic_nid_postfix(UConverter* cnv, std::int32_t algorithmicType, char* target,
                                                        std::int32_t targetCapacity, const char* source,
                                                        std::int32_t sourceLength, std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    if (!cnv || targetCapacity < 0 || (targetCapacity > 0 && !target) || sourceLength < -1 ||
        (sourceLength > 0 && !source)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return 0;
    }
    std::string hostSrcString;
    std::vector<char> hostSrcBytes;
    const char* hostSrcPtr = nullptr;
    std::int32_t hostSrcLen = sourceLength;
    if (source) {
        if (sourceLength < 0) {
            hostSrcString = CopyGuestCString(source, __func__);
            hostSrcPtr = hostSrcString.c_str();
            hostSrcLen = -1;
        } else if (sourceLength > 0) {
            const auto count = static_cast<std::size_t>(sourceLength);
            RequireReadable(source, count, __func__);
            hostSrcBytes.resize(count);
            CopyIn(hostSrcBytes.data(), source, count, __func__);
            hostSrcPtr = hostSrcBytes.data();
        } else {
            hostSrcPtr = "";
        }
    }
    std::vector<char> hostTarget;
    if (target && targetCapacity > 0) {
        const auto cap = static_cast<std::size_t>(targetCapacity);
        RequireWritable(target, cap, __func__);
        hostTarget.resize(cap);
    }
    const std::int32_t result = ucnv_fromAlgorithmic(cnv, static_cast<UConverterType>(algorithmicType),
                                                     targetCapacity > 0 ? hostTarget.data() : nullptr, targetCapacity,
                                                     hostSrcPtr, hostSrcLen, &status);
    const std::size_t toCopy = CopyCountForTerminatedResult(result, targetCapacity, status);
    if (target && toCopy > 0) CopyOut(target, hostTarget.data(), toCopy, __func__);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

std::int32_t APS5_VABI ucnv_toAlgorithmic_nid_postfix(std::int32_t algorithmicType, UConverter* cnv, char* target,
                                                      std::int32_t targetCapacity, const char* source,
                                                      std::int32_t sourceLength, std::int32_t* pErrorCode) {
    const RestoreErrno restore;
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    if (!cnv || targetCapacity < 0 || (targetCapacity > 0 && !target) || sourceLength < -1 ||
        (sourceLength > 0 && !source)) {
        status = U_ILLEGAL_ARGUMENT_ERROR;
        WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
        return 0;
    }
    std::string hostSrcString;
    std::vector<char> hostSrcBytes;
    const char* hostSrcPtr = nullptr;
    std::int32_t hostSrcLen = sourceLength;
    if (source) {
        if (sourceLength < 0) {
            hostSrcString = CopyGuestCString(source, __func__);
            hostSrcPtr = hostSrcString.c_str();
            hostSrcLen = -1;
        } else if (sourceLength > 0) {
            const auto count = static_cast<std::size_t>(sourceLength);
            RequireReadable(source, count, __func__);
            hostSrcBytes.resize(count);
            CopyIn(hostSrcBytes.data(), source, count, __func__);
            hostSrcPtr = hostSrcBytes.data();
        } else {
            hostSrcPtr = "";
        }
    }
    std::vector<char> hostTarget;
    if (target && targetCapacity > 0) {
        const auto cap = static_cast<std::size_t>(targetCapacity);
        RequireWritable(target, cap, __func__);
        hostTarget.resize(cap);
    }
    const std::int32_t result = ucnv_toAlgorithmic(static_cast<UConverterType>(algorithmicType), cnv,
                                                   targetCapacity > 0 ? hostTarget.data() : nullptr, targetCapacity,
                                                   hostSrcPtr, hostSrcLen, &status);
    const std::size_t toCopy = CopyCountForTerminatedResult(result, targetCapacity, status);
    if (target && toCopy > 0) CopyOut(target, hostTarget.data(), toCopy, __func__);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

std::uint16_t APS5_VABI ucnv_io_countKnownConverters_nid_postfix(std::int32_t* pErrorCode) {
    if (!pErrorCode) return 0;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return 0;
    auto status = static_cast<UErrorCode>(incoming);
    const std::uint16_t count = ucnv_io_countKnownConverters(&status);
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return count;
}

const char* APS5_VABI ucnv_io_getConverterName_nid_postfix(const char* alias, std::int8_t* containsOption,
                                                           std::int32_t* pErrorCode) {
    if (!pErrorCode) return nullptr;
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (U_FAILURE(static_cast<UErrorCode>(incoming))) return nullptr;
    std::string aliasCopy;
    const char* hostAlias = nullptr;
    if (alias) {
        aliasCopy = CopyGuestCString(alias, __func__);
        hostAlias = aliasCopy.c_str();
    }
    UBool hostContainsOption = false;
    if (containsOption) {
        std::int8_t initial = 0;
        CopyIn(&initial, containsOption, sizeof(initial), __func__);
        hostContainsOption = initial != 0;
    }
    auto status = static_cast<UErrorCode>(incoming);
    const char* result = ucnv_io_getConverterName(hostAlias, containsOption ? &hostContainsOption : nullptr, &status);
    if (containsOption) {
        const std::int8_t outValue = hostContainsOption ? 1 : 0;
        CopyOut(containsOption, &outValue, sizeof(outValue), __func__);
    }
    WriteStatusIfChanged(pErrorCode, static_cast<std::int32_t>(status), incoming, __func__);
    return result;
}

}
