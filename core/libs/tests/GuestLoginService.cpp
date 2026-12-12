#include "prx/libSceLoginService/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "tests/GuardedBuffer.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

void ClobberErrno(std::uintptr_t, std::size_t) {
    errno = EACCES;
}

void Require(bool value) {
    if (!value) std::abort();
}

constexpr int kErrNotInitialized = static_cast<int>(0x813a0001u);
constexpr int kErrInvalidArg = static_cast<int>(0x813a0003u);

}

int main() {
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);

    unsigned char buffer[0x80]{};
    const auto* request = reinterpret_cast<const LoginServiceDeviceRequest*>(buffer);
    const auto* unmappedLow = reinterpret_cast<const LoginServiceDeviceRequest*>(0x10);
    const auto* unmappedHigh = reinterpret_cast<const LoginServiceDeviceRequest*>(~std::uintptr_t{0});

    GuardedBuffer guarded;
    const auto* exactEnd = reinterpret_cast<const LoginServiceDeviceRequest*>(guarded.At<unsigned char>(64));
    const auto* partialOneByte = reinterpret_cast<const LoginServiceDeviceRequest*>(guarded.At<unsigned char>(63));
    const auto* partialHalf = reinterpret_cast<const LoginServiceDeviceRequest*>(guarded.At<unsigned char>(32));

    errno = EAGAIN;
    Require(sceLoginServiceRequestDevices(nullptr) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedLow) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedHigh) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialOneByte) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialHalf) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(request) == kErrNotInitialized);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(exactEnd) == kErrNotInitialized);
    Require(errno == EAGAIN);

    Require(sceLoginServiceTerminate() == 0);
    Require(sceLoginServiceRequestDevices(request) == kErrNotInitialized);
    Require(errno == EAGAIN);

    Require(sceLoginServiceInitialize() == 0);
    Require(sceLoginServiceInitialize() == 0);
    Require(sceLoginServiceRequestDevices(nullptr) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedLow) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedHigh) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialOneByte) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialHalf) == kErrInvalidArg);
    Require(errno == EAGAIN);

    Require(sceLoginServiceRequestDevices(request) == 0);
    Require(errno == EAGAIN);

    std::memset(buffer, 0x5a, 64);
    Require(sceLoginServiceRequestDevices(request) == 0);
    Require(errno == EAGAIN);

    Require(sceLoginServiceRequestDevices(exactEnd) == 0);
    Require(errno == EAGAIN);

    guarded.ReadOnly();
    Require(sceLoginServiceRequestDevices(exactEnd) == 0);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialOneByte) == kErrInvalidArg);
    Require(errno == EAGAIN);

    Require(sceLoginServiceTerminate() == 0);
    Require(sceLoginServiceTerminate() == 0);
    Require(sceLoginServiceRequestDevices(nullptr) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedLow) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(unmappedHigh) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(partialOneByte) == kErrInvalidArg);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(request) == kErrNotInitialized);
    Require(errno == EAGAIN);
    Require(sceLoginServiceRequestDevices(exactEnd) == kErrNotInitialized);
    Require(errno == EAGAIN);

    Require(sceLoginServiceInitialize() == 0);
    Require(sceLoginServiceRequestDevices(exactEnd) == 0);
    Require(errno == EAGAIN);
    Require(sceLoginServiceTerminate() == 0);

    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    return 0;
}
