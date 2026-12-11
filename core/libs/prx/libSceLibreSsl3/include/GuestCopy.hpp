#pragma once

#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <vector>

namespace LibreSsl3 {

inline bool CopyIn(void* destination, const void* source, std::size_t bytes, bool preserveErrno = true) {
    if (!preserveErrno) return GuestCopyIn_nid_no_patch(destination, source, bytes);
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return copied;
}

inline bool CopyOut(void* destination, const void* source, std::size_t bytes, bool preserveErrno = true) {
    if (!preserveErrno) return GuestCopyOut_nid_no_patch(destination, source, bytes);
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return copied;
}

template <typename T>
inline bool CopyInChunks(std::vector<T>& host, const void* source, std::size_t bytes, bool preserveErrno = true) {
    static_assert(sizeof(T) == 1);
    constexpr std::size_t Chunk = 64 * 1024;
    host.clear();
    for (std::size_t done = 0; done < bytes;) {
        const std::size_t size = std::min(Chunk, bytes - done);
        host.resize(done + size);
        if (!CopyIn(host.data() + done, static_cast<const unsigned char*>(source) + done, size, preserveErrno)) return false;
        done += size;
    }
    return true;
}

inline bool CopyOutChunks(unsigned char* destination, const unsigned char* host, std::size_t bytes, bool preserveErrno = true) {
    constexpr std::size_t Chunk = 64 * 1024;
    for (std::size_t done = 0; done < bytes;) {
        const std::size_t size = std::min(Chunk, bytes - done);
        if (!CopyOut(destination + done, host + done, size, preserveErrno)) return false;
        done += size;
    }
    return true;
}

} // namespace LibreSsl3
