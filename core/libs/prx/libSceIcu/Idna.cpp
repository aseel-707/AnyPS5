#include "unicode/uidna.h"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

std::mutex g_idnaMutex;
std::unordered_set<const UIDNA*> g_openIdna;

void RegisterIdna(const UIDNA* handle) {
    if (!handle) return;
    const std::lock_guard lock(g_idnaMutex);
    g_openIdna.insert(handle);
}

bool IsRegisteredIdna(const UIDNA* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_idnaMutex);
    return g_openIdna.contains(handle);
}

bool UnregisterIdna(const UIDNA* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_idnaMutex);
    return g_openIdna.erase(handle) > 0;
}

std::int32_t ReadStatus(const std::int32_t* status, const char* caller) {
    if (!status) GuestFault_nid_no_patch(caller);
    std::int32_t value = 0;
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(&value, status, sizeof(value))) GuestFault_nid_no_patch(caller);
    return value;
}

void WriteStatus(std::int32_t* status, std::int32_t incoming, std::int32_t outgoing, const char* caller) {
    if (outgoing == incoming) return;
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(status, &outgoing, sizeof(outgoing))) GuestFault_nid_no_patch(caller);
}

constexpr std::size_t MaxGuestU16Units = 0x100000;
constexpr std::int32_t InitialDestCapacity = 4096;

std::u16string ReadGuestU16(const char16_t* source, std::int32_t length, const char* caller) {
    if (!source) return {};
    std::u16string text;
    if (length >= 0) {
        if (length > 0) {
            const auto count = static_cast<std::size_t>(length);
            const std::size_t bytes = count * sizeof(char16_t);
            {
                const ErrnoGuard guard;
                if (!GuestReadable_nid_no_patch(source, bytes)) GuestFault_nid_no_patch(caller);
            }
            if (count > MaxGuestU16Units) GuestFault_nid_no_patch(caller);
            text.resize(count);
            const ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(text.data(), source, bytes)) {
                GuestFault_nid_no_patch(caller);
            }
        }
        return text;
    }
    while (text.size() <= MaxGuestU16Units) {
        char16_t ch = 0;
        {
            const ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(&ch, source + text.size(), sizeof(ch))) GuestFault_nid_no_patch(caller);
        }
        if (ch == 0) return text;
        if (text.size() == MaxGuestU16Units) break;
        text.push_back(ch);
    }
    GuestFault_nid_no_patch(caller);
}

template <typename TFn>
std::int32_t ConvertName(const UIDNA* idna, const char16_t* name, std::int32_t length, char16_t* dest,
                         std::int32_t capacity, UIDNAInfo* pInfo, std::int32_t* pErrorCode, TFn&& fn,
                         const char* caller) {
    const std::int32_t incoming = ReadStatus(pErrorCode, caller);
    if (incoming > 0) return 0;
    if (!pInfo) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    std::int16_t infoSize = 0;
    {
        const ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&infoSize, pInfo, sizeof(infoSize))) GuestFault_nid_no_patch(caller);
    }
    if (infoSize < static_cast<std::int16_t>(sizeof(UIDNAInfo))) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if ((name == nullptr) ? length != 0 : length < -1) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if ((dest == nullptr) ? capacity != 0 : capacity < 0) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if (dest == name && name != nullptr) {
        WriteStatus(pErrorCode, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if (!IsRegisteredIdna(idna)) GuestFault_nid_no_patch(caller);

    UIDNAInfo hostInfo = UIDNA_INFO_INITIALIZER;
    {
        const ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&hostInfo, pInfo, sizeof(hostInfo))) GuestFault_nid_no_patch(caller);
    }
    hostInfo.size = static_cast<std::int16_t>(sizeof(UIDNAInfo));
    if (dest && capacity > 0) {
        const ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(dest, sizeof(char16_t))) GuestFault_nid_no_patch(caller);
    }
    const std::u16string hostName = ReadGuestU16(name, length, caller);
    std::int32_t hostCap = capacity > 0 ? std::min<std::int32_t>(capacity, InitialDestCapacity) : 0;
    std::vector<char16_t> hostDest(static_cast<std::size_t>(hostCap), 0);
    UIDNAInfo callInfo = hostInfo;
    auto local = static_cast<UErrorCode>(incoming);
    std::int32_t outLen = fn(idna, name ? hostName.c_str() : nullptr,
                             name ? static_cast<std::int32_t>(hostName.size()) : 0,
                             hostCap > 0 ? hostDest.data() : nullptr, hostCap, &callInfo, &local);
    if (hostCap < capacity && (local == U_BUFFER_OVERFLOW_ERROR || local == U_STRING_NOT_TERMINATED_WARNING) && outLen >= 0) {
        const std::int32_t retryCap = (outLen < capacity) ? outLen + 1 : capacity;
        {
            const ErrnoGuard guard;
            if (!GuestWritable_nid_no_patch(dest, static_cast<std::size_t>(retryCap) * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
        hostCap = retryCap;
        hostDest.assign(static_cast<std::size_t>(hostCap), 0);
        callInfo = hostInfo;
        local = static_cast<UErrorCode>(incoming);
        outLen = fn(idna, name ? hostName.c_str() : nullptr,
                    name ? static_cast<std::int32_t>(hostName.size()) : 0,
                    hostDest.data(), hostCap, &callInfo, &local);
    }
    callInfo.size = infoSize;
    {
        const ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(pInfo, &callInfo, sizeof(callInfo))) GuestFault_nid_no_patch(caller);
    }
    if (dest && capacity > 0 && (local <= 0 || local == U_BUFFER_OVERFLOW_ERROR) && outLen >= 0) {
        const std::int32_t toCopy = (local == U_BUFFER_OVERFLOW_ERROR || local == U_STRING_NOT_TERMINATED_WARNING || outLen >= capacity)
                                        ? capacity
                                        : outLen + 1;
        if (toCopy > 0) {
            const ErrnoGuard guard;
            if (!GuestCopyOut_nid_no_patch(dest, hostDest.data(), static_cast<std::size_t>(toCopy) * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
    }
    WriteStatus(pErrorCode, incoming, static_cast<std::int32_t>(local), caller);
    return outLen;
}

} // namespace

extern "C" {

void APS5_VABI uidna_close_nid_postfix(UIDNA* idna) {
    if (!idna) return;
    if (!UnregisterIdna(idna)) GuestFault_nid_no_patch(__func__);
    uidna_close(idna);
}

std::int32_t APS5_VABI uidna_nameToASCII_nid_postfix(const UIDNA* idna, const char16_t* name, std::int32_t length, char16_t* dest,
                                                     std::int32_t capacity, UIDNAInfo* pInfo, std::int32_t* pErrorCode) {
    return ConvertName(idna, name, length, dest, capacity, pInfo, pErrorCode,
                       [](const UIDNA* handle, const char16_t* src, std::int32_t srcLen, char16_t* dst,
                          std::int32_t dstCap, UIDNAInfo* info, UErrorCode* err) {
                           return uidna_nameToASCII(handle, src, srcLen, dst, dstCap, info, err);
                       },
                       __func__);
}

std::int32_t APS5_VABI uidna_nameToUnicode_nid_postfix(const UIDNA* idna, const char16_t* name, std::int32_t length, char16_t* dest,
                                                       std::int32_t capacity, UIDNAInfo* pInfo, std::int32_t* pErrorCode) {
    return ConvertName(idna, name, length, dest, capacity, pInfo, pErrorCode,
                       [](const UIDNA* handle, const char16_t* src, std::int32_t srcLen, char16_t* dst,
                          std::int32_t dstCap, UIDNAInfo* info, UErrorCode* err) {
                           return uidna_nameToUnicode(handle, src, srcLen, dst, dstCap, info, err);
                       },
                       __func__);
}

UIDNA* APS5_VABI uidna_openUTS46_nid_postfix(std::uint32_t options, std::int32_t* pErrorCode) {
    const std::int32_t incoming = ReadStatus(pErrorCode, __func__);
    if (incoming > 0) return nullptr;
    auto local = static_cast<UErrorCode>(incoming);
    UIDNA* opened = uidna_openUTS46(options, &local);
    try {
        WriteStatus(pErrorCode, incoming, static_cast<std::int32_t>(local), __func__);
    } catch (...) {
        if (opened) uidna_close(opened);
        throw;
    }
    if (opened) RegisterIdna(opened);
    return opened;
}

}
