#include "prx/libSceFlexContent/include/Api.hpp"
#include <cstddef>
#include <cstdint>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int ErrorNotInitialized = static_cast<int>(0x81B60001u);
constexpr int ErrorAlreadyInitialized = static_cast<int>(0x81B60002u);

std::mutex g_mutex;
bool g_initialized = false;

bool IsInitialized() {
    std::lock_guard lock(g_mutex);
    return g_initialized;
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
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

APS5_EXPORT("bgXJD9PYROo", sceFlexContentUnknown01);
int APS5_VABI sceFlexContentUnknown01(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceFlexContentMount(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

APS5_EXPORT("EP5ByjgbB2Y", sceFlexContentUnknown02);
int APS5_VABI sceFlexContentUnknown02(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceFlexContentGetDownloadProgress(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceFlexContentDelete(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceFlexContentGetLatestVersion(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceFlexContentGetInstalledVersion(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

APS5_EXPORT("TNwR02XaltA", sceFlexContentUnknown03);
int APS5_VABI sceFlexContentUnknown03(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

APS5_EXPORT("EQWWghng4OI", sceFlexContentUnknown04);
int APS5_VABI sceFlexContentUnknown04(void) {
    if (!IsInitialized()) return ErrorNotInitialized;
    NotImplemented_nid_no_patch(__func__);
}

}
