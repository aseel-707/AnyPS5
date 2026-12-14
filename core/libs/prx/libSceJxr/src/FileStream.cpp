#include "prx/libSceJxr/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/FileStream.hpp"
#include "prx/libc/include/General.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

constexpr std::int64_t Success = 0;
constexpr std::int64_t FileError = -102;
constexpr int FromStart = 0;

struct LockedJxrFile {
    FileStream* file;
    std::uint64_t identity;
    FileStreamOperation_nid_no_patch operation;

    static FileStream* ReadFile(Jxr::Stream* stream, const char* function) {
        if (!stream) throw std::invalid_argument(std::string(function) + " requires a stream");
        return reinterpret_cast<FileStream*>(stream->state[0]);
    }

    static std::uint64_t ReadIdentity(Jxr::Stream* stream) {
        return static_cast<std::uint64_t>(stream->state[1]);
    }

    LockedJxrFile(Jxr::Stream* stream, const char* function)
        : file(ReadFile(stream, function)),
          identity(ReadIdentity(stream)),
          operation(file, identity == 0, identity != 0 ? std::optional<std::uint64_t>{identity} : std::nullopt) {}

    bool Ready() const {
        return file != nullptr && operation.Open();
    }
};

}

extern "C" {

std::int64_t APS5_VABI WriteWS_File_nid_postfix(Jxr::Stream* stream, const void* data, std::size_t size) {
    const LockedJxrFile locked(stream, __func__);
    if (!locked.Ready()) return FileError;
    if (size != 0 && fwrite_nid_postfix(data, size, 1, locked.file) != 1) return FileError;
    return Success;
}

std::int64_t APS5_VABI ReadWS_File_nid_postfix(Jxr::Stream* stream, void* data, std::size_t size) {
    const LockedJxrFile locked(stream, __func__);
    if (!locked.Ready()) return FileError;
    return fread_nid_postfix(data, size, 1, locked.file) == 1 ? Success : FileError;
}

std::int64_t APS5_VABI SetPosWS_File_nid_postfix(Jxr::Stream* stream, std::size_t position) {
    const LockedJxrFile locked(stream, __func__);
    if (!locked.Ready()) return FileError;
    if (fseek_nid_postfix(locked.file, static_cast<std::int64_t>(position), FromStart) != 0) return FileError;
    return Success;
}

std::int64_t APS5_VABI GetPosWS_File_nid_postfix(Jxr::Stream* stream, std::size_t* position) {
    const LockedJxrFile locked(stream, __func__);
    if (!locked.Ready()) return FileError;
    const std::int64_t offset = ftell_nid_postfix(locked.file);
    if (offset == -1) return FileError;
    const auto value = static_cast<std::size_t>(offset);
    if (!position || !GuestCopyOut_nid_no_patch(position, &value, sizeof(value))) throw std::invalid_argument("GetPosWS_File requires an output");
    return Success;
}

int APS5_VABI EOSWS_File_nid_postfix(Jxr::Stream* stream) {
    const LockedJxrFile locked(stream, __func__);
    if (!locked.file && locked.identity == 0) return feof_nid_postfix(nullptr);
    if (!locked.Ready()) return 1;
    return feof_nid_postfix(locked.file);
}

}
