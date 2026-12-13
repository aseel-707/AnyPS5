#include "prx/libSceIcu/CharNames.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "unicode/uchar.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <unistd.h>
#elif defined(__linux__)
#include "prx/libc/include/specifics/linux/HostMapping.hpp"
#include <unistd.h>
#elif !defined(__EMSCRIPTEN__)
#include <unistd.h>
#endif

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() noexcept { errno = saved; }
};

constexpr std::size_t MaxCharNameProbeBytes = 128;

std::size_t HostPageSize() {
    static const std::size_t pageSize = [] {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        return info.dwPageSize ? static_cast<std::size_t>(info.dwPageSize) : std::size_t{4096};
#elif !defined(__EMSCRIPTEN__)
        const long size = sysconf(_SC_PAGESIZE);
        return size > 0 ? static_cast<std::size_t>(size) : std::size_t{4096};
#else
        return std::size_t{4096};
#endif
    }();
    return pageSize;
}

bool ValidSpan(const void* pointer, std::size_t bytes) {
    if (bytes == 0) return true;
    if (!pointer) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return bytes - 1 <= std::numeric_limits<std::uintptr_t>::max() - address;
}

void CopyIn(void* destination, const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!ValidSpan(source, bytes)) GuestFault_nid_no_patch(caller);
    const ErrnoGuard saved;
    GuestArena::GuestArenaPrepareHostRead_nid_no_patch(source, bytes);
    if (!GuestReadable_nid_no_patch(source, bytes) || !GuestCopyIn_nid_no_patch(destination, source, bytes))
        GuestFault_nid_no_patch(caller);
}

void RequireWritable(void* destination, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!ValidSpan(destination, bytes)) GuestFault_nid_no_patch(caller);
    const ErrnoGuard saved;
    const GuestArena::HostWrite guard(destination, bytes);
    if (!guard.Open() || !GuestWritable_nid_no_patch(destination, bytes))
        GuestFault_nid_no_patch(caller);
}

void CopyOut(void* destination, const void* source, std::size_t bytes, const char* caller) {
    if (bytes == 0) return;
    if (!ValidSpan(destination, bytes)) GuestFault_nid_no_patch(caller);
    const ErrnoGuard saved;
    const GuestArena::HostWrite guard(destination, bytes);
    if (!guard.Open() || !GuestWritable_nid_no_patch(destination, bytes) ||
        !GuestCopyOut_nid_no_patch(destination, source, bytes))
        GuestFault_nid_no_patch(caller);
}

bool IsExecutableAddress(const void* address) {
    if (!address) return false;
    const ErrnoGuard saved;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info)) return false;
    if (info.State != MEM_COMMIT) return false;
    if ((info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    const DWORD protect = info.Protect & 0xffU;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ ||
        protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
#elif defined(__APPLE__)
    const mach_vm_address_t target = reinterpret_cast<mach_vm_address_t>(address);
    mach_vm_address_t region = target;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64,
            reinterpret_cast<vm_region_info_t>(&info), &count, &object) != KERN_SUCCESS)
        return false;
    if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
    return target >= region && (target - region) < size && (info.protection & VM_PROT_EXECUTE) != 0;
#elif defined(__linux__)
    const auto mapping = HostMapping::Find(
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(address)),
        "u_enumCharNames::IsExecutableAddress");
    return mapping && mapping->executable;
#else
    return true;
#endif
}

std::string ReadGuestName(const char* source, const char* caller) {
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    const std::size_t pageSize = HostPageSize();
    std::array<char, MaxCharNameProbeBytes> chunk{};
    std::string text;
    std::size_t offset = 0;
    while (text.size() < MaxCharNameProbeBytes) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base)
            GuestFault_nid_no_patch(caller);
        const auto current = base + offset;
        const std::size_t pageRemaining = pageSize - (current % pageSize);
        const std::size_t remaining = MaxCharNameProbeBytes - text.size();
        const std::size_t count = (std::min)(pageRemaining, remaining);
        CopyIn(chunk.data(), reinterpret_cast<const void*>(current), count, caller);
        const auto* end = static_cast<const char*>(std::memchr(chunk.data(), 0, count));
        text.append(chunk.data(), end ? static_cast<std::size_t>(end - chunk.data()) : count);
        if (end) return text;
        offset += count;
    }
    return text;
}

struct CharNamesEnumeration {
    Icu::EnumCharNamesFn fn;
    void* context;
};

UBool U_CALLCONV ForwardEnumCharNames(void* context, UChar32 code, UCharNameChoice nameChoice,
                                      const char* name, std::int32_t length) {
    const auto& enumeration = *static_cast<const CharNamesEnumeration*>(context);
    return enumeration.fn(enumeration.context, code, static_cast<std::int32_t>(nameChoice), name, length) != 0;
}

} // namespace

extern "C" {

std::int32_t APS5_VABI u_charName_nid_postfix(std::int32_t code, std::int32_t nameChoice, char* buffer,
                                              std::int32_t bufferLength, std::int32_t* pErrorCode) {
    if (!pErrorCode) return 0;
    std::int32_t incoming = 0;
    CopyIn(&incoming, pErrorCode, sizeof(incoming), __func__);
    auto status = static_cast<UErrorCode>(incoming);
    if (U_FAILURE(status)) return 0;
    if (nameChoice < 0 || nameChoice >= U_CHAR_NAME_CHOICE_COUNT || bufferLength < 0 || (bufferLength > 0 && !buffer)) {
        const auto err = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        CopyOut(pErrorCode, &err, sizeof(err), __func__);
        return 0;
    }

    const auto choice = static_cast<UCharNameChoice>(nameChoice);
    UErrorCode preflightStatus = U_ZERO_ERROR;
    const std::int32_t fullLength = u_charName(code, choice, nullptr, 0, &preflightStatus);
    if (U_FAILURE(preflightStatus) && preflightStatus != U_BUFFER_OVERFLOW_ERROR) {
        const auto err = static_cast<std::int32_t>(preflightStatus);
        if (err != incoming) CopyOut(pErrorCode, &err, sizeof(err), __func__);
        return 0;
    }

    if (bufferLength == 0) {
        const std::int32_t length = u_charName(code, choice, nullptr, 0, &status);
        const auto outgoing = static_cast<std::int32_t>(status);
        if (outgoing != incoming) CopyOut(pErrorCode, &outgoing, sizeof(outgoing), __func__);
        return length;
    }

    const std::size_t writeBytes = (std::min)(
        static_cast<std::size_t>(bufferLength),
        static_cast<std::size_t>(fullLength) + 1);
    RequireWritable(buffer, writeBytes, __func__);
    std::string hostBuffer(writeBytes, '\0');
    const std::int32_t length = u_charName(code, choice, hostBuffer.data(), static_cast<std::int32_t>(writeBytes), &status);
    CopyOut(buffer, hostBuffer.data(), writeBytes, __func__);
    const auto outgoing = static_cast<std::int32_t>(status);
    if (outgoing != incoming) CopyOut(pErrorCode, &outgoing, sizeof(outgoing), __func__);
    return length;
}

std::int32_t APS5_VABI u_charFromName_nid_postfix(std::int32_t nameChoice, const char* name, std::int32_t* pErrorCode) {
    constexpr std::int32_t ErrorCodePoint = 0xffff;
    if (!pErrorCode) return ErrorCodePoint;
    std::int32_t incoming = 0;
    CopyIn(&incoming, pErrorCode, sizeof(incoming), __func__);
    auto status = static_cast<UErrorCode>(incoming);
    if (U_FAILURE(status)) return ErrorCodePoint;
    if (nameChoice < 0 || nameChoice >= U_CHAR_NAME_CHOICE_COUNT || !name) {
        const auto err = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        CopyOut(pErrorCode, &err, sizeof(err), __func__);
        return ErrorCodePoint;
    }

    const std::string hostName = ReadGuestName(name, __func__);
    const std::int32_t result = u_charFromName(static_cast<UCharNameChoice>(nameChoice), hostName.c_str(), &status);
    const auto outgoing = static_cast<std::int32_t>(status);
    if (outgoing != incoming) CopyOut(pErrorCode, &outgoing, sizeof(outgoing), __func__);
    return result;
}

void APS5_VABI u_enumCharNames_nid_postfix(std::int32_t start, std::int32_t limit, Icu::EnumCharNamesFn fn,
                                           void* context, std::int32_t nameChoice, std::int32_t* pErrorCode) {
    if (!pErrorCode) return;
    std::int32_t incoming = 0;
    CopyIn(&incoming, pErrorCode, sizeof(incoming), __func__);
    auto status = static_cast<UErrorCode>(incoming);
    if (U_FAILURE(status)) return;
    if (nameChoice < 0 || nameChoice >= U_CHAR_NAME_CHOICE_COUNT || !fn) {
        const auto err = static_cast<std::int32_t>(U_ILLEGAL_ARGUMENT_ERROR);
        CopyOut(pErrorCode, &err, sizeof(err), __func__);
        return;
    }
    if (!IsExecutableAddress(reinterpret_cast<const void*>(fn)))
        GuestFault_nid_no_patch(__func__);

    CharNamesEnumeration enumeration{fn, context};
    u_enumCharNames(start, limit, ForwardEnumCharNames, &enumeration, static_cast<UCharNameChoice>(nameChoice), &status);
    const auto outgoing = static_cast<std::int32_t>(status);
    if (outgoing != incoming) CopyOut(pErrorCode, &outgoing, sizeof(outgoing), __func__);
}

}
