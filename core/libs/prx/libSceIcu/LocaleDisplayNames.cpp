#include "unicode/udisplaycontext.h"
#include "unicode/uldnames.h"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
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

constexpr std::size_t MaxGuestStringBytes = 0x10000;
constexpr std::int32_t InitialResultCapacity = 4096;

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

    if (result && maxResultSize > 0) {
        const ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(result, sizeof(char16_t))) GuestFault_nid_no_patch(caller);
    }

    std::int32_t hostCap = maxResultSize > 0 ? std::min<std::int32_t>(maxResultSize, InitialResultCapacity) : 0;
    std::vector<char16_t> hostBuf(static_cast<std::size_t>(hostCap), 0);
    auto local = static_cast<UErrorCode>(incoming);
    std::int32_t outLen = fn(hostCap > 0 ? hostBuf.data() : nullptr, hostCap, &local);
    if (hostCap < maxResultSize && (local == U_BUFFER_OVERFLOW_ERROR || local == U_STRING_NOT_TERMINATED_WARNING) && outLen >= 0) {
        const std::int32_t retryCap = (outLen < maxResultSize) ? outLen + 1 : maxResultSize;
        {
            const ErrnoGuard guard;
            if (!GuestWritable_nid_no_patch(result, static_cast<std::size_t>(retryCap) * sizeof(char16_t))) {
                GuestFault_nid_no_patch(caller);
            }
        }
        hostCap = retryCap;
        hostBuf.assign(static_cast<std::size_t>(hostCap), 0);
        local = static_cast<UErrorCode>(incoming);
        outLen = fn(hostBuf.data(), hostCap, &local);
    }
    if (result && maxResultSize > 0 && (local <= 0 || local == U_BUFFER_OVERFLOW_ERROR) && outLen >= 0) {
        const std::int32_t copyLimit = std::min<std::int32_t>(maxResultSize, hostCap);
        const std::int32_t toCopy = (local == U_BUFFER_OVERFLOW_ERROR || local == U_STRING_NOT_TERMINATED_WARNING || outLen >= maxResultSize)
                                        ? copyLimit
                                        : std::min<std::int32_t>(outLen + 1, copyLimit);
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
    bool loaded = false;
    std::string hostKey;
    std::string hostValue;
    return RunDisplayName(
        names, key != nullptr && value != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            if (!loaded) {
                hostKey = ReadGuestString(key, __func__);
                hostValue = ReadGuestString(value, __func__);
                loaded = true;
            }
            return uldn_keyValueDisplayName(names, hostKey.c_str(), hostValue.c_str(), buf, cap, err);
        },
        __func__);
}

std::int32_t APS5_VABI uldn_localeDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* locale,
                                                          char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    bool loaded = false;
    std::string hostLocale;
    return RunDisplayName(
        names, locale != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            if (!loaded) {
                hostLocale = ReadGuestString(locale, __func__);
                loaded = true;
            }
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
        const auto count = static_cast<std::size_t>(length);
        const std::size_t contextBytes = count * sizeof(std::int32_t);
        {
            const ErrnoGuard guard;
            if (!GuestReadable_nid_no_patch(contexts, contextBytes)) GuestFault_nid_no_patch(__func__);
        }
        std::vector<std::uint32_t> rawContexts(count);
        {
            const ErrnoGuard guard;
            if (!GuestCopyIn_nid_no_patch(rawContexts.data(), contexts, contextBytes)) {
                GuestFault_nid_no_patch(__func__);
            }
        }
        for (const auto value : rawContexts) {
            switch (value) {
                case UDISPCTX_STANDARD_NAMES:
                case UDISPCTX_DIALECT_NAMES:
                case UDISPCTX_CAPITALIZATION_NONE:
                case UDISPCTX_CAPITALIZATION_FOR_MIDDLE_OF_SENTENCE:
                case UDISPCTX_CAPITALIZATION_FOR_BEGINNING_OF_SENTENCE:
                case UDISPCTX_CAPITALIZATION_FOR_UI_LIST_OR_MENU:
                case UDISPCTX_CAPITALIZATION_FOR_STANDALONE:
                case UDISPCTX_LENGTH_FULL:
                case UDISPCTX_LENGTH_SHORT:
                case UDISPCTX_SUBSTITUTE:
                case UDISPCTX_NO_SUBSTITUTE:
                    hostContexts.push_back(static_cast<UDisplayContext>(value));
                    break;
            }
        }
    }
    auto local = static_cast<UErrorCode>(incoming);
    ULocaleDisplayNames* opened = uldn_openForContext(
        localePtr, hostContexts.empty() ? nullptr : hostContexts.data(), static_cast<std::int32_t>(hostContexts.size()), &local);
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
    bool loaded = false;
    std::string hostRegion;
    return RunDisplayName(
        names, region != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            if (!loaded) {
                hostRegion = ReadGuestString(region, __func__);
                loaded = true;
            }
            return uldn_regionDisplayName(names, hostRegion.c_str(), buf, cap, err);
        },
        __func__);
}

std::int32_t APS5_VABI uldn_scriptDisplayName_nid_postfix(const ULocaleDisplayNames* names, const char* script,
                                                          char16_t* result, std::int32_t maxResultSize, std::int32_t* status) {
    bool loaded = false;
    std::string hostScript;
    return RunDisplayName(
        names, script != nullptr, result, maxResultSize, status,
        [&](char16_t* buf, std::int32_t cap, UErrorCode* err) {
            if (!loaded) {
                hostScript = ReadGuestString(script, __func__);
                loaded = true;
            }
            return uldn_scriptDisplayName(names, hostScript.c_str(), buf, cap, err);
        },
        __func__);
}

}
