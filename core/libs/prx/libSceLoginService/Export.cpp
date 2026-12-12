#include "prx/libSceLoginService/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int SCE_LOGIN_SERVICE_ERROR_NOT_INITIALIZED = static_cast<int>(0x813a0001u);
constexpr int SCE_LOGIN_SERVICE_ERROR_INVALID_ARGUMENT = static_cast<int>(0x813a0003u);

std::mutex g_stateMutex;
bool g_initialized = false;
std::array<std::byte, 64> g_lastRequest{};
bool g_hasLastRequest = false;
std::uint64_t g_requestCount = 0;

}

extern "C" {

int APS5_VABI sceLoginServiceInitialize(void) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_initialized = true;
    return 0;
}

int APS5_VABI sceLoginServiceTerminate(void) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_initialized = false;
    g_lastRequest.fill(std::byte{0});
    g_hasLastRequest = false;
    g_requestCount = 0;
    return 0;
}

int APS5_VABI sceLoginServiceRequestDevices(const LoginServiceDeviceRequest* param) {
    if (param == nullptr) {
        return SCE_LOGIN_SERVICE_ERROR_INVALID_ARGUMENT;
    }
    std::array<std::byte, 64> request{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(request.data(), param, request.size());
    errno = savedErrno;
    if (!copied) {
        return SCE_LOGIN_SERVICE_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_initialized) {
        return SCE_LOGIN_SERVICE_ERROR_NOT_INITIALIZED;
    }
    g_lastRequest = request;
    g_hasLastRequest = true;
    ++g_requestCount;
    return 0;
}

}
