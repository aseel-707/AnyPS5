#include "prx/libSceDtsEnc/libSceDtsEnc.hpp"
#include "prx/libc/include/General.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <stdexcept>
#include <string_view>

namespace {

void Require(bool value, const std::source_location location = std::source_location::current()) {
    if (!value) {
        std::fprintf(stderr, "DTS assertion failed at line %u\n", location.line());
        std::abort();
    }
}

constexpr int InvalidHandle = static_cast<int>(0x80FA0001u);
constexpr int InvalidPointer = static_cast<int>(0x80FA0002u);
constexpr int InvalidChannels = static_cast<int>(0x80FA0003u);
constexpr int InvalidSampleRate = static_cast<int>(0x80FA0004u);
constexpr int InvalidMode = static_cast<int>(0x80FA0006u);
constexpr int InvalidReserved = static_cast<int>(0x80FA0007u);
constexpr int AlreadyCreated = static_cast<int>(0x80FA0008u);
constexpr int NotEncoding = static_cast<int>(0x80FA0009u);
constexpr std::int32_t HandleSentinel = 0x1234;
constexpr std::int32_t StatusSentinel = 0x5678;

using EncoderParam = std::array<std::uint32_t, 5>;

constexpr EncoderParam Valid{0, 6, 48000, 1, 0};

EncoderParam With(EncoderParam param, std::size_t index, std::uint32_t value) {
    param[index] = value;
    return param;
}

int CreateExpectUnchanged(const EncoderParam& param) {
    std::int32_t handle = HandleSentinel;
    std::int32_t status = StatusSentinel;
    const int result = sceDtsEncCreateEncoder(&handle, param.data(), &status);
    Require(handle == HandleSentinel && status == StatusSentinel);
    return result;
}

void CheckIdle(std::int32_t handle) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    Require(sceDtsEncDeleteEncoder(handle) == InvalidHandle);
    Require(sceDtsEncEncode(handle) == InvalidHandle);
    Require(sceDtsEncEncodeAsync(handle) == InvalidHandle);
    Require(sceDtsEncFlush(handle) == InvalidHandle);
    Require(sceDtsEncWaitEncode() == NotEncoding);
    Require(sceDtsEncIsEncoding() == 0);
    Require(NotImplementedCalls_nid_no_patch() == before);
}

void CheckUnsupported(int (APS5_VABI *operation)(std::int32_t), std::int32_t handle, const char* expectedName) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        operation(handle);
    } catch (const std::runtime_error& error) {
        Require(NotImplementedCalls_nid_no_patch() == before + 1);
        Require(std::string_view(error.what()).find(expectedName) != std::string_view::npos);
        return;
    }
    Require(false);
}

std::int32_t CheckLifecycle(const EncoderParam& param, std::int32_t* status) {
    std::int32_t handle = HandleSentinel;
    errno = ENOENT;
    Require(sceDtsEncCreateEncoder(&handle, param.data(), status) == 0);
    Require(errno == ENOENT);
    Require(handle != HandleSentinel && handle > 0);
    Require(CreateExpectUnchanged(Valid) == AlreadyCreated);
    Require(sceDtsEncCreateEncoder(nullptr, nullptr, nullptr) == AlreadyCreated);
    CheckIdle(-1);
    CheckIdle(handle ^ 1);
    CheckUnsupported(sceDtsEncEncode, handle, "sceDtsEncEncode");
    CheckUnsupported(sceDtsEncEncodeAsync, handle, "sceDtsEncEncodeAsync");
    CheckUnsupported(sceDtsEncFlush, handle, "sceDtsEncFlush");
    Require(sceDtsEncDeleteEncoder(handle) == 0);
    CheckIdle(handle);
    return handle;
}

void CheckGuestPointerFaults() {
    auto* unreadable = reinterpret_cast<const void*>(std::uintptr_t{1});
    std::int32_t handle = HandleSentinel;
    std::int32_t status = StatusSentinel;
    bool threw = false;
    errno = EAGAIN;
    try {
        (void)sceDtsEncCreateEncoder(&handle, unreadable, &status);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Require(threw);
    Require(errno == EAGAIN);
    Require(handle == HandleSentinel && status == StatusSentinel);
    CheckIdle(-1);

    auto* unwritable = reinterpret_cast<std::int32_t*>(std::uintptr_t{1});
    errno = EACCES;
    Require(sceDtsEncCreateEncoder(unwritable, Valid.data(), &status) == InvalidPointer);
    Require(errno == EACCES);
    Require(status == StatusSentinel);
    CheckIdle(-1);
}

} // namespace

int main() {
    std::int32_t handle = HandleSentinel;
    Require(sceDtsEncCreateEncoder(nullptr, Valid.data(), nullptr) == InvalidPointer);
    Require(sceDtsEncCreateEncoder(&handle, nullptr, nullptr) == InvalidPointer);
    Require(handle == HandleSentinel);
    Require(CreateExpectUnchanged(With(Valid, 1, 2)) == InvalidChannels);
    Require(CreateExpectUnchanged(With(With(Valid, 1, 2), 2, 44100)) == InvalidChannels);
    Require(CreateExpectUnchanged(With(Valid, 2, 44100)) == InvalidSampleRate);
    Require(CreateExpectUnchanged(With(With(Valid, 2, 44100), 3, 2)) == InvalidSampleRate);
    Require(CreateExpectUnchanged(With(Valid, 3, 2)) == InvalidMode);
    Require(CreateExpectUnchanged(With(With(Valid, 3, 2), 4, 1)) == InvalidMode);
    Require(CreateExpectUnchanged(With(Valid, 4, 1)) == InvalidReserved);
    for (int call = 0; call < 2; ++call) {
        CheckIdle(-1);
    }

    CheckGuestPointerFaults();

    std::int32_t status = StatusSentinel;
    const std::int32_t firstHandle = CheckLifecycle(With(With(Valid, 3, 0), 0, 0xffffffffu), &status);
    Require(status == StatusSentinel);
    const std::int32_t secondHandle = CheckLifecycle(Valid, nullptr);
    Require(secondHandle != firstHandle);
    CheckIdle(firstHandle);
    CheckIdle(secondHandle);
    return 0;
}
