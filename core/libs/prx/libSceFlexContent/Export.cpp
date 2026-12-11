#include "prx/libSceFlexContent/include/Api.hpp"
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int ErrorNotInitialized = static_cast<int>(0x81B60001u);
constexpr int ErrorAlreadyInitialized = static_cast<int>(0x81B60002u);

std::mutex g_mutex;
bool g_initialized = false;

int RequireInitialized(const char* function) {
    {
        std::lock_guard lock(g_mutex);
        if (!g_initialized) return ErrorNotInitialized;
    }
    throw std::runtime_error(std::string(function) + ": IPMI service unavailable");
}

} // namespace

extern "C" {

int APS5_VABI sceFlexContentInitialize(void) {
    std::lock_guard lock(g_mutex);
    if (g_initialized) return ErrorAlreadyInitialized;
    g_initialized = true;
    return 0;
}

int APS5_VABI sceFlexContentTerminate(void) {
    std::lock_guard lock(g_mutex);
    if (!g_initialized) return ErrorNotInitialized;
    g_initialized = false;
    return 0;
}

APS5_EXPORT("7n4PI+iTKws", sceFlexContentUnknown00);
int APS5_VABI sceFlexContentUnknown00(void) {
    return RequireInitialized("7n4PI+iTKws");
}

APS5_EXPORT("bgXJD9PYROo", sceFlexContentUnknown01);
int APS5_VABI sceFlexContentUnknown01(void) {
    return RequireInitialized("bgXJD9PYROo");
}

int APS5_VABI sceFlexContentMount(void) {
    return RequireInitialized(__func__);
}

APS5_EXPORT("EP5ByjgbB2Y", sceFlexContentUnknown02);
int APS5_VABI sceFlexContentUnknown02(void) {
    return RequireInitialized("EP5ByjgbB2Y");
}

int APS5_VABI sceFlexContentGetDownloadProgress(void) {
    return RequireInitialized(__func__);
}

int APS5_VABI sceFlexContentDelete(void) {
    return RequireInitialized(__func__);
}

int APS5_VABI sceFlexContentGetLatestVersion(void) {
    return RequireInitialized(__func__);
}

int APS5_VABI sceFlexContentGetInstalledVersion(void) {
    return RequireInitialized(__func__);
}

APS5_EXPORT("TNwR02XaltA", sceFlexContentUnknown03);
int APS5_VABI sceFlexContentUnknown03(void) {
    return RequireInitialized("TNwR02XaltA");
}

APS5_EXPORT("EQWWghng4OI", sceFlexContentUnknown04);
int APS5_VABI sceFlexContentUnknown04(void) {
    return RequireInitialized("EQWWghng4OI");
}

}
