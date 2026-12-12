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

#ifdef _WIN32
#define APS5_TRACE_VA_START(list, last) __builtin_sysv_va_start(list, last)
#define APS5_TRACE_VA_END(list) __builtin_sysv_va_end(list)
#else
#define APS5_TRACE_VA_START(list, last) va_start(list, last)
#define APS5_TRACE_VA_END(list) va_end(list)
#endif

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct SysVVaList {
    std::uint32_t gp_offset;
    std::uint32_t fp_offset;
    void* overflow_arg_area;
    void* reg_save_area;
};
static_assert(sizeof(SysVVaList) == 24);

constexpr std::size_t MaxFormatBytes = 0x10000;
constexpr std::size_t MaxTraceOutputBytes = 0x100000;
constexpr std::size_t MaxTraceElements = 0x10000;
constexpr std::size_t MaxOutIx = static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()) - 1;
constexpr const char* ExitFmt = "Returns.";
constexpr const char* ExitFmtValue = "Returns %d.";
constexpr const char* ExitFmtStatus = "Returns.  Status = %d.";
constexpr const char* ExitFmtValueStatus = "Returns %d.  Status = %d.";
constexpr const char* ExitFmtPtrStatus = "Returns %p.  Status = %d.";

std::mutex g_traceMutex;
Icu::TraceEntry g_entryFunc = nullptr;
Icu::TraceExit g_exitFunc = nullptr;
Icu::TraceData g_dataFunc = nullptr;
const void* g_traceContext = nullptr;

std::size_t AddSaturating(std::size_t value, std::size_t delta) {
    if (value >= MaxOutIx || delta >= MaxOutIx - value) return MaxOutIx;
    return value + delta;
}

class GuestVaArgs {
    void* guestPtr = nullptr;
    SysVVaList state{};
    bool loaded = false;
    const char* caller = nullptr;

    void EnsureLoaded() {
        if (loaded) return;
        if (!guestPtr) GuestFault_nid_no_patch(caller);
        const ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&state, guestPtr, sizeof(state))) GuestFault_nid_no_patch(caller);
        loaded = true;
    }

public:
    GuestVaArgs(void* ptr, const char* callerName) : guestPtr(ptr), caller(callerName) {}

    template <typename T>
    T Next() {
        static_assert(sizeof(T) <= 8);
        EnsureLoaded();
        const void* slot = nullptr;
        if (state.gp_offset <= 40) {
            if (!state.reg_save_area) GuestFault_nid_no_patch(caller);
            slot = static_cast<const char*>(state.reg_save_area) + state.gp_offset;
            state.gp_offset += 8;
        } else {
            if (!state.overflow_arg_area) GuestFault_nid_no_patch(caller);
            slot = state.overflow_arg_area;
            state.overflow_arg_area = static_cast<char*>(state.overflow_arg_area) + 8;
        }
        T value{};
        const ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&value, slot, sizeof(value))) GuestFault_nid_no_patch(caller);
        return value;
    }

    void Commit() {
        if (!loaded || !guestPtr) return;
        const ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(guestPtr, &state, sizeof(state))) GuestFault_nid_no_patch(caller);
    }
};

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

void OutputChar(char c, std::string& outBuf, std::size_t& outIx, std::size_t capacity, std::int32_t indent) {
    const std::size_t storeCap = std::min(capacity, MaxTraceOutputBytes);
    const std::size_t safeIndent = indent > 0 ? static_cast<std::size_t>(indent) : 0u;
    if (outIx == 0 ||
        (c != '\n' && c != 0 && outIx < capacity && !outBuf.empty() && outBuf.back() == '\n') ||
        (c == '\n' && outIx >= capacity)) {
        if (safeIndent > 0) {
            if (outIx < storeCap) {
                const std::size_t spaces = std::min(storeCap - outIx, safeIndent);
                outBuf.append(spaces, ' ');
            }
            outIx = AddSaturating(outIx, safeIndent);
        }
    }
    if (c != 0) {
        if (outIx < storeCap) outBuf.push_back(c);
        outIx = AddSaturating(outIx, 1);
    }
}

void OutputHexBytes(std::int64_t val, std::int32_t charsToOutput, std::string& outBuf, std::size_t& outIx, std::size_t capacity) {
    static constexpr char HexChars[] = "0123456789abcdef";
    for (std::int32_t shiftCount = (charsToOutput - 1) * 4; shiftCount >= 0; shiftCount -= 4) {
        const char c = HexChars[(val >> shiftCount) & 0xf];
        OutputChar(c, outBuf, outIx, capacity, 0);
    }
}

void OutputPtrBytes(const void* val, std::string& outBuf, std::size_t& outIx, std::size_t capacity) {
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

void OutputLiteralString(const char* s, std::string& outBuf, std::size_t& outIx, std::size_t capacity, std::int32_t indent) {
    std::size_t i = 0;
    char c = 0;
    do {
        c = s[i++];
        OutputChar(c, outBuf, outIx, capacity, indent);
    } while (c != 0);
}

void OutputGuestString(const char* s, std::string& outBuf, std::size_t& outIx, std::size_t capacity, std::int32_t indent, const char* caller) {
    if (!s) {
        OutputLiteralString("*NULL*", outBuf, outIx, capacity, indent);
        return;
    }
    const std::string copied = CopyInCString(s, caller);
    OutputLiteralString(copied.c_str(), outBuf, outIx, capacity, indent);
}

void OutputGuestUString(const char16_t* s, std::int32_t len, std::string& outBuf, std::size_t& outIx, std::size_t capacity, std::int32_t indent, const char* caller) {
    if (!s) {
        OutputLiteralString("*NULL*", outBuf, outIx, capacity, indent);
        return;
    }
    if (len > 0) {
        const ErrnoGuard guard;
        if (!GuestReadable_nid_no_patch(s, static_cast<std::size_t>(len) * sizeof(char16_t))) {
            GuestFault_nid_no_patch(caller);
        }
    }
    const std::size_t limit = len == -1 ? MaxTraceElements : (len > 0 ? std::min<std::size_t>(static_cast<std::size_t>(len), MaxTraceElements) : 0u);
    for (std::size_t i = 0; i < limit; ++i) {
        const char16_t c = CopyInValue<char16_t>(s + i, caller);
        OutputHexBytes(c, 4, outBuf, outIx, capacity);
        OutputChar(' ', outBuf, outIx, capacity, indent);
        if (len == -1 && c == 0) break;
    }
}

std::size_t VectorElementSize(char vectorType) {
    switch (vectorType) {
    case 'b':
    case 'c':
        return 1;
    case 'h':
        return sizeof(std::int16_t);
    case 'd':
        return sizeof(std::int32_t);
    case 'l':
        return sizeof(std::int64_t);
    case 'p':
    case 's':
    case 'S':
        return sizeof(void*);
    default:
        return 0;
    }
}

std::int32_t FormatGuest(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, Icu::TraceVaList args, const char* caller) {
    const std::string formatStr = CopyInCString(fmt, caller);
    const std::size_t safeCapacity = capacity > 0 ? static_cast<std::size_t>(capacity) : 0u;
    if (safeCapacity > 0) {
        if (!outBuf) GuestFault_nid_no_patch(caller);
        const ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(outBuf, 1)) GuestFault_nid_no_patch(caller);
    }
    GuestVaArgs vaArgs(static_cast<void*>(args), caller);
    std::string hostBuf;
    std::size_t outIx = 0;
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
            const char c = static_cast<char>(vaArgs.Next<std::int32_t>());
            OutputChar(c, hostBuf, outIx, safeCapacity, indent);
            break;
        }
        case 's': {
            const char* ptrArg = vaArgs.Next<const char*>();
            OutputGuestString(ptrArg, hostBuf, outIx, safeCapacity, indent, caller);
            break;
        }
        case 'S': {
            const auto* ptrArg = vaArgs.Next<const char16_t*>();
            const std::int32_t intArg = vaArgs.Next<std::int32_t>();
            OutputGuestUString(ptrArg, intArg, hostBuf, outIx, safeCapacity, indent, caller);
            break;
        }
        case 'b': {
            const std::int32_t intArg = vaArgs.Next<int>();
            OutputHexBytes(intArg, 2, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'h': {
            const std::int32_t intArg = vaArgs.Next<int>();
            OutputHexBytes(intArg, 4, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'd': {
            const std::int32_t intArg = vaArgs.Next<int>();
            OutputHexBytes(intArg, 8, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'l': {
            const std::int64_t longArg = vaArgs.Next<std::int64_t>();
            OutputHexBytes(longArg, 16, hostBuf, outIx, safeCapacity);
            break;
        }
        case 'p': {
            const void* ptrArg = vaArgs.Next<const void*>();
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
            const void* basePtr = vaArgs.Next<const void*>();
            const std::int32_t vectorLen = vaArgs.Next<std::int32_t>();
            if (!basePtr) {
                OutputLiteralString("*NULL* ", hostBuf, outIx, safeCapacity, indent);
            } else {
                const std::size_t elemSize = VectorElementSize(vectorType);
                if (elemSize > 0 && vectorLen > 0) {
                    const ErrnoGuard guard;
                    if (!GuestReadable_nid_no_patch(basePtr, static_cast<std::size_t>(vectorLen) * elemSize)) {
                        GuestFault_nid_no_patch(caller);
                    }
                }
                const auto* bytePtr = static_cast<const std::uint8_t*>(basePtr);
                std::int64_t longArg = 0;
                const std::size_t limit = elemSize == 0
                                              ? 0u
                                              : (vectorLen == -1
                                                     ? MaxTraceElements
                                                     : (vectorLen > 0 ? std::min<std::size_t>(static_cast<std::size_t>(vectorLen), MaxTraceElements) : 0u));
                for (std::size_t i = 0; i < limit; ++i) {
                    std::int32_t charsToOutput = 0;
                    switch (vectorType) {
                    case 'b':
                        charsToOutput = 2;
                        longArg = CopyInValue<signed char>(bytePtr + i, caller);
                        break;
                    case 'h':
                        charsToOutput = 4;
                        longArg = CopyInValue<std::int16_t>(bytePtr + i * sizeof(std::int16_t), caller);
                        break;
                    case 'd':
                        charsToOutput = 8;
                        longArg = CopyInValue<std::int32_t>(bytePtr + i * sizeof(std::int32_t), caller);
                        break;
                    case 'l':
                        charsToOutput = 16;
                        longArg = CopyInValue<std::int64_t>(bytePtr + i * sizeof(std::int64_t), caller);
                        break;
                    case 'p': {
                        const void* elem = CopyInValue<const void*>(bytePtr + i * sizeof(void*), caller);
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
                        const char* elem = CopyInValue<const char*>(bytePtr + i * sizeof(const char*), caller);
                        OutputGuestString(elem, hostBuf, outIx, safeCapacity, indent, caller);
                        OutputChar('\n', hostBuf, outIx, safeCapacity, indent);
                        longArg = elem == nullptr ? 0 : 1;
                        break;
                    }
                    case 'S': {
                        const char16_t* elem = CopyInValue<const char16_t*>(bytePtr + i * sizeof(const char16_t*), caller);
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
    if (safeCapacity > 0 && hostBuf.size() < std::min(safeCapacity, MaxTraceOutputBytes)) {
        hostBuf.push_back('\0');
    }
    vaArgs.Commit();
    if (safeCapacity > 0 && !hostBuf.empty()) {
        const ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(outBuf, hostBuf.data(), hostBuf.size())) GuestFault_nid_no_patch(caller);
    }
    return static_cast<std::int32_t>(outIx + 1);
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
