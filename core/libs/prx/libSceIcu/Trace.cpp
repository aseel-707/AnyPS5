// © 2016 and later: Unicode, Inc. and others.
// License & terms of use: http://www.unicode.org/copyright.html
/*
*******************************************************************************
*
*   Copyright (C) 2003-2014, International Business Machines
*   Corporation and others.  All Rights Reserved.
*
*******************************************************************************
*/
// https://github.com/unicode-org/icu/blob/049e0d6a420629ac7db77256987d083a563287b5/icu4c/source/common/utrace.cpp

#include "prx/libSceIcu/Trace.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utrace.h"
#include "utracimp.h"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#define APS5_TRACE_VA_ARG(list, type) __builtin_va_arg(list, type)
#define APS5_TRACE_VA_START(list, last) __builtin_sysv_va_start(list, last)
#define APS5_TRACE_VA_END(list) __builtin_sysv_va_end(list)
#else
#define APS5_TRACE_VA_ARG(list, type) va_arg(list, type)
#define APS5_TRACE_VA_START(list, last) va_start(list, last)
#define APS5_TRACE_VA_END(list) va_end(list)
#endif

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

constexpr std::size_t MaxFormatBytes = 0x10000;
constexpr const char* ExitFmt = "Returns.";
constexpr const char* ExitFmtValue = "Returns %d.";
constexpr const char* ExitFmtStatus = "Returns.  Status = %d.";
constexpr const char* ExitFmtValueStatus = "Returns %d.  Status = %d.";
constexpr const char* ExitFmtPtrStatus = "Returns %d.  Status = %p.";

std::mutex g_traceMutex;
Icu::TraceEntry g_entryFunc = nullptr;
Icu::TraceExit g_exitFunc = nullptr;
Icu::TraceData g_dataFunc = nullptr;
const void* g_traceContext = nullptr;

template <typename T>
void CopyOutRequired(T* destination, const T& value, const char* caller) {
    if (!destination) GuestFault_nid_no_patch(caller);
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(T))) GuestFault_nid_no_patch(caller);
}

template <typename T>
T CopyInValue(const void* source, const char* caller) {
    T value{};
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(&value, source, sizeof(T))) GuestFault_nid_no_patch(caller);
    return value;
}

std::string CopyInCString(const char* source, const char* caller) {
    if (!source) GuestFault_nid_no_patch(caller);
    std::string text;
    const ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(source, MaxFormatBytes, text) != 0) GuestFault_nid_no_patch(caller);
    return text;
}

void OutputChar(char c, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity, std::int32_t indent) {
    if (outIx == 0 ||
        (c != '\n' && c != 0 && outIx < capacity && outBuf[static_cast<std::size_t>(outIx - 1)] == '\n') ||
        (c == '\n' && outIx >= capacity)) {
        for (std::int32_t i = 0; i < indent; ++i) {
            if (outIx < capacity) outBuf[static_cast<std::size_t>(outIx)] = ' ';
            ++outIx;
        }
    }
    if (outIx < capacity) outBuf[static_cast<std::size_t>(outIx)] = c;
    if (c != 0) ++outIx;
}

void OutputHexBytes(std::int64_t val, std::int32_t charsToOutput, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity) {
    static constexpr char HexChars[] = "0123456789abcdef";
    for (std::int32_t shiftCount = (charsToOutput - 1) * 4; shiftCount >= 0; shiftCount -= 4) {
        const char c = HexChars[(val >> shiftCount) & 0xf];
        OutputChar(c, outBuf, outIx, capacity, 0);
    }
}

void OutputPtrBytes(const void* val, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity) {
    unsigned char bytes[sizeof(void*)];
    std::memcpy(bytes, &val, sizeof(bytes));
#if U_IS_BIG_ENDIAN
    for (std::size_t i = 0; i < sizeof(void*); ++i) {
        OutputHexBytes(static_cast<signed char>(bytes[i]), 2, outBuf, outIx, capacity);
    }
#else
    for (std::size_t i = sizeof(void*); i > 0; --i) {
        OutputHexBytes(static_cast<signed char>(bytes[i - 1]), 2, outBuf, outIx, capacity);
    }
#endif
}

void OutputLiteralString(const char* s, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity, std::int32_t indent) {
    std::size_t i = 0;
    char c = 0;
    do {
        c = s[i++];
        OutputChar(c, outBuf, outIx, capacity, indent);
    } while (c != 0);
}

void OutputGuestString(const char* s, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity, std::int32_t indent, const char* caller) {
    if (!s) {
        OutputLiteralString("*NULL*", outBuf, outIx, capacity, indent);
        return;
    }
    const std::string copied = CopyInCString(s, caller);
    OutputLiteralString(copied.c_str(), outBuf, outIx, capacity, indent);
}

void OutputGuestUString(const char16_t* s, std::int32_t len, std::vector<char>& outBuf, std::int32_t& outIx, std::int32_t capacity, std::int32_t indent, const char* caller) {
    if (!s) {
        OutputLiteralString("*NULL*", outBuf, outIx, capacity, indent);
        return;
    }
    for (std::int32_t i = 0; i < len || len == -1; ++i) {
        const char16_t c = CopyInValue<char16_t>(s + i, caller);
        OutputHexBytes(c, 4, outBuf, outIx, capacity);
        OutputChar(' ', outBuf, outIx, capacity, indent);
        if (len == -1 && c == 0) break;
    }
}

std::int32_t FormatGuest(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, Icu::TraceVaList args, const char* caller) {
    const std::string formatStr = CopyInCString(fmt, caller);
    const std::int32_t safeCapacity = capacity > 0 ? capacity : 0;
    if (safeCapacity > 0 && !outBuf) GuestFault_nid_no_patch(caller);
    std::vector<char> hostBuf(static_cast<std::size_t>(safeCapacity), 0);
    std::int32_t outIx = 0;
    std::size_t fmtIx = 0;

    for (;;) {
        char fmtC = fmtIx <= formatStr.size() ? formatStr[fmtIx++] : '\0';
        if (fmtC != '%') {
            OutputChar(fmtC, hostBuf, outIx, safeCapacity, indent);
            if (fmtC == 0) break;
            continue;
        }
        fmtC = fmtIx <= formatStr.size() ? formatStr[fmtIx++] : '\0';
        switch (fmtC) {
        case 'c': {
            const char c = static_cast<char>(APS5_TRACE_VA_ARG(args, std::int32_t));
            OutputChar(c, hostBuf, outIx, safeCapacity, indent);
            break;
        }
        case 's': {
            const char* ptrArg = APS5_TRACE_VA_ARG(args, const char*);
            OutputGuestString(ptrArg, hostBuf, outIx, safeCapacity, indent, caller);
            break;
        }
        case 'S': {
            const auto* ptrArg = APS5_TRACE_VA_ARG(args, const char16_t*);
            const std::int32_t intArg = APS5_TRACE_VA_ARG(args, std::int32_t);
            OutputGuestUString(ptrArg, intArg, hostBuf, outIx, safeCapacity, indent, caller);
            break;
        }
        case 'b': {
            const std::int32_t intArg = APS5_TRACE_VA_ARG(args, int);
            OutputHexBytes(intArg, 2, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'h': {
            const std::int32_t intArg = APS5_TRACE_VA_ARG(args, int);
            OutputHexBytes(intArg, 4, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'd': {
            const std::int32_t intArg = APS5_TRACE_VA_ARG(args, int);
            OutputHexBytes(intArg, 8, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'l': {
            const std::int64_t longArg = APS5_TRACE_VA_ARG(args, std::int64_t);
            OutputHexBytes(longArg, 16, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'p': {
            const void* ptrArg = APS5_TRACE_VA_ARG(args, const void*);
            OutputPtrBytes(ptrArg, hostBuf, outIx, safeCapacity);
            break;
        }
        case 0: {
            OutputChar('%', hostBuf, outIx, safeCapacity, indent);
            --fmtIx;
            break;
        }
        case 'v': {
            char vectorType = fmtIx <= formatStr.size() ? formatStr[fmtIx] : '\0';
            if (vectorType != 0) ++fmtIx;
            const void* basePtr = APS5_TRACE_VA_ARG(args, const void*);
            const std::int32_t vectorLen = APS5_TRACE_VA_ARG(args, std::int32_t);
            if (!basePtr) {
                OutputLiteralString("*NULL* ", hostBuf, outIx, safeCapacity, indent);
            } else {
                const auto* bytePtr = static_cast<const std::uint8_t*>(basePtr);
                std::int64_t longArg = 0;
                for (std::int32_t i = 0; i < vectorLen || vectorLen == -1; ++i) {
                    std::int32_t charsToOutput = 0;
                    switch (vectorType) {
                    case 'b':
                        charsToOutput = 2;
                        longArg = CopyInValue<signed char>(bytePtr + i, caller);
                        break;
                    case 'h':
                        charsToOutput = 4;
                        longArg = CopyInValue<std::int16_t>(bytePtr + static_cast<std::size_t>(i) * sizeof(std::int16_t), caller);
                        break;
                    case 'd':
                        charsToOutput = 8;
                        longArg = CopyInValue<std::int32_t>(bytePtr + static_cast<std::size_t>(i) * sizeof(std::int32_t), caller);
                        break;
                    case 'l':
                        charsToOutput = 16;
                        longArg = CopyInValue<std::int64_t>(bytePtr + static_cast<std::size_t>(i) * sizeof(std::int64_t), caller);
                        break;
                    case 'p': {
                        const void* elem = CopyInValue<const void*>(bytePtr + static_cast<std::size_t>(i) * sizeof(void*), caller);
                        OutputPtrBytes(elem, hostBuf, outIx, safeCapacity);
                        longArg = elem == nullptr ? 0 : 1;
                        break;
                    }
                    case 'c': {
                        const char ch = CopyInValue<char>(bytePtr + i, caller);
                        OutputChar(ch, hostBuf, outIx, safeCapacity, indent);
                        longArg = ch;
                        break;
                    }
                    case 's': {
                        const char* elem = CopyInValue<const char*>(bytePtr + static_cast<std::size_t>(i) * sizeof(const char*), caller);
                        OutputGuestString(elem, hostBuf, outIx, safeCapacity, indent, caller);
                        OutputChar('\n', hostBuf, outIx, safeCapacity, indent);
                        longArg = elem == nullptr ? 0 : 1;
                        break;
                    }
                    case 'S': {
                        const char16_t* elem = CopyInValue<const char16_t*>(bytePtr + static_cast<std::size_t>(i) * sizeof(const char16_t*), caller);
                        OutputGuestUString(elem, -1, hostBuf, outIx, safeCapacity, indent, caller);
                        OutputChar('\n', hostBuf, outIx, safeCapacity, indent);
                        longArg = elem == nullptr ? 0 : 1;
                        break;
                    }
                    default:
                        break;
                    }
                    if (charsToOutput > 0) {
                        OutputHexBytes(longArg, charsToOutput, hostBuf, outIx, safeCapacity);
                        OutputChar(' ', hostBuf, outIx, safeCapacity, indent);
                    }
                    if (vectorLen == -1 && longArg == 0) break;
                }
            }
            OutputChar('[', hostBuf, outIx, safeCapacity, indent);
            OutputHexBytes(vectorLen, 8, hostBuf, outIx, safeCapacity);
            OutputChar(']', hostBuf, outIx, safeCapacity, indent);
            break;
        }
        default:
            OutputChar(fmtC, hostBuf, outIx, safeCapacity, indent);
            break;
        }
    }
    OutputChar(0, hostBuf, outIx, safeCapacity, indent);
    if (safeCapacity > 0) {
        const std::size_t toCopy = static_cast<std::size_t>(std::min<std::int32_t>(outIx + 1, safeCapacity));
        const ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(outBuf, hostBuf.data(), toCopy)) GuestFault_nid_no_patch(caller);
    }
    return outIx + 1;
}

} // namespace

extern "C" {

void APS5_VABI utrace_setLevel_nid_postfix(std::int32_t traceLevel) {
    utrace_setLevel(traceLevel);
}

std::int32_t APS5_VABI utrace_getLevel_nid_postfix() {
    return utrace_getLevel();
}

void APS5_VABI utrace_setFunctions_nid_postfix(const void* context, Icu::TraceEntry e, Icu::TraceExit x, Icu::TraceData d) {
    const std::lock_guard lock(g_traceMutex);
    g_traceContext = context;
    g_entryFunc = e;
    g_exitFunc = x;
    g_dataFunc = d;
}

void APS5_VABI utrace_getFunctions_nid_postfix(const void** context, Icu::TraceEntry* e, Icu::TraceExit* x, Icu::TraceData* d) {
    const void* savedContext = nullptr;
    Icu::TraceEntry savedEntry = nullptr;
    Icu::TraceExit savedExit = nullptr;
    Icu::TraceData savedData = nullptr;
    {
        const std::lock_guard lock(g_traceMutex);
        savedContext = g_traceContext;
        savedEntry = g_entryFunc;
        savedExit = g_exitFunc;
        savedData = g_dataFunc;
    }
    CopyOutRequired(e, savedEntry, __func__);
    CopyOutRequired(x, savedExit, __func__);
    CopyOutRequired(d, savedData, __func__);
    CopyOutRequired(context, savedContext, __func__);
}

void APS5_VABI utrace_entry_nid_postfix(std::int32_t fnNumber) {
    Icu::TraceEntry fn = nullptr;
    const void* ctx = nullptr;
    {
        const std::lock_guard lock(g_traceMutex);
        fn = g_entryFunc;
        ctx = g_traceContext;
    }
    if (fn) fn(ctx, fnNumber);
}

void APS5_VABI utrace_exit_nid_postfix(std::int32_t fnNumber, std::int32_t returnType, ...) {
    Icu::TraceExit fn = nullptr;
    const void* ctx = nullptr;
    {
        const std::lock_guard lock(g_traceMutex);
        fn = g_exitFunc;
        ctx = g_traceContext;
    }
    if (!fn) return;
    const char* fmt = nullptr;
    switch (returnType) {
    case 0:
        fmt = ExitFmt;
        break;
    case UTRACE_EXITV_I32:
        fmt = ExitFmtValue;
        break;
    case UTRACE_EXITV_STATUS:
        fmt = ExitFmtStatus;
        break;
    case UTRACE_EXITV_I32 | UTRACE_EXITV_STATUS:
        fmt = ExitFmtValueStatus;
        break;
    case UTRACE_EXITV_PTR | UTRACE_EXITV_STATUS:
        fmt = ExitFmtPtrStatus;
        break;
    default:
        GuestFault_nid_no_patch(__func__);
    }
    Icu::TraceVaList args;
    APS5_TRACE_VA_START(args, returnType);
    fn(ctx, fnNumber, fmt, args);
    APS5_TRACE_VA_END(args);
}

void APS5_VABI utrace_data_nid_postfix(std::int32_t fnNumber, std::int32_t level, const char* fmt, ...) {
    Icu::TraceData fn = nullptr;
    const void* ctx = nullptr;
    {
        const std::lock_guard lock(g_traceMutex);
        fn = g_dataFunc;
        ctx = g_traceContext;
    }
    if (!fn) return;
    Icu::TraceVaList args;
    APS5_TRACE_VA_START(args, fmt);
    fn(ctx, fnNumber, level, fmt, args);
    APS5_TRACE_VA_END(args);
}

std::int32_t APS5_VABI utrace_vformat_nid_postfix(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, Icu::TraceVaList args) {
    return FormatGuest(outBuf, capacity, indent, fmt, args, __func__);
}

std::int32_t APS5_VABI utrace_format_nid_postfix(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, ...) {
    Icu::TraceVaList args;
    APS5_TRACE_VA_START(args, fmt);
    const std::int32_t ret = FormatGuest(outBuf, capacity, indent, fmt, args, __func__);
    APS5_TRACE_VA_END(args);
    return ret;
}

const char* APS5_VABI utrace_functionName_nid_postfix(std::int32_t fnNumber) {
    return utrace_functionName(fnNumber);
}

}
