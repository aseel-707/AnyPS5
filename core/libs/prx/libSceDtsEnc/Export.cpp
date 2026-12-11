#include "prx/libSceDtsEnc/include/Api.hpp"
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include <cerrno>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace {

constexpr int SCE_DTSENC_ERROR_INVALID_HANDLE = static_cast<int>(0x80FA0001u);
constexpr int32_t SCE_DTSENC_ERROR_INVALID_POINTER = static_cast<int32_t>(0x80FA0002u);
constexpr int32_t SCE_DTSENC_ERROR_INVALID_CHANNELS = static_cast<int32_t>(0x80FA0003u);
constexpr int32_t SCE_DTSENC_ERROR_INVALID_SAMPLE_RATE = static_cast<int32_t>(0x80FA0004u);
constexpr int32_t SCE_DTSENC_ERROR_INVALID_MODE = static_cast<int32_t>(0x80FA0006u);
constexpr int32_t SCE_DTSENC_ERROR_INVALID_RESERVED = static_cast<int32_t>(0x80FA0007u);
constexpr int32_t SCE_DTSENC_ERROR_ALREADY_CREATED = static_cast<int32_t>(0x80FA0008u);
constexpr int SCE_DTSENC_ERROR_NOT_ENCODING = static_cast<int>(0x80FA0009u);

struct EncoderState {
    std::int32_t handle = -1;
    std::uint32_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t mode = 0;
    bool active = false;
};

std::mutex g_mutex;
EncoderState g_state;
std::int32_t g_nextHandle = 1;

std::uint32_t ReadParam(const void* param, std::size_t offset) {
    std::uint32_t value = 0;
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&value, static_cast<const std::byte*>(param) + offset, sizeof(value));
    errno = savedErrno;
    if (!copied) throw std::invalid_argument("sceDtsEncCreateEncoder: unreadable parameters");
    return value;
}

bool WriteOutput(std::int32_t* destination, std::int32_t value) {
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(destination, &value, sizeof(value));
    errno = savedErrno;
    return copied;
}

bool IsActiveHandle(std::int32_t handle) {
    return g_state.active && handle != -1 && handle == g_state.handle;
}

std::int32_t AdvanceHandle(std::int32_t current) {
    return current == std::numeric_limits<std::int32_t>::max() ? 1 : current + 1;
}

int UnsupportedWithHandle(std::int32_t handle, const char* message) {
    std::lock_guard lock(g_mutex);
    if (!IsActiveHandle(handle)) return SCE_DTSENC_ERROR_INVALID_HANDLE;
    throw std::runtime_error(message);
}

}

extern "C" {

int32_t APS5_VABI sceDtsEncCreateEncoder(int32_t* handle, const void* param, int32_t* status) {
    (void)status;
    std::lock_guard lock(g_mutex);
    if (g_state.active) {
        return SCE_DTSENC_ERROR_ALREADY_CREATED;
    }
    if (handle == nullptr || param == nullptr) {
        return SCE_DTSENC_ERROR_INVALID_POINTER;
    }
    const std::uint32_t channels = ReadParam(param, 0x04);
    if (channels != 6) {
        return SCE_DTSENC_ERROR_INVALID_CHANNELS;
    }
    const std::uint32_t sampleRate = ReadParam(param, 0x08);
    if (sampleRate != 48000) {
        return SCE_DTSENC_ERROR_INVALID_SAMPLE_RATE;
    }
    const std::uint32_t mode = ReadParam(param, 0x0c);
    if (mode != 0 && mode != 1) {
        return SCE_DTSENC_ERROR_INVALID_MODE;
    }
    if (ReadParam(param, 0x10) != 0) {
        return SCE_DTSENC_ERROR_INVALID_RESERVED;
    }
    const std::int32_t id = g_nextHandle;
    if (!WriteOutput(handle, id)) {
        return SCE_DTSENC_ERROR_INVALID_POINTER;
    }
    g_nextHandle = AdvanceHandle(id);
    g_state = EncoderState{id, channels, sampleRate, mode, true};
    return 0;
}

int APS5_VABI sceDtsEncDeleteEncoder(std::int32_t handle) {
    std::lock_guard lock(g_mutex);
    if (!IsActiveHandle(handle)) return SCE_DTSENC_ERROR_INVALID_HANDLE;
    g_state = EncoderState{};
    return 0;
}

int APS5_VABI sceDtsEncEncode(std::int32_t handle) {
    return UnsupportedWithHandle(handle, "sceDtsEncEncode: DTS encoding is not implemented");
}

int APS5_VABI sceDtsEncEncodeAsync(std::int32_t handle) {
    return UnsupportedWithHandle(handle, "sceDtsEncEncodeAsync: asynchronous DTS encoding is not implemented");
}

int APS5_VABI sceDtsEncFlush(std::int32_t handle) {
    return UnsupportedWithHandle(handle, "sceDtsEncFlush: DTS flushing is not implemented");
}

int APS5_VABI sceDtsEncIsEncoding() {
    return 0;
}

int APS5_VABI sceDtsEncWaitEncode() {
    return SCE_DTSENC_ERROR_NOT_ENCODING;
}

}
