#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/RunReport.hpp"
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdio>
#include <deque>
#include <exception>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <filesystem>
#include <limits>
#include <optional>
#include <cerrno>
#include <climits>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#include <io.h>
#include "prx/libc/include/WindowsVerbatimPath.hpp"
#else
#include <ctime>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/uio.h>
#include "prx/libc/include/specifics/linux/GuestFaultCopy.hpp"
#include "prx/libc/include/specifics/linux/HostMapping.hpp"
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#if defined(__x86_64__)
#include "prx/libc/include/specifics/macos/GuestFaultCopy.hpp"
#endif
#endif
#include <unistd.h>
#ifdef __linux__
#include <sys/uio.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#endif
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/FilesystemError.hpp"
#include "prx/libc/include/GuestFileName.hpp"
#include "prx/libc/include/AppArchive.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/GuestArena.hpp"

namespace {
// Guest prefixes (without leading slashes) mapped to host directories, e.g. save-data mount points:
// the PS5 hands the title a short mount point ("/savedata0") whose files live under _sd/<dir name>.
struct PathAliases {
    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> entries;
    std::vector<std::string> blocked;
    std::vector<std::pair<std::string, PathProvider>> providers;
    std::atomic<std::uint64_t> generation{0};
};

PathAliases& Aliases() {
    static auto* aliases = new PathAliases;
    return *aliases;
}

std::size_t HostPageSize() {
    static const std::size_t size = [] {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        return static_cast<std::size_t>(info.dwPageSize);
#else
        const long value = sysconf(_SC_PAGESIZE);
        if (value <= 0) throw std::runtime_error("cannot query the host page size");
        return static_cast<std::size_t>(value);
#endif
    }();
    return size;
}

struct RestoreErrno {
    int value = errno;
    ~RestoreErrno() { errno = value; }
};

#ifdef _WIN32
bool OnHostStack(std::uintptr_t start, std::size_t bytes) {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto low = reinterpret_cast<std::uintptr_t>(tib->StackLimit);
    const auto high = reinterpret_cast<std::uintptr_t>(tib->StackBase);
    if (start < low || start >= high || bytes > high - start) return false;
    return !GuestArena::GuestArenaContains_nid_postfix(reinterpret_cast<const void*>(start), bytes) || GuestArena::GuestArenaHostRegionOverlaps_nid_postfix(start, bytes);
}
#endif

bool CopyGuestBytes(void* destination, const void* source, std::size_t bytes, bool prepare = true) {
    const RestoreErrno restore;
    if (prepare) GuestArena::GuestArenaPrepareHostRead_nid_no_patch(source, bytes);
#ifdef _WIN32
    if (GuestArena::GuestArenaCopyOwned_nid_no_patch(reinterpret_cast<std::uintptr_t>(source), destination, bytes)) return true;
    if (OnHostStack(reinterpret_cast<std::uintptr_t>(source), bytes) && GuestArena::GuestArenaCopyGuarded_nid_no_patch(reinterpret_cast<std::uintptr_t>(source), destination, bytes)) return true;
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), source, destination, bytes, &copied) != 0 && copied == bytes;
#elif defined(__linux__)
#if defined(__x86_64__)
    if (GuestFaultCopy::Ready()) return GuestFaultCopy::Copy(destination, source, bytes);
#endif
    iovec local{destination, bytes};
    iovec remote{const_cast<void*>(source), bytes};
    const int saved = errno;
    const auto copied = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (copied < 0 && errno != EFAULT) throw std::runtime_error("guest path: process_vm_readv failed with errno " + std::to_string(errno));
    errno = saved;
    return copied >= 0 && static_cast<std::size_t>(copied) == bytes;
#elif defined(__APPLE__)
#if defined(__x86_64__)
    if (GuestFaultCopy::Ready()) return GuestFaultCopy::Copy(destination, source, bytes);
#endif
    mach_vm_size_t copied = 0;
    return mach_vm_read_overwrite(mach_task_self(), reinterpret_cast<mach_vm_address_t>(source), bytes,
               reinterpret_cast<mach_vm_address_t>(destination), &copied) == KERN_SUCCESS && copied == bytes;
#else
    if (destination == nullptr || source == nullptr) return false;
    std::memcpy(destination, source, bytes);
    return true;
#endif
}

std::string TrimSlashes(const char* path) {
    std::string s(path);
    std::size_t start = 0;
    while (start < s.size() && (s[start] == '/' || s[start] == '\\')) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && (s[end - 1] == '/' || s[end - 1] == '\\')) {
        --end;
    }
    return s.substr(start, end - start);
}

bool SameName(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    const auto fold = [](unsigned char value) { return value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value; };
    for (std::size_t i = 0; i < left.size(); ++i) if (fold(left[i]) != fold(right[i])) return false;
    return true;
}

bool HasPrefix(const std::string& path, const std::string& prefix) {
    return path.size() >= prefix.size() && SameName(std::string_view(path).substr(0, prefix.size()), prefix) &&
           (path.size() == prefix.size() || path[prefix.size()] == '/');
}

std::filesystem::path RelinkedModuleName(std::filesystem::path path) {
    path += ".guest.prx";
    return path;
}

struct NameMatch {
    std::string name;
    std::optional<std::filesystem::path> path;
    bool ambiguous = false;
    bool stem = false;
};

std::string_view NameStem(std::string_view name) {
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
}

bool SameRelinkedStem(std::string_view filename, std::string_view name) {
    constexpr std::string_view suffix = ".guest.prx";
    if (filename.size() <= suffix.size() || !SameName(filename.substr(filename.size() - suffix.size()), suffix)) return false;
    return SameName(NameStem(filename.substr(0, filename.size() - suffix.size())), NameStem(name));
}

#ifdef _WIN32
bool CaseInsensitiveDirectoryWindows(const std::filesystem::path& directory) {
    const auto handle = CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    const std::unique_ptr<void, decltype(&CloseHandle)> owner(handle, &CloseHandle);
    struct { ULONG flags; } information{};
    constexpr auto caseSensitiveInfo = static_cast<FILE_INFO_BY_HANDLE_CLASS>(23);
    if (GetFileInformationByHandleEx(handle, caseSensitiveInfo, &information, sizeof(information)))
        return (information.flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR) == 0;
    const auto error = GetLastError();
    return error == ERROR_CALL_NOT_IMPLEMENTED || error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED ||
        error == ERROR_INVALID_FUNCTION;
}

std::error_code MatchNamesWindows(const std::filesystem::path& directory, std::span<NameMatch> names) {
    for (auto& name : names) {
        const auto pattern = directory / name.name;
        WIN32_FIND_DATAW data{};
        const auto handle = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
        if (handle == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES) continue;
            return {static_cast<int>(error), std::system_category()};
        }
        const std::unique_ptr<void, decltype(&FindClose)> owner(handle, &FindClose);
        do {
            const auto filename = std::filesystem::path(data.cFileName);
            if (!SameName(filename.string(), name.name)) continue;
            name.ambiguous = name.ambiguous || name.path.has_value();
            name.path = directory / filename;
        } while (FindNextFileW(handle, &data));
        const auto error = GetLastError();
        if (error != ERROR_NO_MORE_FILES) return {static_cast<int>(error), std::system_category()};
    }
    return {};
}
#endif

std::error_code MatchNames(const std::filesystem::path& directory, std::span<NameMatch> names) {
#ifdef _WIN32
    bool stem = false;
    for (const auto& name : names) stem = stem || name.stem;
    if (!stem && CaseInsensitiveDirectoryWindows(directory)) return MatchNamesWindows(directory, names);
#endif
    std::error_code error;
    std::filesystem::directory_iterator entry(directory.empty() ? std::filesystem::path(".") : directory, error), end;
    for (; !error && entry != end; entry.increment(error)) {
        const auto filename = entry->path().filename().string();
        for (auto& name : names) {
            if (name.stem) {
                std::error_code status;
                if (!SameRelinkedStem(filename, name.name) || !entry->is_regular_file(status) || status) continue;
                if (!name.path || filename.size() < name.path->filename().string().size()) name.path = directory / entry->path().filename();
                continue;
            }
            if (!SameName(filename, name.name)) continue;
            name.ambiguous = name.ambiguous || name.path.has_value();
            name.path = directory / entry->path().filename();
        }
    }
    return error;
}

std::filesystem::path MatchedModuleOrPath(const std::filesystem::path& path, const std::filesystem::path& relinked, const NameMatch& match) {
    if (match.ambiguous) throw GuestPathAmbiguityError("Ambiguous case-insensitive guest path: " + relinked.string());
    std::error_code error;
    return match.path && std::filesystem::is_regular_file(*match.path, error) ? *match.path : path;
}

bool IsUnconvertedModule(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) return false;
    std::array<unsigned char, 18> header{};
    std::ifstream file(path, std::ios::binary);
    file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    const auto size = file.gcount();
    if (size < 4) return false;
    const std::array<unsigned char, 4> magic{header[0], header[1], header[2], header[3]};
    if (magic == std::array<unsigned char, 4>{0x4f, 0x15, 0x3d, 0x1d} ||
        magic == std::array<unsigned char, 4>{0x54, 0x14, 0xf5, 0xee}) return true;
    return size == static_cast<std::streamsize>(header.size()) &&
        magic == std::array<unsigned char, 4>{0x7f, 'E', 'L', 'F'} &&
        header[4] == 2 && header[5] == 1 && header[16] == 0x18 && header[17] == 0xfe;
}

enum class ModuleLookup { None, Fallback, PreferRelinked };

std::filesystem::path PathOrRelinkedModule(const std::filesystem::path& path, ModuleLookup mode) {
    if (mode == ModuleLookup::None) return path;
    std::error_code error;
    if (!std::filesystem::exists(std::filesystem::symlink_status(path, error))) return RelinkedModulePath_nid_no_patch(path);
    if (mode == ModuleLookup::PreferRelinked && IsUnconvertedModule(path)) {
        const auto relinked = RelinkedModuleName(path);
        if (std::filesystem::is_regular_file(relinked, error)) return relinked;
        NameMatch names[] = {{relinked.filename().string()}};
        const auto parent = relinked.parent_path().empty() ? std::filesystem::path(".") : relinked.parent_path();
        MatchNames(parent, names);
        return MatchedModuleOrPath(path, relinked, names[0]);
    }
    return path;
}

std::vector<std::string> SplitNames(std::string_view text) {
    std::vector<std::string> names;
    while (!text.empty()) {
        const auto separator = text.find('/');
        names.emplace_back(text.substr(0, separator));
        if (separator == std::string_view::npos) break;
        text.remove_prefix(separator + 1);
        if (text.empty()) names.emplace_back();
    }
    return names;
}

std::string JoinNames(const std::vector<std::string>& names) {
    std::string joined;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) joined += '/';
        joined += names[i];
    }
    return joined;
}

std::filesystem::path Child(std::filesystem::path parent, const std::string& name) {
    parent /= "";
    parent += GuestFileName::ToHost(name);
    return parent;
}

std::filesystem::path StripTrailingSeparators(std::filesystem::path path) {
    while (!path.has_filename() && path.has_relative_path()) path = path.parent_path();
    return path;
}

std::filesystem::path StripVerbatimPrefix(std::filesystem::path path) {
#ifdef _WIN32
    auto native = path.native();
    if (native.starts_with(LR"(\\?\UNC\)")) {
        native.replace(0, 8, LR"(\\)");
        return std::filesystem::path(std::move(native));
    }
    if (native.starts_with(LR"(\\?\)")) {
        native.erase(0, 4);
        return std::filesystem::path(std::move(native));
    }
#endif
    return path;
}

#ifdef _WIN32
std::filesystem::path ExpandWindowsLongPath(const std::filesystem::path& path) {
    if (path.empty()) return path;
    std::filesystem::path existing = StripTrailingSeparators(StripVerbatimPrefix(path));
    std::vector<std::filesystem::path> tail;
    for (;;) {
        std::error_code verbatimError;
        const auto query = NativeVerbatimPath_nid_no_patch(existing, verbatimError);
        const auto& probe = verbatimError ? existing : query;
        const DWORD required = GetLongPathNameW(probe.c_str(), nullptr, 0);
        if (required != 0) {
            std::wstring expanded(required, L'\0');
            const DWORD written = GetLongPathNameW(probe.c_str(), expanded.data(), required);
            if (written != 0 && written < required) {
                expanded.resize(written);
                auto result = StripVerbatimPrefix(std::filesystem::path(std::move(expanded)));
                for (auto it = tail.rbegin(); it != tail.rend(); ++it) result /= *it;
                return result;
            }
        }
        const auto parent = existing.parent_path();
        if (parent.empty() || parent == existing) return StripVerbatimPrefix(path);
        if (!existing.filename().empty()) tail.push_back(existing.filename());
        existing = parent;
    }
}
#endif

std::filesystem::path NormalizeRoot(const std::filesystem::path& root) {
    const RestoreErrno restore;
    const auto stripped = StripVerbatimPrefix(root);
    std::error_code error;
    auto canonical = std::filesystem::weakly_canonical(stripped, error);
    if (error) {
        error.clear();
        canonical = std::filesystem::absolute(stripped, error).lexically_normal();
    }
    auto normalized = StripTrailingSeparators(StripVerbatimPrefix(std::move(canonical)));
#ifdef _WIN32
    normalized = StripTrailingSeparators(ExpandWindowsLongPath(normalized));
#endif
    return normalized;
}

bool IsWithinNormalizedRoot(const std::filesystem::path& candidate, const std::filesystem::path& normalizedRoot) {
    const auto target = StripTrailingSeparators(StripVerbatimPrefix(candidate));
    const auto relative = target.lexically_relative(normalizedRoot);
    if (!relative.empty() && *relative.begin() != "..") return true;
#ifdef _WIN32
    const auto matchesRoot = [&](const std::filesystem::path& value) {
        auto rootIt = normalizedRoot.begin();
        auto targetIt = value.begin();
        for (; rootIt != normalizedRoot.end(); ++rootIt, ++targetIt) {
            if (targetIt == value.end()) return false;
            if (!SameName(rootIt->string(), targetIt->string())) return false;
        }
        return true;
    };
    if (matchesRoot(target)) return true;
    const auto expanded = StripTrailingSeparators(ExpandWindowsLongPath(target));
    return matchesRoot(expanded);
#else
    return false;
#endif
}

bool IsWithinAnyRoot(const std::filesystem::path& candidate, const std::vector<std::filesystem::path>& roots) {
    for (const auto& root : roots) {
        if (IsWithinNormalizedRoot(candidate, root)) return true;
    }
    return false;
}

#ifdef _WIN32
bool IsVolumeDeviceMountTarget(const std::wstring& value) {
    constexpr std::wstring_view prefix = LR"(\Device\Volume{)";
    constexpr std::size_t guidLength = 36;
    if (value.size() != prefix.size() + guidLength + 2) return false;
    auto lowerAscii = [](wchar_t ch) {
        return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
    };
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (lowerAscii(value[i]) != lowerAscii(prefix[i])) return false;
    }
    if (value[prefix.size() + guidLength] != L'}' || value.back() != L'\\') return false;
    for (std::size_t i = 0; i < guidLength; ++i) {
        const wchar_t ch = value[prefix.size() + i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != L'-') return false;
        } else {
            const bool hex = (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F');
            if (!hex) return false;
        }
    }
    return true;
}
#endif

bool ReadSymlinkEntry(const std::filesystem::path& path, std::filesystem::path& target, bool& isSymlink, bool allowVolumeMount = false) {
    const RestoreErrno restore;
    isSymlink = false;
    std::error_code error;
#ifdef _WIN32
    std::error_code verbatimError;
    const auto verbatim = NativeVerbatimPath_nid_no_patch(path, verbatimError);
    const auto& queryPath = verbatimError ? path : verbatim;
    const DWORD attributes = GetFileAttributesW(queryPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return true;
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) return true;
    const auto read = std::filesystem::read_symlink(queryPath, error);
    if (!error) {
        target = StripVerbatimPrefix(read);
        isSymlink = true;
        return true;
    }
    const HANDLE handle = CreateFileW(queryPath.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    FILE_ATTRIBUTE_TAG_INFO tagInfo{};
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo))) {
        CloseHandle(handle);
        return false;
    }
    if ((tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 || !IsReparseTagNameSurrogate(tagInfo.ReparseTag)) {
        CloseHandle(handle);
        return true;
    }
    if (tagInfo.ReparseTag == IO_REPARSE_TAG_SYMLINK || tagInfo.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        std::array<std::byte, MAXIMUM_REPARSE_DATA_BUFFER_SIZE> data{};
        DWORD size = 0;
        const BOOL ok = DeviceIoControl(handle, FSCTL_GET_REPARSE_POINT, nullptr, 0, data.data(), static_cast<DWORD>(data.size()), &size, nullptr);
        CloseHandle(handle);
        if (!ok) return false;
        const auto extractName = [&](std::size_t headerSize, USHORT offset, USHORT length, bool stripNtPrefix, std::wstring& out) {
            const std::size_t begin = headerSize + offset;
            if (length == 0 || length % sizeof(wchar_t) != 0 || begin + length > size) return false;
            out.resize(length / sizeof(wchar_t));
            std::memcpy(out.data(), data.data() + begin, length);
            if (stripNtPrefix) {
                if (out.starts_with(LR"(\??\UNC\)") || out.starts_with(LR"(\\?\UNC\)")) out.replace(0, 8, LR"(\\)");
                else if (out.starts_with(LR"(\??\)") || out.starts_with(LR"(\\?\)")) out.erase(0, 4);
            }
            return !out.empty();
        };
        const auto isAbsoluteDriveOrUnc = [](const std::wstring& value) {
            if (value.size() >= 3 &&
                ((value[0] >= L'A' && value[0] <= L'Z') || (value[0] >= L'a' && value[0] <= L'z')) &&
                value[1] == L':' && (value[2] == L'\\' || value[2] == L'/')) {
                return true;
            }
            return value.size() >= 3 && value[0] == L'\\' && value[1] == L'\\' &&
                value[2] != L'\\' && value[2] != L'?' && value[2] != L'.';
        };
        if (tagInfo.ReparseTag == IO_REPARSE_TAG_SYMLINK) {
            struct SymlinkHeader {
                ULONG tag;
                USHORT dataLength;
                USHORT reserved;
                USHORT substituteNameOffset;
                USHORT substituteNameLength;
                USHORT printNameOffset;
                USHORT printNameLength;
                ULONG flags;
            } header{};
            if (size < sizeof(header)) return false;
            std::memcpy(&header, data.data(), sizeof(header));
            if (header.tag != IO_REPARSE_TAG_SYMLINK) return false;
            const bool relative = (header.flags & 1u) != 0;
            std::wstring linkTarget;
            const bool extracted = relative
                ? extractName(sizeof(header), header.substituteNameOffset, header.substituteNameLength, false, linkTarget)
                : extractName(sizeof(header), header.substituteNameOffset, header.substituteNameLength, true, linkTarget);
            if (!extracted) return false;
            if (!relative && !isAbsoluteDriveOrUnc(linkTarget)) return false;
            target = StripVerbatimPrefix(std::filesystem::path(std::move(linkTarget)));
            isSymlink = true;
            return true;
        }
        struct MountPointHeader {
            ULONG tag;
            USHORT dataLength;
            USHORT reserved;
            USHORT substituteNameOffset;
            USHORT substituteNameLength;
            USHORT printNameOffset;
            USHORT printNameLength;
        } header{};
        if (size < sizeof(header)) return false;
        std::memcpy(&header, data.data(), sizeof(header));
        if (header.tag != IO_REPARSE_TAG_MOUNT_POINT) return false;
        std::wstring junctionTarget;
        if (!extractName(sizeof(header), header.substituteNameOffset, header.substituteNameLength, true, junctionTarget)) {
            return false;
        }
        if (allowVolumeMount && IsVolumeDeviceMountTarget(junctionTarget)) return true;
        if (!isAbsoluteDriveOrUnc(junctionTarget)) return false;
        target = StripVerbatimPrefix(std::filesystem::path(std::move(junctionTarget)));
        isSymlink = true;
        return true;
    }
    CloseHandle(handle);
    return false;
#else
    (void)allowVolumeMount;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error) return true;
    if (!std::filesystem::is_symlink(status)) return true;
    const auto read = std::filesystem::read_symlink(path, error);
    if (error) return false;
    target = read;
    isSymlink = true;
    return true;
#endif
}

std::optional<std::vector<std::filesystem::path>> StripLexicalPrefix(
    const std::filesystem::path& base, const std::filesystem::path& candidate) {
    if (base.empty()) return std::nullopt;
    auto baseIt = base.begin();
    auto candIt = candidate.begin();
    for (; baseIt != base.end(); ++baseIt, ++candIt) {
        if (candIt == candidate.end()) return std::nullopt;
#ifdef _WIN32
        if (!SameName(baseIt->string(), candIt->string())) return std::nullopt;
#else
        if (*baseIt != *candIt) return std::nullopt;
#endif
    }
    std::vector<std::filesystem::path> remainder;
    for (; candIt != candidate.end(); ++candIt) {
        if (!candIt->empty() && *candIt != ".") remainder.push_back(*candIt);
    }
    return remainder;
}

std::error_code CheckContainedUnderRoots(
    const std::filesystem::path& rawBase,
    const std::filesystem::path& candidate,
    const std::vector<std::filesystem::path>& allowedRoots,
    const std::optional<std::pair<std::filesystem::path, std::filesystem::path>>& remappedPrefix = std::nullopt,
    bool followFinal = true) {
    const RestoreErrno restore;
    constexpr unsigned MaxSymlinkHops = 40;
    const auto strippedCandidate = StripVerbatimPrefix(candidate);
    const bool hasTrailingSeparator = !strippedCandidate.has_filename() && strippedCandidate.has_relative_path();
    const auto cleanCandidate = StripTrailingSeparators(strippedCandidate);
    std::filesystem::path current;
    std::deque<std::filesystem::path> pending;
    bool enteredAllowedRoot = false;
    const auto strippedBase = StripTrailingSeparators(StripVerbatimPrefix(rawBase));
    if (const auto relativeToBase = StripLexicalPrefix(strippedBase, cleanCandidate)) {
        current = NormalizeRoot(strippedBase);
        enteredAllowedRoot = IsWithinAnyRoot(current, allowedRoots);
        for (const auto& part : *relativeToBase) {
            pending.push_back(part);
        }
    } else {
        std::error_code absError;
        const auto absolute = cleanCandidate.is_absolute() ? cleanCandidate : std::filesystem::absolute(cleanCandidate, absError);
        current = absolute.root_path();
        for (const auto& part : absolute.relative_path()) {
            if (!part.empty() && part != ".") pending.push_back(part);
        }
        enteredAllowedRoot = IsWithinAnyRoot(current, allowedRoots);
    }
    unsigned hops = 0;
    while (!pending.empty()) {
        const auto part = std::move(pending.front());
        pending.pop_front();
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (current.has_relative_path()) current = current.parent_path();
            if (IsWithinAnyRoot(current, allowedRoots)) enteredAllowedRoot = true;
            else if (enteredAllowedRoot) return std::make_error_code(std::errc::permission_denied);
            continue;
        }
        current /= part;
        const bool insideNow = IsWithinAnyRoot(current, allowedRoots);
        if (insideNow) enteredAllowedRoot = true;
        std::filesystem::path probePath = current;
        if (remappedPrefix) {
            const auto rel = current.lexically_relative(remappedPrefix->first);
            if (!rel.empty() && *rel.begin() != "..") {
                probePath = rel == "." ? remappedPrefix->second : remappedPrefix->second / rel;
            }
        }
        if (!followFinal && pending.empty() && !hasTrailingSeparator) {
            if (!insideNow) return std::make_error_code(std::errc::permission_denied);
            break;
        }
        std::filesystem::path target;
        bool isSymlink = false;
        bool allowVolumeMount = false;
#ifdef _WIN32
        const auto normalizedProbe = NormalizeRoot(probePath);
        const auto samePath = [](const std::filesystem::path& left, const std::filesystem::path& right) {
            const auto remainder = StripLexicalPrefix(left, right);
            return remainder && remainder->empty();
        };
        for (const auto& allowed : allowedRoots) {
            if (samePath(normalizedProbe, allowed) || samePath(normalizedProbe, NormalizeRoot(allowed / "app0"))) {
                allowVolumeMount = true;
                break;
            }
        }
#endif
        if (!ReadSymlinkEntry(probePath, target, isSymlink, allowVolumeMount)) return std::make_error_code(std::errc::permission_denied);
        if (!isSymlink) continue;
        if (enteredAllowedRoot && !insideNow) return std::make_error_code(std::errc::permission_denied);
        if (++hops > MaxSymlinkHops) {
            if (enteredAllowedRoot && insideNow) {
                if (pending.empty() && !hasTrailingSeparator) return {};
                return std::make_error_code(std::errc::too_many_symbolic_link_levels);
            }
            return std::make_error_code(std::errc::permission_denied);
        }
        if (target.is_absolute() || target.has_root_name() || target.has_root_directory()) {
            current = target.root_path();
            enteredAllowedRoot = IsWithinAnyRoot(current, allowedRoots);
            std::vector<std::filesystem::path> parts;
            for (const auto& item : target.relative_path()) {
                if (!item.empty() && item != ".") parts.push_back(item);
            }
            for (auto it = parts.rbegin(); it != parts.rend(); ++it) pending.push_front(std::move(*it));
        } else {
            current = current.parent_path();
            std::vector<std::filesystem::path> parts;
            for (const auto& item : target) {
                if (!item.empty() && item != ".") parts.push_back(item);
            }
            for (auto it = parts.rbegin(); it != parts.rend(); ++it) pending.push_front(std::move(*it));
        }
    }
    if (!IsWithinAnyRoot(current, allowedRoots)) return std::make_error_code(std::errc::permission_denied);
    return {};
}

std::filesystem::path ResolveHostPathCandidate(std::filesystem::path root, const std::vector<std::string>& relative, ModuleLookup module = ModuleLookup::None) {
    const auto direct = Child(root, JoinNames(relative));
    std::error_code error;
    auto first = relative.begin();
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(direct.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) return module == ModuleLookup::PreferRelinked ? PathOrRelinkedModule(direct, module) : direct;
    const auto failure = GetLastError();
    const bool missing = attributes == INVALID_FILE_ATTRIBUTES && (failure == ERROR_FILE_NOT_FOUND || failure == ERROR_PATH_NOT_FOUND);
    if (!missing && std::filesystem::exists(direct, error)) return module == ModuleLookup::PreferRelinked ? PathOrRelinkedModule(direct, module) : direct;
    for (auto last = relative.end(); last != relative.begin();) {
        const auto parent = Child(root, JoinNames(std::vector<std::string>(relative.begin(), std::prev(last))));
        const auto parentAttributes = GetFileAttributesW(parent.c_str());
        const bool present = parentAttributes != INVALID_FILE_ATTRIBUTES && (parentAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
        if (!present && !std::filesystem::exists(parent, error)) { --last; continue; }
        root = parent;
        first = std::prev(last);
        break;
    }
#else
    if (std::filesystem::exists(direct, error)) return module == ModuleLookup::PreferRelinked ? PathOrRelinkedModule(direct, module) : direct;
#endif
    for (auto part = first; part != relative.end(); ++part) {
        const auto candidate = Child(root, *part);
        const auto status = std::filesystem::symlink_status(candidate, error);
        if (std::filesystem::exists(status) || (error && error != std::errc::no_such_file_or_directory)) {
            root = candidate;
            continue;
        }
        const bool last = module != ModuleLookup::None && std::next(part) == relative.end();
        const auto relinked = RelinkedModuleName(candidate);
        NameMatch names[] = {{GuestFileName::ToHost(*part)}, {relinked.filename().string()}};
        error = MatchNames(root, std::span(names, last ? 2 : 1));
        if (names[0].ambiguous) throw GuestPathAmbiguityError("Ambiguous case-insensitive guest path: " + candidate.string());
        const bool matched = !error && names[0].path;
        root = matched ? *names[0].path : candidate;
        if (!last || matched) continue;
        if (std::filesystem::is_regular_file(relinked, error)) return relinked;
        return MatchedModuleOrPath(candidate, relinked, names[1]);
    }
    return PathOrRelinkedModule(root, module);
}

std::filesystem::path ResolveHostPath(const std::filesystem::path& root, const std::vector<std::string>& relative,
    const std::vector<std::filesystem::path>& allowedRoots, ModuleLookup module = ModuleLookup::None, bool followFinal = true) {
    const auto resolved = ResolveHostPathCandidate(root, relative, module);
    const auto checkRoot = root.empty() ? std::filesystem::current_path() : root;
    const auto checkTarget = root.empty() ? (checkRoot / resolved) : resolved;
    if (const auto containmentError = CheckContainedUnderRoots(checkRoot, checkTarget, allowedRoots, std::nullopt, followFinal)) {
        throw std::filesystem::filesystem_error("Guest path escapes root", resolved, containmentError);
    }
    return resolved;
}

thread_local bool g_treeWalkCrossAlias = false;
thread_local const char* g_resolutionBase = nullptr;

std::vector<std::filesystem::path> AllAllowedRootsLocked(const std::filesystem::path& normalizedSandboxRoot, const PathAliases& aliases) {
    std::vector<std::filesystem::path> roots;
    roots.reserve(1 + aliases.entries.size());
    roots.push_back(normalizedSandboxRoot);
    for (const auto& [prefix, host] : aliases.entries) {
        roots.push_back(NormalizeRoot(host));
    }
    return roots;
}

std::optional<std::filesystem::path> ResolveAlias(const std::filesystem::path& normalizedSandboxRoot, const std::string& guestPath, ModuleLookup module, bool followFinal = true, std::vector<std::filesystem::path>* allowedRootsOut = nullptr) {
    const auto relative = TrimSlashes(guestPath.c_str());
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    for (const auto& prefix : aliases.blocked) {
        if (HasPrefix(relative, prefix))
            throw std::filesystem::filesystem_error("Guest mount is unavailable", guestPath, std::make_error_code(std::errc::no_such_file_or_directory));
    }
    for (const auto& [prefix, host] : aliases.entries) {
        if (!HasPrefix(relative, prefix)) continue;
        const auto allowedRoots = g_treeWalkCrossAlias
            ? AllAllowedRootsLocked(normalizedSandboxRoot, aliases)
            : std::vector<std::filesystem::path>{NormalizeRoot(host), normalizedSandboxRoot};
        if (allowedRootsOut != nullptr) *allowedRootsOut = allowedRoots;
        if (relative.size() == prefix.size()) {
            const auto result = std::filesystem::path(host).make_preferred();
            const auto resolved = PathOrRelinkedModule(result, module);
            if (const auto containmentError = CheckContainedUnderRoots(host, resolved, allowedRoots, std::nullopt, followFinal)) {
                throw std::filesystem::filesystem_error("Guest path escapes root", resolved, containmentError);
            }
            return resolved;
        }
        if (guestPath.back() == '/') {
            auto result = ResolveHostPath(host, SplitNames(std::string_view(relative).substr(prefix.size() + 1)), allowedRoots).make_preferred();
            result /= "";
            const auto resolved = PathOrRelinkedModule(result, module);
            if (const auto containmentError = CheckContainedUnderRoots(host, resolved, allowedRoots, std::nullopt, followFinal)) {
                throw std::filesystem::filesystem_error("Guest path escapes root", resolved, containmentError);
            }
            return resolved;
        }
        return ResolveHostPath(host, SplitNames(std::string_view(relative).substr(prefix.size() + 1)), allowedRoots, module, followFinal).make_preferred();
    }
    return std::nullopt;
}

#ifdef _WIN32
std::optional<std::filesystem::path> FinalDirectoryPath(const std::filesystem::path& path, bool& notDirectory);
#endif
std::filesystem::path InitialWorkingDirectory() {
    const auto current = std::filesystem::current_path();
#ifdef _WIN32
    std::error_code error;
    const auto canonical = std::filesystem::canonical(current, error);
    if (!error) return canonical;
    bool notDirectory = false;
    if (const auto final = FinalDirectoryPath(current, notDirectory)) return *final;
#endif
    return std::filesystem::canonical(current);
}
struct WorkingDirectory {
    std::mutex mutex;
    const std::filesystem::path root = InitialWorkingDirectory();
    const std::filesystem::path normalizedRoot = NormalizeRoot(root);
    std::filesystem::path current = root;
};
WorkingDirectory& Directories() {
    static auto* state = new WorkingDirectory;
    return *state;
}
std::vector<std::filesystem::path> AllowedRootsForHostPath(const std::filesystem::path& base) {
    std::vector<std::filesystem::path> roots;
    const auto normalizedBase = NormalizeRoot(base);
    const auto& sandboxRoot = Directories().normalizedRoot;
    const bool inSandbox = IsWithinNormalizedRoot(normalizedBase, sandboxRoot);
    if (inSandbox) {
        roots.push_back(sandboxRoot);
    }
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    for (const auto& [prefix, host] : aliases.entries) {
        const auto normalizedAlias = NormalizeRoot(host);
        if (IsWithinNormalizedRoot(normalizedBase, normalizedAlias)) {
            roots.push_back(normalizedAlias);
        }
    }
    if (!inSandbox && !roots.empty()) {
        roots.push_back(sandboxRoot);
    }
    return roots;
}
std::optional<std::filesystem::path> ProvidedPath(const WorkingDirectory& state, const std::vector<std::string>& names, bool followFinal = true) {
    const auto relative = TrimSlashes(JoinNames(names).c_str());
    PathProvider provide = nullptr;
    {
        auto& aliases = Aliases();
        std::lock_guard lock(aliases.mutex);
        for (const auto& [path, provider] : aliases.providers) {
            if (SameName(relative, path)) provide = provider;
        }
    }
    if (provide == nullptr) return std::nullopt;
    const auto supplied = ResolveHostPath(state.root, names, {state.normalizedRoot}, ModuleLookup::None, followFinal).make_preferred();
    std::error_code error;
    if (!followFinal) {
#ifdef _WIN32
        std::error_code verbatimError;
        const auto verbatim = NativeVerbatimPath_nid_no_patch(supplied, verbatimError);
        const auto& target = verbatimError ? supplied : verbatim;
        const DWORD attributes = GetFileAttributesW(target.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) return supplied;
        const DWORD lastError = GetLastError();
        if (lastError != ERROR_FILE_NOT_FOUND && lastError != ERROR_PATH_NOT_FOUND) return supplied;
#else
        const auto status = std::filesystem::symlink_status(supplied, error);
        if (std::filesystem::exists(status) || (error && status.type() != std::filesystem::file_type::not_found)) return supplied;
#endif
    } else if (std::filesystem::exists(supplied, error) || error) {
        return supplied;
    }
    auto provided = provide(state.root);
    if (provided.empty()) return std::nullopt;
    return provided.make_preferred();
}
bool FitsHostPath(const std::filesystem::path& path) {
#ifdef _WIN32
    return true;
#else
    return path.native().size() < PATH_MAX;
#endif
}
std::filesystem::path ShortHostPath(const WorkingDirectory& state, const std::filesystem::path& path) {
    if (FitsHostPath(path)) return path;
    const auto relative = path.lexically_relative(state.root);
    return relative.empty() || *relative.begin() == ".." ? path : relative;
}
std::filesystem::path HostPath(WorkingDirectory& state, const std::vector<std::string>& names, ModuleLookup module = ModuleLookup::None, bool followFinal = true, std::vector<std::filesystem::path>* allowedRootsOut = nullptr) {
    if (auto aliased = ResolveAlias(state.normalizedRoot, JoinNames(names), module, followFinal, allowedRootsOut)) return *aliased;
    if (auto provided = ProvidedPath(state, names, followFinal)) {
        if (allowedRootsOut != nullptr) *allowedRootsOut = {state.normalizedRoot};
        return *provided;
    }
    const std::vector<std::filesystem::path> allowedRoots{state.normalizedRoot};
    if (allowedRootsOut != nullptr) *allowedRootsOut = allowedRoots;
    if (!FitsHostPath(Child(state.root, JoinNames(names)))) return ResolveHostPath({}, names, allowedRoots, module, followFinal);
    return ResolveHostPath(state.root, names, allowedRoots, module, followFinal).make_preferred();
}
void RequireDirectoryAt(const std::filesystem::path& host, bool archived) {
    std::error_code error;
#ifdef _WIN32
    const auto hostStatus = [](const std::filesystem::path& path, std::error_code& failure) {
        std::error_code verbatimError;
        const auto verbatim = NativeVerbatimPath_nid_no_patch(path, verbatimError);
        return std::filesystem::status(verbatimError ? path : verbatim, failure);
    };
    const auto status = hostStatus(host, error);
#else
    const auto status = std::filesystem::status(host, error);
#endif
    if (std::filesystem::is_directory(status)) {
#ifndef _WIN32
        if (::access(host.c_str(), X_OK) != 0 && errno == EACCES)
            throw std::filesystem::filesystem_error("Guest path component is not searchable", host, std::make_error_code(std::errc::permission_denied));
#endif
        return;
    }
    if (!error) error = std::make_error_code(std::filesystem::exists(status) ? std::errc::not_a_directory : std::errc::no_such_file_or_directory);
    if (archived && error == std::errc::no_such_file_or_directory) {
        if (AppArchiveHasDirectory_nid_no_patch(host) && AppArchiveOnly_nid_no_patch(host)) return;
        if (AppArchiveHasFilePrefix_nid_no_patch(host)) error = std::make_error_code(std::errc::not_a_directory);
    }
#ifdef _WIN32
    if (error == std::errc::no_such_file_or_directory) {
        for (auto prefix = host.parent_path(); prefix.has_relative_path(); prefix = prefix.parent_path()) {
            std::error_code prefixError;
            const auto prefixStatus = hostStatus(prefix, prefixError);
            if (!std::filesystem::exists(prefixStatus)) continue;
            if (!std::filesystem::is_directory(prefixStatus)) error = std::make_error_code(std::errc::not_a_directory);
            break;
        }
    }
#endif
    throw std::filesystem::filesystem_error("Guest path component is not a directory", host, error);
}
void RequireHostDirectory(WorkingDirectory& state, const std::vector<std::string>& names, bool archived) {
    RequireDirectoryAt(HostPath(state, names), archived);
}
void RejectNonDirectory(const std::filesystem::path& host, bool archived) {
    auto target = host;
    while (!target.has_filename() && target.has_relative_path()) target = target.parent_path();
    std::error_code error;
    const auto status = std::filesystem::status(target, error);
    if (std::filesystem::is_directory(status)) return;
    if (std::filesystem::exists(status) ||
        (archived && AppArchiveOnly_nid_no_patch(target) && !AppArchiveHasDirectory_nid_no_patch(target)))
        throw std::filesystem::filesystem_error("Guest path with a trailing slash is not a directory", host, std::make_error_code(std::errc::not_a_directory));
}
#ifdef _WIN32
static bool SameDirectoryIdentity(const std::filesystem::path& left, const std::filesystem::path& right) {
    const auto identity = [](const std::filesystem::path& path, BY_HANDLE_FILE_INFORMATION& information) {
        std::error_code error;
        const auto verbatim = NativeVerbatimPath_nid_no_patch(path, error);
        const auto handle = CreateFileW((error ? path : verbatim).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        const std::unique_ptr<void, decltype(&CloseHandle)> owner(handle, &CloseHandle);
        return GetFileInformationByHandle(handle, &information) != 0;
    };
    BY_HANDLE_FILE_INFORMATION leftInformation{};
    BY_HANDLE_FILE_INFORMATION rightInformation{};
    if (!identity(left, leftInformation) || !identity(right, rightInformation)) return false;
    return leftInformation.dwVolumeSerialNumber == rightInformation.dwVolumeSerialNumber &&
        leftInformation.nFileIndexHigh == rightInformation.nFileIndexHigh &&
        leftInformation.nFileIndexLow == rightInformation.nFileIndexLow;
}
#endif
static std::optional<std::filesystem::path> RelativeComponents(const std::filesystem::path& host, const std::filesystem::path& root) {
    auto hostPart = host.begin();
#ifdef _WIN32
    bool folded = false;
#endif
    for (auto rootPart = root.begin(); rootPart != root.end(); ++rootPart) {
        if (rootPart->empty()) continue;
        if (hostPart == host.end()) return std::nullopt;
#ifdef _WIN32
        const auto& left = hostPart->native();
        const auto& right = rootPart->native();
        if (left != right) {
            if (CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(), static_cast<int>(right.size()), TRUE) != CSTR_EQUAL) return std::nullopt;
            folded = true;
        }
#else
        if (*hostPart != *rootPart) return std::nullopt;
#endif
        ++hostPart;
    }
#ifdef _WIN32
    if (folded) {
        auto hostPrefix = host;
        std::size_t remaining = 0;
        for (auto part = hostPart; part != host.end(); ++part) ++remaining;
        for (std::size_t index = 0; index < remaining; ++index) hostPrefix = hostPrefix.parent_path();
        if (!SameDirectoryIdentity(hostPrefix, root)) return std::nullopt;
    }
#endif
    std::filesystem::path relative;
    for (; hostPart != host.end(); ++hostPart) relative /= *hostPart;
    return relative;
}
#ifdef _WIN32
static std::optional<std::filesystem::path> LongHostPath(const std::filesystem::path& path) {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD requested = static_cast<DWORD>(buffer.size());
        const DWORD length = ::GetLongPathNameW(path.c_str(), buffer.data(), requested);
        if (length == 0) return std::nullopt;
        buffer.resize(length);
        if (length < requested) return std::filesystem::path(buffer);
    }
}
#endif
static std::optional<std::filesystem::path> HostRelative(const std::filesystem::path& host, const std::filesystem::path& root) {
    if (const auto relative = RelativeComponents(host, root)) return relative;
#ifdef _WIN32
    if (host.native().find(L'~') == std::wstring::npos && root.native().find(L'~') == std::wstring::npos) return std::nullopt;
    const auto longHost = LongHostPath(host);
    const auto longRoot = LongHostPath(root);
    if (!longHost || !longRoot) return std::nullopt;
    return RelativeComponents(*longHost, *longRoot);
#else
    return std::nullopt;
#endif
}
struct GuestSpelling {
    std::string path;
    bool anchoredRoot = false;
};
static std::optional<GuestSpelling> GuestPathOfHost(WorkingDirectory& state, const std::filesystem::path& host, const PathAliases& aliases) {
    std::optional<std::string> rootGuest;
    if (const auto relative = HostRelative(host, state.root)) { const auto spelling = GuestFileName::FromHost(relative->generic_string()); if (spelling.find('\\') == std::string::npos) rootGuest = spelling; }
    const auto shadowed = [&aliases](const std::string& guest) {
        const auto path = TrimSlashes(guest.c_str());
        for (const auto& prefix : aliases.blocked) if (HasPrefix(path, prefix)) return true;
        for (const auto& [prefix, root] : aliases.entries) if (HasPrefix(path, prefix)) return true;
        return false;
    };
    std::optional<std::string> guest;
    std::size_t longest = 0;
    const auto selected = [&aliases](const std::string& guestPath) -> const std::string* {
        for (const auto& [prefix, root] : aliases.entries) if (HasPrefix(guestPath, prefix)) return &prefix;
        return nullptr;
    };
    for (const auto& [prefix, root] : aliases.entries) {
        const std::filesystem::path aliasRoot(std::filesystem::path(root).make_preferred().native());
        const auto relative = HostRelative(host, aliasRoot);
        if (!relative) continue;
        if (guest && aliasRoot.native().size() <= longest) continue;
        const auto candidate = relative->empty() ? prefix : prefix + "/" + GuestFileName::FromHost(relative->generic_string());
        const auto forward = selected(candidate);
        if (!forward || *forward != prefix || candidate.find('\\') != std::string::npos) continue;
        longest = aliasRoot.native().size();
        guest = candidate;
    }
    if (rootGuest && !shadowed(*rootGuest)) return GuestSpelling{*rootGuest};
    if (guest) return GuestSpelling{*guest};
    if (rootGuest) return GuestSpelling{*rootGuest, true};
    return std::nullopt;
}
std::vector<std::string> WithTrailingSeparator(std::vector<std::string> names, bool trailing) {
    if (trailing && !names.empty()) names.emplace_back();
    return names;
}
std::string PathToUtf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}
struct DirectoryBase {
    std::filesystem::path host;
    std::string guest;
    std::size_t minGuestDepth = 0;
};
std::optional<DirectoryBase> GuestDirectoryForHostBase(const WorkingDirectory& state, const std::filesystem::path& base);

bool IsHostLink(const std::filesystem::path& path) {
    std::filesystem::path target;
    bool link = false;
    if (!ReadSymlinkEntry(path, target, link))
        throw std::filesystem::filesystem_error("Guest path component cannot be inspected", path, std::make_error_code(std::errc::permission_denied));
    return link;
}
bool MountedBelow(const std::string& directory, const std::string& relative) {
    const auto below = [&](const std::string& prefix) { return prefix.size() > directory.size() && HasPrefix(relative, prefix); };
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    return std::any_of(aliases.entries.begin(), aliases.entries.end(), [&](const auto& entry) { return below(entry.first); }) ||
           std::any_of(aliases.blocked.begin(), aliases.blocked.end(), below);
}
std::optional<std::vector<std::string>> PhysicalParent(WorkingDirectory& state, const std::vector<std::string>& names) {
    const auto host = ResolveHostPath(state.root, names, {state.normalizedRoot});
    std::error_code error;
    if (!std::filesystem::is_symlink(host, error)) return std::nullopt;
    const auto physical = std::filesystem::weakly_canonical(host, error);
    if (error) return std::nullopt;
    const auto relative = HostRelative(physical, state.root);
    if (!relative) return std::nullopt;
    std::vector<std::string> parent;
    for (const auto& part : *relative) if (!part.empty()) parent.push_back(GuestFileName::FromHost(part.generic_string()));
    if (!parent.empty()) parent.pop_back();
    return parent;
}
std::filesystem::path DirectoryBasePath(WorkingDirectory& state, const DirectoryBase& base, const std::vector<std::string>& names, const std::vector<std::filesystem::path>& allowedRoots,
    ModuleLookup module = ModuleLookup::None, bool followFinal = true, std::vector<std::filesystem::path>* allowedRootsOut = nullptr) {
    if (allowedRootsOut != nullptr) *allowedRootsOut = allowedRoots;
    if (names.empty()) return std::filesystem::path(base.host).make_preferred();
    const auto directory = TrimSlashes(base.guest.c_str());
    auto guest = SplitNames(directory);
    guest.insert(guest.end(), names.begin(), names.end());
    if (MountedBelow(directory, TrimSlashes(JoinNames(guest).c_str()))) return HostPath(state, guest, module, followFinal, allowedRootsOut);
    if (auto provided = ProvidedPath(state, guest, followFinal)) {
        if (allowedRootsOut != nullptr) *allowedRootsOut = {state.normalizedRoot};
        return *provided;
    }
    return ResolveHostPath(base.host, names, allowedRoots, module, followFinal).make_preferred();
}
DirectoryBase ParentDirectoryBase(const DirectoryBase& base) {
    auto guest = SplitNames(TrimSlashes(base.guest.c_str()));
    if (guest.size() <= base.minGuestDepth)
        throw std::filesystem::filesystem_error("Guest path escapes root", base.host, std::make_error_code(std::errc::permission_denied));
    guest.pop_back();
    return {base.host.parent_path(), "/" + JoinNames(guest), base.minGuestDepth};
}
bool HasWindowsRootPrefix(std::string_view original, std::string_view normalized) {
    if (original.size() >= 2 && original[0] == '\\' && original[1] == '\\') return true;
    if (normalized.size() >= 2 && normalized[0] == '/' && normalized[1] == '/') return true;
    if (normalized.size() >= 2 &&
        ((normalized[0] >= 'A' && normalized[0] <= 'Z') || (normalized[0] >= 'a' && normalized[0] <= 'z')) &&
        normalized[1] == ':') {
        return true;
    }
    return std::filesystem::path(normalized).has_root_name();
}

std::filesystem::path ResolveFromBase(WorkingDirectory& state, const std::optional<DirectoryBase>& base, const char* path, ModuleLookup module = ModuleLookup::None, bool archived = false, bool rejectWindowsRoot = false, bool followFinal = true, std::vector<std::filesystem::path>* allowedRootsOut = nullptr) {
    std::string text(path);
    constexpr std::size_t MaxPath = 1024;
    constexpr std::size_t MaxName = 255;
    if (text.size() >= MaxPath) throw std::filesystem::filesystem_error("Guest path is too long", std::make_error_code(std::errc::filename_too_long));
#ifdef _WIN32
    const bool native = [&] {
        try {
            return std::filesystem::path(text).has_root_name();
        } catch (const std::filesystem::filesystem_error&) {
            const auto letter = [](char character) { return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z'); };
            return text.size() > 1 && letter(text[0]) && text[1] == ':';
        }
    }();
#else
    constexpr bool native = false;
#endif
    std::size_t name = 0;
    for (std::size_t index = 0; index < text.size(); ++index) {
        name = text[index] == '/' || (native && text[index] == '\\') ? 0 : name + 1;
        if (name <= MaxName) continue;
        const std::size_t end = index + 1 - name;
        std::error_code status;
        if (end == 0 || std::filesystem::is_directory(ResolveFromBase(state, base, text.substr(0, end).c_str(), ModuleLookup::None, false, rejectWindowsRoot), status)) {
            throw std::filesystem::filesystem_error("Guest path name is too long", std::make_error_code(std::errc::filename_too_long));
        }
        break;
    }
    const std::string original = text;
    for (auto& character : text) if (character == '\\') character = '/';
    if (rejectWindowsRoot && HasWindowsRootPrefix(original, text)) {
        throw std::filesystem::filesystem_error("Guest path cannot contain a root name", std::make_error_code(std::errc::invalid_argument));
    }
    if (base && !original.empty() && original.front() == '\\')
        throw std::filesystem::filesystem_error("Guest path names no entry with a leading backslash", std::make_error_code(std::errc::no_such_file_or_directory));
    if (base && (text.empty() || text.front() != '/')) {
        DirectoryBase directoryBase = *base;
        auto directoryRoots = AllowedRootsForHostPath(directoryBase.host);
        const auto moveTo = [&](DirectoryBase next) {
            directoryBase = std::move(next);
            directoryRoots = AllowedRootsForHostPath(directoryBase.host);
        };
        std::vector<std::string> names;
        bool trailing = true;
        bool endsWithDot = false;
        const auto parts = SplitNames(text);
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto& part = parts[i];
            if (part.empty() && i + 1 != parts.size()) continue;
            if (!part.empty()) endsWithDot = part == ".";
            if (part == "." && names.empty()) RequireDirectoryAt(directoryBase.host, archived);
            if (part == "..") {
                const auto host = DirectoryBasePath(state, directoryBase, WithTrailingSeparator(names, trailing), directoryRoots);
                RequireDirectoryAt(host, archived);
                if (!names.empty()) {
                    if (IsHostLink(DirectoryBasePath(state, directoryBase, names, directoryRoots, ModuleLookup::None, false))) {
                        auto target = GuestDirectoryForHostBase(state, host);
                        if (!target) throw std::filesystem::filesystem_error("Guest path escapes root", host, std::make_error_code(std::errc::permission_denied));
                        moveTo(std::move(*target));
                        names.clear();
                    } else {
                        names.pop_back();
                        trailing = true;
                        continue;
                    }
                }
                moveTo(ParentDirectoryBase(directoryBase));
            }
            trailing = part.empty() || part == "." || part == "..";
            if (!trailing) names.push_back(part);
        }
        if (endsWithDot) RequireDirectoryAt(DirectoryBasePath(state, directoryBase, names, directoryRoots), archived);
        const bool directory = trailing && !names.empty();
        auto resolved = DirectoryBasePath(state, directoryBase, WithTrailingSeparator(std::move(names), trailing), directoryRoots, module, followFinal, allowedRootsOut);
        if (directory) RejectNonDirectory(resolved, archived);
        return resolved;
    }
    if (text.empty() || text.front() != '/') {
        const auto current = g_resolutionBase ? std::string(g_resolutionBase) : GuestFileName::FromHost(state.current.lexically_relative(state.root).generic_string());
        text = (current == "." ? std::string() : current) + "/" + text;
    }
    std::vector<std::string> names;
    bool trailing = true;
    bool endsWithDot = false;
    const auto parts = SplitNames(text);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        if (part.empty() && i + 1 != parts.size()) continue;
        if (!part.empty()) endsWithDot = part == ".";
        if ((part == "." || part == "..") && names.empty()) RequireHostDirectory(state, names, archived);
        if (part == ".." && !names.empty()) {
            RequireHostDirectory(state, WithTrailingSeparator(names, trailing), archived);
            names.pop_back();
        }
        trailing = part.empty() || part == "." || part == "..";
        if (!trailing) names.push_back(part);
    }
    if (endsWithDot) RequireHostDirectory(state, names, archived);
    const bool directory = trailing && !names.empty();
    auto resolved = HostPath(state, WithTrailingSeparator(std::move(names), trailing), module, followFinal, allowedRootsOut);
    if (directory) RejectNonDirectory(resolved, archived);
    return resolved;
}
std::filesystem::path Resolve(WorkingDirectory& state, const char* path, ModuleLookup module = ModuleLookup::None, bool archived = false, bool followFinal = true) {
    return ResolveFromBase(state, std::nullopt, path, module, archived, false, followFinal);
}
#ifdef _WIN32
using WriteMark = FILETIME;
WriteMark Now() {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return now;
}
bool NotBefore(const WriteMark& time, const WriteMark& mark) {
    return CompareFileTime(&time, &mark) >= 0;
}
#else
using WriteMark = timespec;
WriteMark Now() {
    timespec now;
#ifdef __APPLE__
    clock_gettime(CLOCK_REALTIME, &now);
#else
    clock_gettime(CLOCK_REALTIME_COARSE, &now);
#endif
    return now;
}
bool NotBefore(const WriteMark& time, const WriteMark& mark) {
    if (time.tv_sec == mark.tv_sec) return time.tv_nsec >= mark.tv_nsec;
    return time.tv_sec >= mark.tv_sec;
}
#endif
struct WrittenPathRegistry {
    std::mutex syncMutex;
    std::mutex mutex;
    std::map<std::filesystem::path, bool> dirty;
    WriteMark mark = Now();
};
WrittenPathRegistry& Written() { static WrittenPathRegistry registry; return registry; }
#ifdef _WIN32
std::optional<WriteMark> WriteTime(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return data.ftLastWriteTime;
    const auto error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return std::nullopt;
    throw std::system_error(static_cast<int>(error), std::system_category(), "Reading the write time of " + path.string());
}
void FlushPath(const std::filesystem::path& path) {
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return;
        if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION) return;
        throw std::system_error(static_cast<int>(error), std::system_category(), "Opening " + path.string() + " for sync");
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> owner(handle, &CloseHandle);
    if (!FlushFileBuffers(handle))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Flushing " + path.string());
}
#else
std::optional<WriteMark> WriteTime(const std::filesystem::path& path) {
    struct stat data;
#ifdef __APPLE__
    if (::stat(path.c_str(), &data) == 0) return data.st_mtimespec;
#else
    if (::stat(path.c_str(), &data) == 0) return data.st_mtim;
#endif
    if (errno == ENOENT || errno == ENOTDIR) return std::nullopt;
    throw std::system_error(errno, std::generic_category(), "Reading the write time of " + path.string());
}
void FlushPath(const std::filesystem::path& path) {
    const int descriptor = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (descriptor < 0) {
        if (errno == ENOENT || errno == ENOTDIR || errno == EACCES) return;
        throw std::system_error(errno, std::generic_category(), "Opening " + path.string() + " for sync");
    }
    const int result = ::fsync(descriptor);
    const int error = errno;
    ::close(descriptor);
    if (result != 0 && error != EINVAL) throw std::system_error(error, std::generic_category(), "Flushing " + path.string());
}
#endif
bool ChangedSince(const std::filesystem::path& path, const WriteMark& mark) {
    const auto time = WriteTime(path);
    return time && NotBefore(*time, mark);
}
int DirectoryFailure(const std::error_code& error) {
    if (error == std::errc::permission_denied) return 13;
    if (error == std::errc::not_a_directory) return 20;
    if (error == std::errc::no_such_file_or_directory) return 2;
    if (error == std::errc::filename_too_long) return 63;
    if (error == std::errc::too_many_symbolic_link_levels) return 62;
    return 5;
}
bool IsDirectory(const std::filesystem::path& path, std::error_code& error) {
#ifdef _WIN32
    const auto verbatim = NativeVerbatimPath_nid_no_patch(path, error);
    if (error) return false;
    return std::filesystem::is_directory(verbatim, error);
#else
    return std::filesystem::is_directory(path, error);
#endif
}

#ifdef _WIN32
std::optional<std::filesystem::path> FinalDirectoryPath(const std::filesystem::path& path, bool& notDirectory) {
    std::error_code error;
    const auto verbatim = NativeVerbatimPath_nid_no_patch(path, error);
    if (error) return std::nullopt;
    const HANDLE handle = ::CreateFileW(verbatim.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return std::nullopt;
    FILE_BASIC_INFO basic{};
    std::wstring final(MAX_PATH, L'\0');
    DWORD length = 0;
    if (::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))) {
        notDirectory = (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        if (!notDirectory) {
            length = ::GetFinalPathNameByHandleW(handle, final.data(), static_cast<DWORD>(final.size()), FILE_NAME_NORMALIZED);
            if (length >= final.size()) {
                final.resize(length);
                length = ::GetFinalPathNameByHandleW(handle, final.data(), length, FILE_NAME_NORMALIZED);
            }
        }
    }
    ::CloseHandle(handle);
    if (length == 0 || length >= final.size()) return std::nullopt;
    final.resize(length);
    if (final.starts_with(LR"(\\?\UNC\)")) final.replace(0, 8, LR"(\\)");
    else if (final.starts_with(LR"(\\?\)")) final.erase(0, 4);
    return std::filesystem::path(std::move(final));
}

int SetLongWorkingDirectory(WorkingDirectory& state, const std::filesystem::path& resolved, const std::error_code& failure) {
    std::error_code error;
    const auto verbatim = NativeVerbatimPath_nid_no_patch(resolved, error);
    if (error || !verbatim.native().starts_with(LR"(\\?\)")) return DirectoryFailure(failure);
    bool notDirectory = false;
    const auto target = FinalDirectoryPath(resolved, notDirectory);
    if (notDirectory) return 20;
    if (!target) return DirectoryFailure(failure);
    const auto root = FinalDirectoryPath(state.root, notDirectory);
    if (!root) return DirectoryFailure(failure);
    const auto relative = target->lexically_relative(*root);
    if (relative.empty() || *relative.begin() == "..") return 45;
    state.current = relative == "." ? state.root : state.root / relative;
    return 0;
}
#endif

#ifndef _WIN32
std::filesystem::path CanonicalHostPath(const WorkingDirectory& state, std::filesystem::path resolved, std::error_code& error) {
    if (resolved.is_absolute()) return std::filesystem::canonical(resolved, error);
    while (!resolved.has_filename() && resolved.has_relative_path()) resolved = resolved.parent_path();
    auto prefix = resolved;
    std::vector<std::filesystem::path> tail;
    while (!FitsHostPath(state.root / prefix) && prefix.has_parent_path()) {
        tail.push_back(prefix.filename());
        prefix = prefix.parent_path();
    }
    auto canonical = std::filesystem::canonical(state.root / prefix, error);
    for (auto name = tail.rbegin(); !error && name != tail.rend(); ++name) {
        prefix /= *name;
        const auto status = std::filesystem::symlink_status(prefix, error);
        if (!error && !std::filesystem::exists(status)) error = std::make_error_code(std::errc::no_such_file_or_directory);
        if (!error && std::filesystem::is_symlink(status)) error = std::make_error_code(std::errc::filename_too_long);
        canonical /= *name;
    }
    return canonical;
}
#endif

int SetWorkingDirectory(WorkingDirectory& state, const std::filesystem::path& resolved) {
    std::error_code error;
#ifdef _WIN32
    const auto canonical = std::filesystem::canonical(resolved, error);
    if (error) return SetLongWorkingDirectory(state, resolved, error);
    if (!std::filesystem::is_directory(canonical, error)) return error ? DirectoryFailure(error) : 20;
#else
    const auto canonical = CanonicalHostPath(state, resolved, error);
    if (error) return DirectoryFailure(error);
    if (!std::filesystem::is_directory(ShortHostPath(state, canonical), error)) return error ? DirectoryFailure(error) : 20;
#endif
    auto relative = canonical.lexically_relative(state.root);
#ifdef _WIN32
    if (relative.empty() || *relative.begin() == "..") {
        bool notDirectory = false;
        const auto target = FinalDirectoryPath(canonical, notDirectory);
        const auto root = FinalDirectoryPath(state.root, notDirectory);
        if (target && root) relative = target->lexically_relative(*root);
    }
    if (relative.empty() || *relative.begin() == "..") {
        auto ancestor = canonical;
        while (!std::filesystem::equivalent(ancestor, state.root, error)) {
            if (error) return DirectoryFailure(error);
            const auto parent = ancestor.parent_path();
            if (parent == ancestor) return 45;
            ancestor = parent;
        }
        relative = canonical.lexically_relative(ancestor);
    }
#endif
    if (relative.empty() || *relative.begin() == "..") return 45;
#ifdef _WIN32
    state.current = relative == "." ? state.root : state.root / relative;
#else
    state.current = canonical;
#endif
    return 0;
}

std::optional<std::filesystem::path> RelativeWithinRoot(const std::filesystem::path& target, const std::filesystem::path& root) {
    auto relative = target.lexically_relative(root);
#ifdef _WIN32
    if (relative.empty() || *relative.begin() == "..") {
        bool notDirectory = false;
        const auto finalTarget = FinalDirectoryPath(target, notDirectory);
        const auto finalRoot = FinalDirectoryPath(root, notDirectory);
        if (finalTarget && finalRoot) relative = finalTarget->lexically_relative(*finalRoot);
    }
    if (relative.empty() || *relative.begin() == "..") {
        std::error_code error;
        auto ancestor = target;
        while (!std::filesystem::equivalent(ancestor, root, error)) {
            if (error) return std::nullopt;
            const auto parent = ancestor.parent_path();
            if (parent == ancestor) return std::nullopt;
            ancestor = parent;
        }
        relative = target.lexically_relative(ancestor);
    }
#endif
    if (relative.empty() || *relative.begin() == "..") return std::nullopt;
    return relative;
}

std::optional<std::filesystem::path> CanonicalHostDirectory(const std::filesystem::path& path) {
    if (path.empty()) return std::nullopt;
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(path, error);
    if (!error && !canonical.empty()) return canonical;
#ifdef _WIN32
    bool notDirectory = false;
    if (const auto final = FinalDirectoryPath(path, notDirectory)) return final;
    std::error_code verbatimError;
    const auto verbatim = NativeVerbatimPath_nid_no_patch(path, verbatimError);
    if (!verbatimError && !verbatim.empty()) {
        error.clear();
        const auto canonicalVerbatim = std::filesystem::weakly_canonical(verbatim, error);
        if (!error && !canonicalVerbatim.empty()) {
            std::wstring text = canonicalVerbatim.native();
            if (text.starts_with(LR"(\\?\UNC\)")) text.replace(0, 8, LR"(\\)");
            else if (text.starts_with(LR"(\\?\)")) text.erase(0, 4);
            return std::filesystem::path(std::move(text));
        }
    }
#endif
    return std::nullopt;
}

std::filesystem::path DirectoryUnderRoot(const std::filesystem::path& root, const std::filesystem::path& relative) {
    return relative == "." ? root : root / relative;
}

std::optional<DirectoryBase> GuestDirectoryForHostBase(const WorkingDirectory& state, const std::filesystem::path& base) {
    const auto normalizedBase = CanonicalHostDirectory(base);
    if (!normalizedBase) return std::nullopt;
    if (const auto relative = RelativeWithinRoot(*normalizedBase, state.root)) {
        const std::string guest = *relative == "." ? std::string("/") : "/" + PathToUtf8(*relative);
        return DirectoryBase{DirectoryUnderRoot(state.root, *relative), guest, 0};
    }
    std::optional<std::string> bestAliasGuest;
    std::filesystem::path bestAliasHost;
    std::size_t bestAliasHostLength = 0;
    std::size_t bestAliasDepth = 0;
    {
        auto& aliases = Aliases();
        std::lock_guard lock(aliases.mutex);
        for (const auto& [prefix, host] : aliases.entries) {
            const auto aliasRoot = CanonicalHostDirectory(std::filesystem::path(reinterpret_cast<const char8_t*>(host.c_str())));
            if (!aliasRoot) continue;
            const auto relative = RelativeWithinRoot(*normalizedBase, *aliasRoot);
            if (!relative) continue;
            const auto hostLength = PathToUtf8(*aliasRoot).size();
            if (bestAliasGuest && hostLength <= bestAliasHostLength) continue;
            bestAliasHostLength = hostLength;
            bestAliasHost = DirectoryUnderRoot(*aliasRoot, *relative);
            bestAliasDepth = SplitNames(TrimSlashes(prefix.c_str())).size();
            if (*relative == ".") bestAliasGuest = "/" + prefix;
            else bestAliasGuest = "/" + prefix + "/" + PathToUtf8(*relative);
        }
    }
    if (bestAliasGuest) return DirectoryBase{bestAliasHost, *bestAliasGuest, bestAliasDepth};
    return std::nullopt;
}
}

extern "C" int CopyGuestString_nid_no_patch(const char* source, std::size_t maximum, std::string& destination) {
    if (source == nullptr) return 14;
    const auto address = reinterpret_cast<std::uintptr_t>(source);
    std::vector<char> bytes;
    std::size_t offset = 0;
    while (offset < maximum) {
        if (address > std::numeric_limits<std::uintptr_t>::max() - offset) return 14;
        const auto current = address + offset;
        const auto pageRemaining = HostPageSize() - current % HostPageSize();
        const auto count = std::min(pageRemaining, maximum - offset);
        try {
            bytes.resize(offset + count);
        } catch (const std::bad_alloc&) {
            return 12;
        } catch (const std::length_error&) {
            return 12;
        }
        if (!CopyGuestBytes(bytes.data() + offset, reinterpret_cast<const void*>(current), count)) return 14;
        if (const auto* end = static_cast<const char*>(std::memchr(bytes.data() + offset, 0, count))) {
            try {
                destination.assign(bytes.data(), static_cast<std::size_t>(end - bytes.data()));
            } catch (const std::bad_alloc&) {
                return 12;
            } catch (const std::length_error&) {
                return 12;
            }
            return 0;
        }
        offset += count;
    }
    return 63;
}

extern "C" int CopyGuestPath_nid_no_patch(const char* source, std::string& destination) {
    return CopyGuestString_nid_no_patch(source, 1024, destination);
}

#ifndef _WIN32
namespace {
std::mutex g_hostStandardErrorMutex;
std::atomic<int> g_hostStandardError{-1};
}

extern "C" int KeepHostStandardError_nid_no_patch() {
#ifdef __EMSCRIPTEN__
    return 2;
#else
    const std::lock_guard lock(g_hostStandardErrorMutex);
    if (const int kept = g_hostStandardError.load(); kept >= 0) return kept;
    const int kept = ::fcntl(2, F_DUPFD_CLOEXEC, 3);
    if (kept < 0) {
        if (errno == EBADF) return -1;
        throw std::system_error(errno, std::generic_category(), "Keeping the host standard error");
    }
    std::FILE* const stream = ::fdopen(kept, "w");
    if (stream == nullptr) {
        const int error = errno;
        ::close(kept);
        throw std::system_error(error, std::generic_category(), "Keeping the host standard error");
    }
    std::setvbuf(stream, nullptr, _IONBF, 0);
    std::fflush(stderr);
    stderr = stream;
    g_hostStandardError.store(kept);
    return kept;
#endif
}

extern "C" int HostStandardError_nid_no_patch() {
    return g_hostStandardError.load();
}

namespace {
std::mutex g_hostStandardOutputMutex;
std::atomic<int> g_hostStandardOutput{-1};
}

extern "C" int KeepHostStandardOutput_nid_no_patch() {
#ifdef __EMSCRIPTEN__
    NotImplemented_nid_no_patch(__func__);
#else
    const std::lock_guard lock(g_hostStandardOutputMutex);
    if (const int kept = g_hostStandardOutput.load(); kept >= 0) return kept;
    const int kept = ::fcntl(1, F_DUPFD_CLOEXEC, 3);
    if (kept < 0) {
        if (errno == EBADF) return -1;
        throw std::system_error(errno, std::generic_category(), "Keeping the host standard output");
    }
    std::FILE* const stream = ::fdopen(kept, "w");
    if (stream == nullptr) {
        const int error = errno;
        ::close(kept);
        throw std::system_error(error, std::generic_category(), "Keeping the host standard output");
    }
    std::setvbuf(stream, nullptr, _IONBF, 0);
    std::fflush(stdout);
    stdout = stream;
    g_hostStandardOutput.store(kept);
    return kept;
#endif
}

extern "C" int DuplicateHostDescriptor_nid_no_patch(int descriptor) {
    return ::fcntl(descriptor, F_DUPFD_CLOEXEC, 3);
}
#endif

#ifdef _WIN32
namespace {
std::atomic<std::FILE*> g_hostStandardOutputFile{nullptr};
std::atomic<std::FILE*> g_hostStandardErrorFile{nullptr};
}

extern "C" void WriteUnbufferedStreamWhole_nid_no_patch(std::FILE* stream) {
    constexpr long bufferedOrUnbuffered = 0x04c0;
    constexpr long unbuffered = 0x0400;
    auto* const state = reinterpret_cast<UcrtStreamState*>(stream);
    ::_lock_file(stream);
    if (stream == __acrt_iob_func(2) && (std::atomic_ref<long>(state->flags).load() & bufferedOrUnbuffered) == 0) {
        std::setvbuf(stream, nullptr, _IONBF, 0);
    }
    if ((std::atomic_ref<long>(state->flags).load() & unbuffered) != 0 && state->bufferSize == 2) state->bufferSize = 1;
    ::_unlock_file(stream);
}

namespace {
std::FILE* writingWhole(std::FILE* stream) {
    WriteUnbufferedStreamWhole_nid_no_patch(stream);
    return stream;
}
}

extern "C" bool AdoptHostStandardStream_nid_no_patch(int standard, int saved) {
    std::fflush(__acrt_iob_func(standard));
    std::FILE* stream = ::_fdopen(saved, "w");
    if (stream == nullptr) return false;
    std::setvbuf(stream, nullptr, _IONBF, 0);
    WriteUnbufferedStreamWhole_nid_no_patch(stream);
    (standard == 1 ? g_hostStandardOutputFile : g_hostStandardErrorFile).store(stream, std::memory_order_release);
    return true;
}

extern "C" std::FILE* HostStandardOutputFile_nid_no_patch() {
    if (std::FILE* kept = g_hostStandardOutputFile.load(std::memory_order_acquire)) return kept;
    return writingWhole(__acrt_iob_func(1));
}

extern "C" std::FILE* HostStandardErrorFile_nid_no_patch() {
    if (std::FILE* kept = g_hostStandardErrorFile.load(std::memory_order_acquire)) return kept;
    return writingWhole(__acrt_iob_func(2));
}

namespace {
std::mutex g_hostStandardStreamMutex;

int keepHostStandardStream(int standard) {
    auto& slot = standard == 1 ? g_hostStandardOutputFile : g_hostStandardErrorFile;
    if (auto* stream = slot.load(std::memory_order_acquire)) return ::_fileno(stream);
    const std::unique_ptr<std::FILE, decltype(&::_unlock_file)> unlock(__acrt_iob_func(standard), ::_unlock_file);
    ::_lock_file(unlock.get());
    const std::lock_guard lock(g_hostStandardStreamMutex);
    if (auto* stream = slot.load(std::memory_order_acquire)) return ::_fileno(stream);
    const int saved = DuplicateHostDescriptor_nid_no_patch(standard);
    if (saved < 0) return -1;
    if (!AdoptHostStandardStream_nid_no_patch(standard, saved)) {
        const int error = errno;
        ::_close(saved);
        errno = error;
        return -1;
    }
    return saved;
}
}

extern "C" int KeepHostStandardError_nid_no_patch() {
    return keepHostStandardStream(2);
}

extern "C" int KeepHostStandardOutput_nid_no_patch() {
    return keepHostStandardStream(1);
}
#endif

extern "C" void AddPathAlias_nid_no_patch(const char* guestPrefix, const char* hostPath) {
    if (guestPrefix == nullptr || hostPath == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    aliases.generation.fetch_add(1, std::memory_order_release);
    const auto prefix = TrimSlashes(guestPrefix);
    std::erase_if(aliases.blocked, [&](const auto& entry) { return SameName(entry, prefix); });
    for (auto& entry : aliases.entries) {
        if (SameName(entry.first, prefix)) {
            entry.second = hostPath;
            return;
        }
    }
    aliases.entries.emplace_back(prefix, hostPath);
}

extern "C" void AddPathProvider_nid_no_patch(const char* guestPath, PathProvider provide) {
    if (guestPath == nullptr || provide == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    const auto path = TrimSlashes(guestPath);
    if (path.empty()) { APS5_INVALID_ARG_EX; }
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    aliases.generation.fetch_add(1, std::memory_order_release);
    for (auto& entry : aliases.providers) {
        if (SameName(entry.first, path)) {
            entry.second = provide;
            return;
        }
    }
    aliases.providers.emplace_back(path, provide);
}

extern "C" void RemovePathAlias_nid_no_patch(const char* guestPrefix) {
    if (guestPrefix == nullptr) {
        APS5_INVALID_ARG_EX;
    }
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    aliases.generation.fetch_add(1, std::memory_order_release);
    const auto prefix = TrimSlashes(guestPrefix);
    std::erase_if(aliases.entries, [&](const auto& entry) { return SameName(entry.first, prefix); });
}

extern "C" std::uint64_t PathAliasGeneration_nid_no_patch() {
    return Aliases().generation.load(std::memory_order_acquire);
}

extern "C" void RecordWrittenPath_nid_no_patch(const std::filesystem::path& path) {
    auto recorded = path.lexically_normal();
    if (!recorded.has_filename() && recorded.has_relative_path()) recorded = recorded.parent_path();
    auto& registry = Written();
    std::lock_guard lock(registry.mutex);
    registry.dirty[recorded] = true;
}

extern "C" std::vector<std::filesystem::path> WrittenPaths_nid_no_patch() {
    auto& registry = Written();
    std::lock_guard lock(registry.mutex);
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : registry.dirty) paths.push_back(entry.first);
    return paths;
}

extern "C" void SyncWrittenPaths_nid_no_patch() {
    struct PendingPath {
        std::map<std::filesystem::path, bool>::iterator entry;
        bool dirty;
        bool missing = false;
        bool failed = false;
    };
    auto& registry = Written();
    std::lock_guard serial(registry.syncMutex);
    const auto start = Now();
    const auto mark = registry.mark;
    std::vector<PendingPath> pending;
    {
        std::lock_guard lock(registry.mutex);
        pending.reserve(registry.dirty.size());
        for (auto entry = registry.dirty.begin(); entry != registry.dirty.end(); ++entry) {
            pending.push_back({entry, entry->second});
            entry->second = false;
        }
    }
    std::exception_ptr failure;
    const auto attempt = [&failure](PendingPath& item, const auto& action) {
        try {
            action();
        } catch (const std::exception&) {
            item.failed = true;
            if (!failure) failure = std::current_exception();
        }
    };
    std::set<std::filesystem::path> flushed;
    for (auto& item : pending) {
        const auto& path = item.entry->first;
        bool changed = true;
        attempt(item, [&] {
            const auto time = WriteTime(path);
            item.missing = !time;
            changed = item.dirty || (time && NotBefore(*time, mark));
            if (changed && time && flushed.insert(path).second) FlushPath(path);
        });
        if (!changed) continue;
        bool parentRequired = item.dirty;
        attempt(item, [&] {
            for (auto ancestor = path.parent_path(); changed && ancestor.has_relative_path() && !flushed.contains(ancestor);
                 ancestor = ancestor.parent_path()) {
                attempt(item, [&] {
                    changed = std::exchange(parentRequired, false) || ChangedSince(ancestor, mark);
                    if (!changed) return;
                    flushed.insert(ancestor);
                    FlushPath(ancestor);
                });
            }
        });
    }
    {
        std::lock_guard lock(registry.mutex);
        for (const auto& item : pending) {
            if (item.failed) item.entry->second = true;
            else if (item.missing && !item.entry->second) registry.dirty.erase(item.entry);
        }
        if (!failure) registry.mark = start;
    }
    if (failure) std::rethrow_exception(failure);
}

extern "C" void BlockPathAlias_nid_no_patch(const char* guestPrefix) {
    if (guestPrefix == nullptr) { APS5_INVALID_ARG_EX; }
    const auto prefix = TrimSlashes(guestPrefix);
    if (prefix.empty()) { APS5_INVALID_ARG_EX; }
    auto& aliases = Aliases();
    std::lock_guard lock(aliases.mutex);
    aliases.generation.fetch_add(1, std::memory_order_release);
    std::erase_if(aliases.entries, [&](const auto& entry) { return SameName(entry.first, prefix); });
    std::erase_if(aliases.blocked, [&](const auto& entry) { return SameName(entry, prefix); });
    aliases.blocked.push_back(prefix);
}

extern "C" const char* SetResolutionBase_nid_no_patch(const char* base) noexcept {
    return std::exchange(g_resolutionBase, base);
}

static std::filesystem::path ResolveLocked(const char* path, ModuleLookup module, bool archived, bool followFinal = true) {
    if (!path) { APS5_INVALID_ARG_EX; }
    if (archived) AppArchiveReady_nid_no_patch();
    auto& state = Directories();
    std::lock_guard lock(state.mutex);
    return Resolve(state, path, module, archived, followFinal);
}

extern "C" std::filesystem::path ResolveDiskPath_nid_no_patch(const char* path) {
    const RestoreErrno restore;
    return ResolveLocked(path, ModuleLookup::None, false);
}

static bool GuestRelativePath(const char* path, std::string& text) {
    text = GuestFileName::ToHost(path);
    for (auto& character : text) if (character == '\\') character = '/';
    const std::filesystem::path native(text);
    if (native.has_root_name() || native.has_root_directory()) return false;
    std::size_t depth = 0;
    for (const auto& name : SplitNames(text)) {
        if (name.empty() || name == ".") continue;
        if (name == "..") {
            if (depth == 0) return false;
            --depth;
            continue;
        }
        ++depth;
    }
    return true;
}
static bool GuestConfinedPath(const std::filesystem::path& directory, const std::string& relative) {
    std::error_code error;
    auto base = std::filesystem::weakly_canonical(directory, error);
    if (error) return true;
    while (!base.has_filename() && base.has_relative_path()) base = base.parent_path();
    auto current = base;
    for (const auto& name : SplitNames(relative)) {
        if (name.empty() || name == ".") continue;
        if (name == "..") {
            const auto parent = current.parent_path();
            const auto local = parent.lexically_relative(base);
            if (local.empty() || *local.begin() == "..") return false;
            current = parent;
            continue;
        }
        auto next = current / std::filesystem::path(reinterpret_cast<const char8_t*>(name.c_str()));
        std::error_code linkError;
        if (std::filesystem::is_symlink(next, linkError)) {
            std::error_code targetError;
            const auto target = std::filesystem::weakly_canonical(next, targetError);
            std::error_code directoryError;
            if (!targetError && std::filesystem::is_directory(target, directoryError)) next = target;
        }
        current = std::move(next);
    }
    return true;
}
#ifndef _WIN32
extern "C" bool InsideApp0_nid_no_patch(const std::filesystem::path& directory) {
    const RestoreErrno restore;
    std::error_code error;
    const auto app0 = std::filesystem::weakly_canonical(ResolveDiskPath_nid_no_patch("/app0"), error);
    if (error || app0.empty()) return false;
    const auto canonical = std::filesystem::weakly_canonical(directory, error);
    if (error) return false;
    const auto relative = canonical.lexically_relative(app0);
    return !relative.empty() && *relative.begin() != "..";
}
#endif

extern "C" int VerifyHostPathContained_nid_no_patch(const std::filesystem::path& base, const std::filesystem::path& candidate, bool followFinal) {
    const auto allowedRoots = AllowedRootsForHostPath(base);
    const auto error = CheckContainedUnderRoots(base, candidate, allowedRoots, std::nullopt, followFinal);
    return error ? FilesystemError(error) : 0;
}

extern "C" bool SetTreeWalkCrossAlias_nid_no_patch(bool enabled) {
    const bool previous = g_treeWalkCrossAlias;
    g_treeWalkCrossAlias = enabled;
    return previous;
}

extern "C" int ValidateRenameSymlinks_nid_no_patch(const std::filesystem::path& source, const std::filesystem::path& destination) {
    const RestoreErrno restore;
    const auto cleanSource = StripTrailingSeparators(StripVerbatimPrefix(source));
    const auto cleanDest = StripTrailingSeparators(StripVerbatimPrefix(destination));
    const auto sourceParent = cleanSource.parent_path().empty() ? std::filesystem::path(".") : cleanSource.parent_path();
    const auto destParent = cleanDest.parent_path().empty() ? std::filesystem::path(".") : cleanDest.parent_path();
    const auto allowedRoots = AllowedRootsForHostPath(destParent);
    const auto normalizedSourceParent = NormalizeRoot(sourceParent);
    const auto normalizedDestParent = NormalizeRoot(destParent);
    const auto normalizedSource = cleanSource.has_filename() ? normalizedSourceParent / cleanSource.filename() : normalizedSourceParent;
    const auto normalizedDest = cleanDest.has_filename() ? normalizedDestParent / cleanDest.filename() : normalizedDestParent;
    std::filesystem::path target;
    bool isSymlink = false;
    if (!ReadSymlinkEntry(source, target, isSymlink)) return 13;
    if (isSymlink) {
        const auto futureTarget = (target.is_absolute() || target.has_root_name() || target.has_root_directory())
            ? target
            : normalizedDestParent / target;
        const auto checkError = CheckContainedUnderRoots(normalizedDestParent, futureTarget, allowedRoots);
        return checkError ? FilesystemError(checkError) : 0;
    }
    std::error_code statusError;
    const auto status = std::filesystem::symlink_status(source, statusError);
    if (statusError || !std::filesystem::is_directory(status)) return 0;
    const std::pair<std::filesystem::path, std::filesystem::path> remap{normalizedDest, normalizedSource};
    std::error_code iterError;
    std::filesystem::recursive_directory_iterator it(source, std::filesystem::directory_options::none, iterError), end;
    for (; !iterError && it != end; it.increment(iterError)) {
        std::filesystem::path entryTarget;
        bool entryIsSymlink = false;
        if (!ReadSymlinkEntry(it->path(), entryTarget, entryIsSymlink)) return 13;
        if (!entryIsSymlink) continue;
        const auto rel = StripVerbatimPrefix(it->path()).lexically_relative(cleanSource);
        if (rel.empty() || *rel.begin() == "..") return 13;
        const auto futureLink = normalizedDest / rel;
        const auto futureParent = futureLink.parent_path();
        const auto futureTarget = (entryTarget.is_absolute() || entryTarget.has_root_name() || entryTarget.has_root_directory())
            ? entryTarget
            : futureParent / entryTarget;
        const auto checkError = CheckContainedUnderRoots(futureParent, futureTarget, allowedRoots, remap);
        if (checkError) return FilesystemError(checkError);
    }
    if (iterError) return FilesystemError(iterError);
    return 0;
}

extern "C" std::filesystem::path ResolveArchivedPath_nid_no_patch(const char* path, bool module) {
    const RestoreErrno restore;
    return ResolveLocked(path, module ? ModuleLookup::Fallback : ModuleLookup::None, true);
}

extern "C" bool GuestReadable_nid_no_patch(const void* source, std::size_t bytes) {
    const RestoreErrno restore;
    if (bytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(source);
    if (start == 0 || bytes > UINTPTR_MAX - start) return false;
    for (auto address = start; address < start + bytes;) {
#ifdef _WIN32
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &memory, sizeof(memory)) != sizeof(memory) || memory.State != MEM_COMMIT ||
            (memory.Protect & PAGE_GUARD) != 0 ||
            (memory.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) == 0) return false;
        address = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
#elif defined(__linux__)
        const auto mapping = HostMapping::Find(address, "GuestReadable");
        if (!mapping || !mapping->readable) return false;
        address = mapping->end;
#elif defined(__APPLE__)
        mach_vm_address_t region = address;
        mach_vm_size_t size = 0;
        vm_region_basic_info_data_64_t info{};
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;
        const auto result = mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64,
            reinterpret_cast<vm_region_info_t>(&info), &count, &object);
        if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
        if (result != KERN_SUCCESS || region > address || (info.protection & VM_PROT_READ) == 0) return false;
        address = region + size;
#else
        throw std::runtime_error("GuestReadable: no checked read is available on this host");
#endif
    }
    return true;
}

static bool WatchedWritable(std::uintptr_t address, std::uintptr_t* end) {
#ifdef __APPLE__
    const int protection = GuestWriteWatch::GuestWriteWatchProtection_nid_postfix(address, *end, end);
    return protection >= 0 && (protection & PROT_WRITE) != 0;
#else
#ifdef _WIN32
    constexpr std::uintptr_t page = 0x4000;
    std::uint32_t protection = 0;
    if (GuestArena::GuestArenaProtection_nid_postfix(address, &protection)) {
        *end = std::min(*end, (address & ~(page - 1)) + page);
        return (protection & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    }
#endif
    std::uintptr_t trapped = 0;
    GuestWriteWatch::GuestWriteWatchReadTraps_nid_postfix(address, 1,
        [](void* context, std::uintptr_t, std::uintptr_t runEnd) { *static_cast<std::uintptr_t*>(context) = runEnd; }, &trapped);
    *end = std::min(*end, trapped);
    return trapped != 0;
#endif
}

static bool WritableRun(std::uintptr_t address, std::uintptr_t* end) {
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION memory{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &memory, sizeof(memory)) != sizeof(memory) || memory.State != MEM_COMMIT ||
        (memory.Protect & PAGE_GUARD) != 0) return false;
    *end = std::min(*end, reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize);
    return (memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0 || WatchedWritable(address, end);
#elif defined(__linux__)
    const auto mapping = HostMapping::FindProtection(address, "GuestWritable");
    if (!mapping) return false;
    *end = std::min(*end, static_cast<std::uintptr_t>(mapping->end));
    return mapping->writable || WatchedWritable(address, end);
#elif defined(__APPLE__)
    mach_vm_address_t region = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const auto result = mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&info), &count, &object);
    if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
    if (result != KERN_SUCCESS || region > address) return false;
    *end = std::min(*end, static_cast<std::uintptr_t>(region + size));
    return (info.protection & VM_PROT_WRITE) != 0 || WatchedWritable(address, end);
#else
    throw std::runtime_error("GuestWritable: no checked write is available on this host");
#endif
}

extern "C" bool GuestWritable_nid_no_patch(void* destination, std::size_t bytes) {
    const RestoreErrno restore;
    if (bytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(destination);
    if (start == 0 || bytes > UINTPTR_MAX - start) return false;
    for (auto address = start; address < start + bytes;) {
        auto end = start + bytes;
        if (!WritableRun(address, &end)) {
            end = start + bytes;
            if (!WritableRun(address, &end)) return false;
        }
        address = end;
    }
    return true;
}

extern "C" bool GuestExecutableAddress_nid_no_patch(std::uintptr_t address) {
    const RestoreErrno restore;
    if (address == 0) return false;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION memory{};
    constexpr DWORD Executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return VirtualQuery(reinterpret_cast<LPCVOID>(address), &memory, sizeof(memory)) == sizeof(memory) &&
        memory.State == MEM_COMMIT && (memory.Protect & PAGE_GUARD) == 0 && (memory.Protect & Executable) != 0;
#elif defined(__linux__)
    const auto mapping = HostMapping::Find(address, "GuestExecutableAddress");
    return mapping && mapping->executable;
#elif defined(__APPLE__)
    mach_vm_address_t region = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const auto result = mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&info), &count, &object);
    if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
    return result == KERN_SUCCESS && region <= address && address - region < size &&
        (info.protection & VM_PROT_EXECUTE) != 0;
#else
    return false;
#endif
}

extern "C" bool GuestCopyOut_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(destination);
    if (start == 0 || bytes > UINTPTR_MAX - start) return false;
    const RestoreErrno restore;
    const GuestArena::HostWrite guard(destination, bytes);
    if (!guard.Open()) return false;
#ifdef _WIN32
    if (GuestArena::GuestArenaStoreOwned_nid_no_patch(start, source, bytes)) return true;
    if (OnHostStack(start, bytes) && GuestArena::GuestArenaStoreGuarded_nid_no_patch(start, source, bytes)) return true;
    auto* target = static_cast<std::uint8_t*>(destination);
    const auto* from = static_cast<const std::uint8_t*>(source);
    for (auto address = start; address < start + bytes;) {
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &memory, sizeof(memory)) != sizeof(memory)) return false;
        const auto regionEnd = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (regionEnd <= address) return false;
        const auto chunkEnd = std::min<std::uintptr_t>(regionEnd, start + bytes);
        if (memory.State != MEM_COMMIT || (memory.Protect & PAGE_GUARD) != 0 ||
            (memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) == 0) return false;
        std::memcpy(target + (address - start), from + (address - start), chunkEnd - address);
        address = chunkEnd;
    }
    return true;
#elif defined(__linux__)
#if defined(__x86_64__)
    if (GuestFaultCopy::Ready()) return GuestFaultCopy::Copy(destination, source, bytes);
#endif
    iovec local{const_cast<void*>(source), bytes};
    iovec remote{destination, bytes};
    const int saved = errno;
    const ssize_t copied = ::process_vm_writev(::getpid(), &local, 1, &remote, 1, 0);
    if (copied < 0) {
        if (errno == EFAULT) {
            errno = saved;
            return false;
        }
        throw std::runtime_error("GuestCopyOut: process_vm_writev failed with errno " + std::to_string(errno));
    }
    return static_cast<std::size_t>(copied) == bytes;
#elif defined(__APPLE__)
#if defined(__x86_64__)
    if (GuestFaultCopy::Ready()) return GuestFaultCopy::Copy(destination, source, bytes);
#endif
    return ::mach_vm_write(::mach_task_self(), reinterpret_cast<mach_vm_address_t>(destination),
        reinterpret_cast<vm_offset_t>(source), static_cast<mach_msg_type_number_t>(bytes)) == KERN_SUCCESS;
#else
    if (destination == nullptr || source == nullptr) return false;
    std::memcpy(destination, source, bytes);
    return true;
#endif
}

extern "C" bool GuestCopyOutRows_nid_no_patch(void* destination, std::size_t destinationPitch, const void* source, std::size_t sourcePitch, std::size_t rowBytes, std::size_t rows) {
    if (rows == 0 || rowBytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(destination);
    if (start == 0 || rowBytes > UINTPTR_MAX - start || (rows > 1 && destinationPitch > (UINTPTR_MAX - start - rowBytes) / (rows - 1))) return false;
    auto* target = static_cast<std::uint8_t*>(destination);
    const auto* from = static_cast<const std::uint8_t*>(source);
#if defined(_WIN32) || defined(__linux__)
    const GuestArena::HostWrite guard(destination, (rows - 1) * destinationPitch + rowBytes);
    if (!guard.Open()) return false;
#endif
#ifdef _WIN32
    std::uintptr_t writableStart = 0;
    std::uintptr_t writableEnd = 0;
    for (std::size_t row = 0; row < rows; ++row) {
        const auto rowStart = start + row * destinationPitch;
        for (auto address = rowStart; address < rowStart + rowBytes;) {
            if (address >= writableStart && address < writableEnd) {
                address = writableEnd;
                continue;
            }
            MEMORY_BASIC_INFORMATION memory{};
            if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &memory, sizeof(memory)) != sizeof(memory) || memory.State != MEM_COMMIT ||
                (memory.Protect & PAGE_GUARD) != 0 ||
                (memory.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) == 0) return false;
            writableStart = reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
            writableEnd = writableStart + memory.RegionSize;
            address = writableEnd;
        }
    }
    for (std::size_t row = 0; row < rows; ++row) std::memcpy(target + row * destinationPitch, from + row * sourcePitch, rowBytes);
    return true;
#elif defined(__linux__)
    constexpr std::size_t Batch = 1024;
    std::array<iovec, Batch> local{};
    std::array<iovec, Batch> remote{};
    const int saved = errno;
    for (std::size_t first = 0; first < rows;) {
        const std::size_t count = std::min(Batch, rows - first);
        for (std::size_t index = 0; index < count; ++index) {
            local[index] = {const_cast<std::uint8_t*>(from + (first + index) * sourcePitch), rowBytes};
            remote[index] = {target + (first + index) * destinationPitch, rowBytes};
        }
        const ssize_t copied = ::process_vm_writev(::getpid(), local.data(), count, remote.data(), count, 0);
        if (copied < 0) {
            if (errno == EFAULT) {
                errno = saved;
                return false;
            }
            throw std::runtime_error("GuestCopyOutRows: process_vm_writev failed with errno " + std::to_string(errno));
        }
        if (static_cast<std::size_t>(copied) != count * rowBytes) return false;
        first += count;
    }
    return true;
#else
    for (std::size_t row = 0; row < rows; ++row)
        if (!GuestCopyOut_nid_no_patch(target + row * destinationPitch, from + row * sourcePitch, rowBytes)) return false;
    return true;
#endif
}

extern "C" void GuestFaultCopyReinstall_nid_no_patch() {
#if (defined(__linux__) || defined(__APPLE__)) && defined(__x86_64__)
    GuestFaultCopy::Reinstall();
#endif
}

extern "C" bool GuestCopyInUnsynced_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(source);
    if (start == 0 || bytes > UINTPTR_MAX - start) return false;
    return CopyGuestBytes(destination, source, bytes, false);
}

extern "C" bool GuestCopyIn_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    const auto start = reinterpret_cast<std::uintptr_t>(source);
    if (start == 0 || bytes > UINTPTR_MAX - start) return false;
    return CopyGuestBytes(destination, source, bytes);
}

extern "C" std::filesystem::path ResolvePath_nid_no_patch(const char* path) {
    const RestoreErrno restore;
    auto resolved = ResolveLocked(path, ModuleLookup::None, true);
    AppArchiveRefuseOnly_nid_no_patch(resolved, path, "reading");
    return resolved;
}

extern "C" std::filesystem::path ResolvePathNoFollow_nid_no_patch(const char* path, bool module, bool archived) {
    const RestoreErrno restore;
    auto resolved = ResolveLocked(path, module ? ModuleLookup::Fallback : ModuleLookup::None, true, false);
    if (!archived) AppArchiveRefuseOnly_nid_no_patch(resolved, path, "reading");
    return resolved;
}

static int ResolvePathInDirectoryInternal(const char* baseDirectory, const char* path, std::filesystem::path& resolved, bool module, bool archived, bool followFinal, bool rejectWindowsRoot = true, std::vector<std::filesystem::path>* allowedRootsOut = nullptr) {
    if (path == nullptr) return 14;
    const RestoreErrno restore;
    try {
        AppArchiveReady_nid_no_patch();
        std::filesystem::path candidate;
        std::vector<std::filesystem::path> roots;
        auto* const rootsOut = allowedRootsOut != nullptr ? &roots : nullptr;
        {
            auto& state = Directories();
            std::lock_guard lock(state.mutex);
            const ModuleLookup lookup = module ? ModuleLookup::Fallback : ModuleLookup::None;
            if (baseDirectory == nullptr || *baseDirectory == '\0' || path[0] == '/') {
                candidate = ResolveFromBase(state, std::nullopt, path, lookup, true, rejectWindowsRoot, followFinal, rootsOut);
            } else {
                const auto guestBase = GuestDirectoryForHostBase(state, std::filesystem::path(reinterpret_cast<const char8_t*>(baseDirectory)));
                if (!guestBase) return 13;
                candidate = ResolveFromBase(state, guestBase, path, lookup, true, rejectWindowsRoot, followFinal, rootsOut);
            }
        }
        if (!archived) AppArchiveRefuseOnly_nid_no_patch(candidate, path, "reading");
        resolved = std::move(candidate);
        if (allowedRootsOut != nullptr) *allowedRootsOut = std::move(roots);
        return 0;
    } catch (const std::bad_alloc&) {
        return 12;
    } catch (const GuestPathAmbiguityError&) {
        return 2;
    } catch (const std::filesystem::filesystem_error& error) {
        if (error.code() == std::errc::illegal_byte_sequence) return 2;
        return FilesystemError(error.code());
    }
}

extern "C" int ResolvePathInDirectoryError_nid_no_patch(const char* baseDirectory, const char* path, std::filesystem::path& resolved, bool module, bool archived) {
    return ResolvePathInDirectoryInternal(baseDirectory, path, resolved, module, archived, true);
}

extern "C" int ResolvePathInDirectoryNoFollowError_nid_no_patch(const char* baseDirectory, const char* path, std::filesystem::path& resolved, bool module, bool archived) {
    return ResolvePathInDirectoryInternal(baseDirectory, path, resolved, module, archived, false);
}

extern "C" int ResolvePathNoFollowWithRootsError_nid_no_patch(const char* baseDirectory, const char* path, std::filesystem::path& resolved, std::vector<std::filesystem::path>& allowedRoots, bool rejectWindowsRoot, bool module, bool archived) {
    return ResolvePathInDirectoryInternal(baseDirectory, path, resolved, module, archived, false, rejectWindowsRoot, &allowedRoots);
}

extern "C" int VerifyLinkTargetUnderRoots_nid_no_patch(const std::filesystem::path& resolvedLink, const std::vector<std::filesystem::path>& allowedRoots) {
    const RestoreErrno restore;
    const auto linkParent = resolvedLink.parent_path().empty() ? std::filesystem::path(".") : resolvedLink.parent_path();
    const auto error = CheckContainedUnderRoots(linkParent, resolvedLink, allowedRoots, std::nullopt, true);
    if (!error || error == std::errc::too_many_symbolic_link_levels) return 0;
    return FilesystemError(error);
}

extern "C" std::filesystem::path ResolvePathOrRelinkedModule_nid_no_patch(const char* path) {
    const RestoreErrno restore;
    auto resolved = ResolveLocked(path, ModuleLookup::Fallback, true);
    AppArchiveRefuseOnly_nid_no_patch(resolved, path, "reading");
    return resolved;
}

extern "C" std::filesystem::path ResolvePreferredModulePath_nid_no_patch(const char* path) {
    const RestoreErrno restore;
    auto resolved = ResolveLocked(path, ModuleLookup::PreferRelinked, true);
    AppArchiveRefuseOnly_nid_no_patch(resolved, path, "reading");
    return resolved;
}

extern "C" std::filesystem::path RelinkedModulePath_nid_no_patch(const std::filesystem::path& path) {
    const auto relinked = RelinkedModuleName(path);
    std::error_code error;
    if (std::filesystem::is_regular_file(relinked, error)) return relinked;
    const auto parent = relinked.parent_path().empty() ? std::filesystem::path(".") : relinked.parent_path();
    NameMatch names[] = {{relinked.filename().string()}, {path.filename().string(), std::nullopt, false, true}};
    MatchNames(parent, names);
    if (names[0].ambiguous || names[0].path) return MatchedModuleOrPath(path, relinked, names[0]);
    for (const char* directory : {"prx", "sce_module", "sce_modules"}) {
        NameMatch nested[] = {{relinked.filename().string()}};
        MatchNames(parent / directory, nested);
        if (nested[0].ambiguous || nested[0].path) return MatchedModuleOrPath(path, relinked, nested[0]);
    }
    return names[1].path ? *names[1].path : path;
}

extern "C" int SetWorkingDirectory_nid_no_patch(const char* resolved) {
    if (resolved == nullptr) return 14;
    auto& state = Directories();
    std::lock_guard lock(state.mutex);
    try {
        return SetWorkingDirectory(state, std::filesystem::path(reinterpret_cast<const char8_t*>(resolved)));
    } catch (const std::bad_alloc&) {
        return 12;
    } catch (const std::filesystem::filesystem_error& error) {
        return DirectoryFailure(error.code());
    }
}

extern "C" bool FinalPathComponentIsDot_nid_no_patch(const char* path) {
    std::string_view text(path);
    while (!text.empty() && (text.back() == '/' || text.back() == '\\')) text.remove_suffix(1);
    const auto separator = text.find_last_of("/\\");
    const auto component = text.substr(separator == std::string_view::npos ? 0 : separator + 1);
    return component == ".";
}

extern "C" int GuestChdir_nid_no_patch(const char* path) {
    if (!path) { errno = 14; return -1; }
    std::string copy;
    if (const int error = CopyGuestPath_nid_no_patch(path, copy)) { errno = error; return -1; }
    if (copy.empty()) { errno = 2; return -1; }
    try {
        AppArchiveReady_nid_no_patch();
        auto& state = Directories();
        std::lock_guard lock(state.mutex);
        const auto resolved = Resolve(state, copy.c_str(), ModuleLookup::None, true);
        AppArchiveRefuseOnly_nid_no_patch(resolved, copy.c_str(), "changing the working directory to");
        const int error = SetWorkingDirectory(state, resolved);
        if (error) { errno = error == 2 ? NotFoundError_nid_no_patch(resolved) : error; return -1; }
        return 0;
    } catch (const std::bad_alloc&) { errno = 12; return -1; }
      catch (const GuestPathAmbiguityError&) { errno = 2; return -1; }
      catch (const std::filesystem::filesystem_error& error) { errno = DirectoryFailure(error.code()); return -1; }
}

extern "C" int APS5_VABI chdir_nid_postfix(const char* path) {
    return GuestChdir_nid_no_patch(path);
}

extern "C" char* APS5_VABI getcwd_nid_postfix(char* buffer, std::size_t size) {
    if (buffer && size == 0) { errno = 22; return nullptr; }
    if (buffer && size == 1) { errno = 34; return nullptr; }
    try {
        auto& state = Directories();
        std::lock_guard lock(state.mutex);
        std::error_code error;
#ifdef _WIN32
        if (!IsDirectory(state.current, error)) {
#else
        if (!std::filesystem::is_directory(ShortHostPath(state, state.current), error)) {
#endif
            errno = error ? DirectoryFailure(error) : 2; return nullptr;
        }
        const auto relative = state.current.lexically_relative(state.root);
        const auto path = relative == "." ? std::string("/") : "/" + GuestFileName::FromHost(relative.generic_string());
        const auto required = path.size() + 1;
        if (buffer) {
            if (size < required) { errno = 34; return nullptr; }
            if (!GuestCopyOut_nid_no_patch(buffer, path.c_str(), required)) { errno = 14; return nullptr; }
            return buffer;
        }
        auto* const allocated = static_cast<char*>(ApplicationHeapAllocate_nid_no_patch(required));
        if (!allocated) { errno = 12; return nullptr; }
        std::memcpy(allocated, path.c_str(), required);
        return allocated;
    } catch (const std::bad_alloc&) { errno = 12; return nullptr; }
      catch (const std::filesystem::filesystem_error& error) { errno = DirectoryFailure(error.code()); return nullptr; }
}

#ifdef _WIN32
extern "C" int WindowsOpenError_nid_no_patch(unsigned long error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_FILENAME_EXCED_RANGE:
        return ENOENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
    case ERROR_NETWORK_ACCESS_DENIED:
    case ERROR_CANNOT_MAKE:
    case ERROR_DRIVE_LOCKED:
        return EACCES;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return EEXIST;
    case ERROR_TOO_MANY_OPEN_FILES:
        return EMFILE;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        return ENOMEM;
    case ERROR_DISK_FULL:
        return ENOSPC;
    case ERROR_CANT_RESOLVE_FILENAME:
        return ELOOP;
    default:
        return EINVAL;
    }
}

extern "C" _invalid_parameter_handler _set_thread_local_invalid_parameter_handler(_invalid_parameter_handler);
static DWORD StandardHandleId(int descriptor) {
    return descriptor == 0 ? STD_INPUT_HANDLE : descriptor == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE;
}
extern "C" void* HostStandardHandle_nid_no_patch(int descriptor) {
    if (descriptor < 0 || descriptor > 2) return nullptr;
    const HANDLE current = GetStdHandle(StandardHandleId(descriptor));
    if (current == nullptr || current == INVALID_HANDLE_VALUE) return nullptr;
    const auto previous = _set_thread_local_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, std::uintptr_t) {});
    const auto owned = ::_get_osfhandle(descriptor);
    _set_thread_local_invalid_parameter_handler(previous);
    if (reinterpret_cast<HANDLE>(owned) != current) return current;
    HANDLE kept = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), current, GetCurrentProcess(), &kept, 0, TRUE, DUPLICATE_SAME_ACCESS))
        throw std::runtime_error("Cannot keep the host standard handle of descriptor " + std::to_string(descriptor));
    return kept;
}
extern "C" void KeepStandardHandle_nid_no_patch(int descriptor, void* handle) {
    if (handle != nullptr && !SetStdHandle(StandardHandleId(descriptor), handle))
        throw std::runtime_error("Cannot keep the host standard handle of descriptor " + std::to_string(descriptor));
}
extern "C" int DuplicateHostDescriptor_nid_no_patch(int descriptor) {
    const auto previous = _set_thread_local_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, std::uintptr_t) {});
    const int kept = ::_dup(descriptor);
    _set_thread_local_invalid_parameter_handler(previous);
    return kept;
}
#endif

namespace {

std::atomic<std::uint64_t> notImplementedCalls{0};

}

extern "C" [[noreturn]] void (NotImplemented_nid_no_patch)(const char* funcName) {
    NotImplementedAt_nid_no_patch(funcName, "", 0);
}

extern "C" [[noreturn]] void NotImplementedAt_nid_no_patch(const char* funcName, const char* file, int line) {
    notImplementedCalls.fetch_add(1, std::memory_order_relaxed);
    LibcRunReportMissingFunction_nid_no_patch(funcName, file, line);
    throw std::runtime_error(std::string(funcName) + " not implemented");
}

extern "C" [[noreturn]] void (GuestFault_nid_no_patch)(const char* funcName) {
    GuestFaultAt_nid_no_patch(funcName, "", 0);
}

extern "C" [[noreturn]] void GuestFaultAt_nid_no_patch(const char* funcName, const char* file, int line) {
    std::string message = std::string(funcName) + " called with an input the console module faults on";
    if (file != nullptr && *file != '\0') message += std::string(" at ") + file + ":" + std::to_string(line);
    throw GuestFaultError(message);
}

extern "C" std::uint64_t NotImplementedCalls_nid_no_patch() {
    return notImplementedCalls.load(std::memory_order_relaxed);
}
