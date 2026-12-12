#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestPtr.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace {

class ErrnoGuard {
public:
    ErrnoGuard() : savedErrno(errno) {}
    ~ErrnoGuard() { errno = savedErrno; }

private:
    int savedErrno;
};

WebRtcFileWrapper CopyInWrapper(const WebRtcFileWrapper* wrapper, const char* message) {
    ErrnoGuard errnoGuard;
    WebRtcFileWrapper local{};
    if (!GuestPtr<const WebRtcFileWrapper>(wrapper).CopyIn(local))
        throw std::invalid_argument(message);
    return local;
}

bool WritableWrapper(WebRtcFileWrapper* wrapper) {
    if (!wrapper)
        return false;
    ErrnoGuard errnoGuard;
    const GuestArena::HostWrite hostWrite(wrapper, sizeof(*wrapper));
    return hostWrite.Open() && GuestWritable_nid_no_patch(wrapper, sizeof(*wrapper));
}

bool CopyOutWrapper(WebRtcFileWrapper* wrapper, const WebRtcFileWrapper& local) {
    ErrnoGuard errnoGuard;
    return GuestPtr<WebRtcFileWrapper>(wrapper).CopyOut(local);
}

}

extern "C" {

bool APS5_VABI _ZN6webrtc11FileWrapper5CloseEv_nid_postfix(WebRtcFileWrapper* wrapper) {
    WebRtcFileWrapper local = CopyInWrapper(wrapper, "FileWrapper::Close: null wrapper");
    if (!local.file)
        return true;
    if (!WritableWrapper(wrapper))
        throw std::invalid_argument("FileWrapper::Close: unwritable wrapper");
    const bool success = fclose_nid_postfix(local.file) == 0;
    local.file = nullptr;
    if (!CopyOutWrapper(wrapper, local))
        throw std::invalid_argument("FileWrapper::Close: unwritable wrapper");
    return success;
}

bool APS5_VABI _ZN6webrtc11FileWrapper5FlushEv_nid_postfix(WebRtcFileWrapper* wrapper) {
    const WebRtcFileWrapper local = CopyInWrapper(wrapper, "FileWrapper::Flush: no open stream");
    if (!local.file)
        throw std::invalid_argument("FileWrapper::Flush: no open stream");
    return fflush_nid_postfix(local.file) == 0;
}

bool APS5_VABI _ZN6webrtc11FileWrapper5WriteEPKvm_nid_postfix(WebRtcFileWrapper* wrapper, const void* data, std::size_t length) {
    const WebRtcFileWrapper local = CopyInWrapper(wrapper, "FileWrapper::Write: no open stream");
    if (!local.file)
        throw std::invalid_argument("FileWrapper::Write: no open stream");
    if (!data && length != 0)
        throw std::invalid_argument("FileWrapper::Write: null data");
    std::array<unsigned char, 4096> chunk{};
    if (length == 0)
        return fwrite_nid_postfix(chunk.data(), 1, 0, local.file) == 0;
    std::size_t offset = 0;
    while (offset < length) {
        const std::size_t toRead = std::min(chunk.size(), length - offset);
        {
            ErrnoGuard errnoGuard;
            if (!GuestBytes(static_cast<const unsigned char*>(data) + offset).CopyIn(chunk.data(), toRead))
                throw std::invalid_argument("FileWrapper::Write: unreadable data");
        }
        if (fwrite_nid_postfix(chunk.data(), 1, toRead, local.file) != toRead)
            return false;
        offset += toRead;
    }
    return true;
}

void APS5_VABI _ZN6webrtc11FileWrapperC1EOS0__nid_postfix(WebRtcFileWrapper* wrapper, WebRtcFileWrapper* other) {
    if (!wrapper || !other || wrapper == other)
        throw std::invalid_argument("FileWrapper move: invalid object");
    WebRtcFileWrapper source = CopyInWrapper(other, "FileWrapper move: invalid object");
    if (!WritableWrapper(wrapper) || !WritableWrapper(other))
        throw std::invalid_argument("FileWrapper move: invalid object");
    const WebRtcFileWrapper destination{source.file};
    source.file = nullptr;
    if (!CopyOutWrapper(wrapper, destination) || !CopyOutWrapper(other, source))
        throw std::invalid_argument("FileWrapper move: invalid object");
}

WebRtcFileWrapper* APS5_VABI _ZN6webrtc11FileWrapper13OpenWriteOnlyENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEPi_nid_postfix(WebRtcFileWrapper* result, WebRtcStringView fileNameUtf8, int* error) {
    constexpr const char* message = "FileWrapper::OpenWriteOnly requires valid arguments";
    if (!WritableWrapper(result))
        throw std::invalid_argument(message);
    if (error) {
        ErrnoGuard errnoGuard;
        const GuestArena::HostWrite hostWrite(error, sizeof(*error));
        if (!hostWrite.Open() || !GuestWritable_nid_no_patch(error, sizeof(*error)))
            throw std::invalid_argument(message);
    }
    if (fileNameUtf8.size != 0 && !fileNameUtf8.data)
        throw std::invalid_argument(message);
    std::string path(fileNameUtf8.size, '\0');
    std::size_t offset = 0;
    while (offset < fileNameUtf8.size) {
        const std::size_t chunk = std::min<std::size_t>(4096, fileNameUtf8.size - offset);
        ErrnoGuard errnoGuard;
        if (!GuestBytes(fileNameUtf8.data + offset).CopyIn(path.data() + offset, chunk))
            throw std::invalid_argument(message);
        offset += chunk;
    }
    FileStream* stream = nullptr;
    int openErrno = 0;
    if (path.find('\0') != std::string::npos) {
        openErrno = EINVAL;
    } else {
        stream = fopen_nid_postfix(path.c_str(), "wb");
        if (!stream)
            openErrno = errno;
    }
    if (!stream && error) {
        ErrnoGuard errnoGuard;
        if (!GuestPtr<int>(error).CopyOut(openErrno))
            throw std::invalid_argument(message);
    }
    const WebRtcFileWrapper local{stream};
    if (!CopyOutWrapper(result, local)) {
        if (stream)
            fclose_nid_postfix(stream);
        throw std::invalid_argument(message);
    }
    return result;
}

}
