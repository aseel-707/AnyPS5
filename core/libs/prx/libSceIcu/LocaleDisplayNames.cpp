#include "unicode/udisplaycontext.h"
#include "unicode/uldnames.h"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

constexpr std::size_t MaxGuestStringBytes = 0x10000;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

std::mutex g_ldnMutex;
std::unordered_set<const ULocaleDisplayNames*> g_openLdn;

void RegisterLdn(const ULocaleDisplayNames* handle) {
    if (!handle) return;
    const std::lock_guard lock(g_ldnMutex);
    g_openLdn.insert(handle);
}

bool IsRegisteredLdn(const ULocaleDisplayNames* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_ldnMutex);
    return g_openLdn.contains(handle);
}

bool UnregisterLdn(const ULocaleDisplayNames* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_ldnMutex);
    return g_openLdn.erase(handle) > 0;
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

std::string ReadGuestString(const char* source, const char* caller) {
    std::string text;
    const ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(source, MaxGuestStringBytes, text) != 0) GuestFault_nid_no_patch(caller);
    return text;
}

template <typename TFn>
std::int32_t RunDisplayName(const ULocaleDisplayNames* names, bool hasCodes, char16_t* result,
                            std::int32_t maxResultSize, std::int32_t* status, TFn&& fn, const char* caller) {
    const std::int32_t incoming = ReadStatus(status, caller);
    if (incoming > 0) return 0;
    if (!names || !hasCodes || (!result && maxResultSize > 0) || maxResultSize < 0) {
        WriteStatus(status, incoming, Icu::IllegalArgument, caller);
        return 0;
    }
    if (!IsRegisteredLdn(names)) GuestFault_nid_no_patch(caller);

    std::vector<char16_t> hostBuf(maxResultSize > 0 ? static_cast<std::size_t>(maxResultSize) : 0u, 0);
    auto local = static_cast<UErrorCode>(incoming);
    const std::int32_t outLen = fn(maxResultSize > 0 ? hostBuf.data() : nullptr, maxResultSize, &local);
    if (result && maxResultSize > 0 && (local <= 0 || local == U_BUFFER_OVERFLOW_ERROR) && outLen >= 0) {
        const std::int32_t toCopy = (local == U_BUFFER_OVERFLOW_ERROR || local == U_STRING_NOT_TERMINATED_WARNING || outLen >= maxResultSize)
                                        ? maxResultSize
                                        : outLen + 1;
        if (toCopy > 0) {
            const ErrnoGuard guard;
            if (!GuestCopyOut_nid_no_patch(result, hostBuf.data(), static_cast<std::size_t>(toCopy) * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
    }
    WriteStatus(status, incoming, static_cast<std::int32_t>(local), caller);
    return outLen;
}

} // namespace

extern "C" {

void APS5_VABI uldn_close_nid_postfix(ULocaleDisplayNames* names) {
    if (!names) return;
    if (!UnregisterLdn(names)) GuestFault_nid_no_patch(__func__);
    uldn_close(names);
}

std::int32_t APS5_VABI uldn_keyValueDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* key, const char* value,
                                                            char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    return RunDisplayName(
        names, key != nullptr && value != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            const std::string hostKey = ReadGuestString(key, __func__);
            const std::string hostValue = ReadGuestString(value, __func__);
            return uldn_keyValueDisplayName(names, hostKey.c_str(), hostValue.c_str(), buf, cap, err);
        },
        __func__);
}

std::int32_t APS5_VABI uldn_localeDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* locale,
                                                          char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    return RunDisplayName(
        names, locale != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            const std::string hostLocale = ReadGuestString(locale, __func__);
            return uldn_localeDisplayName(names, hostLocale.c_str(), buf, cap, err);
        },
        __func__);
}

ULocaleDisplayNames* APS5_VABI uldn_openForContext_nid_postfix(const char* locale, std::int32_t* contexts,
                                                               std::int32_t length, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    if (length < 0 || (length > 0 && !contexts)) {
        WriteStatus(status, incoming, Icu::IllegalArgument, __func__);
        return nullptr;
    }
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestString(locale, __func__), hostLocale.c_str())
                                   : Icu::DefaultLocaleName();
    std::vector<UDisplayContext> hostContexts;
    if (length > 0) {
        std::vector<std::int32_t> rawContexts(static_cast<std::size_t>(length));
        {
            const ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(rawContexts.data(), contexts,
                                          static_cast<std::size_t>(length) * sizeof(std::int32_t))) {
                GuestFault_nid_no_patch(__func__);
            }
        }
        hostContexts.reserve(rawContexts.size());
        for (const auto ctx : rawContexts) hostContexts.push_back(static_cast<UDisplayContext>(ctx));
    }
    auto local = static_cast<UErrorCode>(incoming);
    ULocaleDisplayNames* opened = uldn_openForContext(
        localePtr, hostContexts.empty() ? nullptr : hostContexts.data(), length, &local);
    try {
        WriteStatus(status, incoming, static_cast<std::int32_t>(local), __func__);
    } catch (...) {
        if (opened) uldn_close(opened);
        throw;
    }
    if (opened) RegisterLdn(opened);
    return opened;
}

std::int32_t APS5_VABI uldn_regionDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* region,
                                                          char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    return RunDisplayName(
        names, region != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            const std::string hostRegion = ReadGuestString(region, __func__);
            return uldn_regionDisplayName(names, hostRegion.c_str(), buf, cap, err);
        },
        __func__);
}

std::int32_t APS5_VABI uldn_scriptDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* script,
                                                          char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    return RunDisplayName(
        names, script != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            const std::string hostScript = ReadGuestString(script, __func__);
            return uldn_scriptDisplayName(names, hostScript.c_str(), buf, cap, err);
        },
        __func__);
}

}
