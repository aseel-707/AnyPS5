#ifndef CORE_LIBS_PRX_LIBKERNEL_FILE_DIRECTORYDESCRIPTOR_HPP
#define CORE_LIBS_PRX_LIBKERNEL_FILE_DIRECTORYDESCRIPTOR_HPP

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

struct FileStat;

extern "C" const char* GetDirectoryDescriptorPath_nid_no_patch(int fd, int* error);

inline bool HasWindowsRootPrefix_nid_no_patch(std::string_view path) {
    if (path.size() >= 2 && (path[0] == '/' || path[0] == '\\') && (path[1] == '/' || path[1] == '\\')) return true;
    if (path.size() >= 2 &&
        ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':') {
        return true;
    }
    return std::filesystem::path(path).has_root_name();
}

inline int ResolveDirectoryPathError_nid_no_patch(int directory, const char* path, std::filesystem::path& resolved, bool module = false, bool archived = false) {
    constexpr int GuestAtFdcwd = -100;
    if (path == nullptr) return 14;
    if (directory == GuestAtFdcwd || path[0] == '/') {
        return ResolvePathInDirectoryError_nid_no_patch(nullptr, path, resolved, module, archived);
    }
    int error = 0;
    const char* base = GetDirectoryDescriptorPath_nid_no_patch(directory, &error);
    if (base == nullptr) return error;
    return ResolvePathInDirectoryError_nid_no_patch(base, path, resolved, module, archived);
}

inline int ResolveDirectoryPathNoFollowError_nid_no_patch(int directory, const char* path, std::filesystem::path& resolved, bool module = false, bool archived = false) {
    constexpr int GuestAtFdcwd = -100;
    if (path == nullptr) return 14;
    if (directory == GuestAtFdcwd || path[0] == '/') {
        return ResolvePathInDirectoryNoFollowError_nid_no_patch(nullptr, path, resolved, module, archived);
    }
    int error = 0;
    const char* base = GetDirectoryDescriptorPath_nid_no_patch(directory, &error);
    if (base == nullptr) return error;
    return ResolvePathInDirectoryNoFollowError_nid_no_patch(base, path, resolved, module, archived);
}
extern "C" std::uint64_t GetDirectoryDescriptorPosition_nid_no_patch(int fd);
extern "C" int IsDirectoryDescriptor_nid_no_patch(int fd);
extern "C" int ReadDirectoryDescriptor_nid_no_patch(int fd, char* buf, int nbytes);
extern "C" std::int64_t SeekDirectoryDescriptor_nid_no_patch(int fd, std::int64_t offset, int whence);
extern "C" int APS5_VABI ReadDirectoryDescriptorCallback_nid_no_patch(int fd, char* buf, int nbytes);
extern "C" std::int64_t APS5_VABI SeekDirectoryDescriptorCallback_nid_no_patch(int fd, std::int64_t offset, int whence);
extern "C" int OpenInDirectory_nid_no_patch(int directory, const char* path, int flags, std::uint16_t mode);
extern "C" int StatInDirectory_nid_no_patch(int directory, const char* path, FileStat* sb, bool follow);
extern "C" int ChmodNative_nid_no_patch(const std::filesystem::path& native, int mode);
extern "C" int ChmodNativeLink_nid_no_patch(const std::filesystem::path& native, int mode);

namespace File {

int OpenDirectoryDescriptor(const std::filesystem::path& path);
bool IsDirectoryDescriptor(int fd);
bool IsVirtualDirectoryDescriptor(int fd);
bool IsArchiveOnlyDirectoryDescriptor(int fd);
int LockAppArchiveEntry(int fd, int operation);
bool IsNativeDirectoryDescriptor(int fd);
std::optional<std::filesystem::path> DirectoryDescriptorPath(int fd);
void ForgetDirectoryDescriptor(int fd);
void DuplicateDirectoryDescriptor(int from, int to);
std::optional<std::int64_t> SeekDirectoryDescriptor(int fd, std::int64_t offset, int whence);
int ReadDirectoryDescriptor(int fd, char* buf, int nbytes, std::int64_t* base = nullptr);

}

#endif
