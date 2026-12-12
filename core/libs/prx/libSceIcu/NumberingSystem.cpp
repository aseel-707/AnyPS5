#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libSceIcu/HostEnumeration.hpp"
#include "prx/libSceIcu/RecoveredSignatures.hpp"
#include "prx/libSceIcu/Status.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/unumsys.h"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>

namespace {

constexpr std::size_t MaxGuestStringBytes = 0x10000;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

std::mutex g_numsysMutex;
std::unordered_set<const UNumberingSystem*> g_openNumsys;

void RegisterNumsys(const UNumberingSystem* handle) {
    if (!handle) return;
    const std::lock_guard lock(g_numsysMutex);
    g_openNumsys.insert(handle);
}

bool IsRegisteredNumsys(const UNumberingSystem* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_numsysMutex);
    return g_openNumsys.contains(handle);
}

bool UnregisterNumsys(const UNumberingSystem* handle) {
    if (!handle) return false;
    const std::lock_guard lock(g_numsysMutex);
    return g_openNumsys.erase(handle) > 0;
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

} // namespace

extern "C" {

void APS5_VABI unumsys_close_nid_postfix(UNumberingSystem* unumsys) {
    if (!unumsys) return;
    if (!UnregisterNumsys(unumsys)) GuestFault_nid_no_patch(__func__);
    unumsys_close(unumsys);
}

const char* APS5_VABI unumsys_getName_nid_postfix(const UNumberingSystem* unumsys) {
    if (!IsRegisteredNumsys(unumsys)) GuestFault_nid_no_patch(__func__);
    return unumsys_getName(unumsys);
}

std::int8_t APS5_VABI unumsys_isAlgorithmic_nid_postfix(const UNumberingSystem* unumsys) {
    if (!IsRegisteredNumsys(unumsys)) GuestFault_nid_no_patch(__func__);
    return unumsys_isAlgorithmic(unumsys) ? 1 : 0;
}

UNumberingSystem* APS5_VABI unumsys_open_nid_postfix(const char* locale, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string hostLocale;
    const char* localePtr = locale ? (hostLocale = ReadGuestString(locale, __func__), hostLocale.c_str())
                                   : Icu::DefaultLocaleName();
    auto local = static_cast<UErrorCode>(incoming);
    UNumberingSystem* opened = unumsys_open(localePtr, &local);
    try {
        WriteStatus(status, incoming, static_cast<std::int32_t>(local), __func__);
    } catch (...) {
        if (opened) unumsys_close(opened);
        throw;
    }
    if (opened) RegisterNumsys(opened);
    return opened;
}

UEnumeration* APS5_VABI unumsys_openAvailableNames_nid_postfix(std::int32_t* status) {
    if (!status) GuestFault_nid_no_patch(__func__);
    std::int32_t incoming = 0;
    {
        const ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&incoming, status, sizeof(incoming))) GuestFault_nid_no_patch(__func__);
    }
    if (incoming > 0) return nullptr;
    const ErrnoGuard guard;
    return Icu::OpenHostEnumeration(status, [](UErrorCode* local) { return unumsys_openAvailableNames(local); }, __func__);
}

UNumberingSystem* APS5_VABI unumsys_openByName_nid_postfix(const char* name, std::int32_t* status) {
    const std::int32_t incoming = ReadStatus(status, __func__);
    if (incoming > 0) return nullptr;
    std::string hostName;
    const char* namePtr = name ? (hostName = ReadGuestString(name, __func__), hostName.c_str()) : nullptr;
    auto local = static_cast<UErrorCode>(incoming);
    UNumberingSystem* opened = unumsys_openByName(namePtr, &local);
    try {
        WriteStatus(status, incoming, static_cast<std::int32_t>(local), __func__);
    } catch (...) {
        if (opened) unumsys_close(opened);
        throw;
    }
    if (opened) RegisterNumsys(opened);
    return opened;
}

}
