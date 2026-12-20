#include "prx/libkernel/Socket/include/SocketIdentity.hpp"
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif

namespace GuestSockets {

std::optional<NativeSocketKey> NativeSocketIdentity(int native) {
#ifdef __APPLE__
    socket_fdinfo info{};
    const int infoSize = static_cast<int>(sizeof(info));
    if (::proc_pidfdinfo(::getpid(), native, PROC_PIDFDSOCKETINFO, &info, infoSize) == infoSize && info.psi.soi_so != 0) {
        return NativeSocketKey{0, static_cast<std::uint64_t>(info.psi.soi_so)};
    }
#endif
    struct stat status{};
    if (::fstat(native, &status) != 0 || status.st_ino == 0) return std::nullopt;
    return NativeSocketKey{static_cast<std::uint64_t>(status.st_dev), static_cast<std::uint64_t>(status.st_ino)};
}

}
#endif
