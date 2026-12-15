#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTENVIRONMENT_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTENVIRONMENT_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include "prx/libc/include/HostExecutable.hpp"
#include <cwchar>
#include <windows.h>
extern "C" bool SnapshotHostEnvironmentWide_nid_no_patch(std::vector<std::wstring>& entries);
#else
extern "C" void SnapshotHostEnvironment_nid_no_patch(std::vector<std::string>& entries);
extern "C" bool ReadHostEnvironment_nid_no_patch(const char* name, std::string& value);
extern "C" bool SetHostEnvironmentIfAbsent_nid_no_patch(const char* name, const char* value);
#endif

namespace HostEnvironment {

enum class LaunchKind {
    Spawn,
    Replace,
};

inline bool IsValidUtf8(std::string_view text) {
    const std::size_t size = text.size();
    for (std::size_t index = 0; index < size;) {
        const auto byte = static_cast<unsigned char>(text[index]);
        if (byte == 0) return false;
        if (byte <= 0x7fu) {
            ++index;
            continue;
        }
        if (byte >= 0xc2u && byte <= 0xdfu) {
            if (index + 1 >= size) return false;
            const auto b1 = static_cast<unsigned char>(text[index + 1]);
            if ((b1 & 0xc0u) != 0x80u) return false;
            index += 2;
            continue;
        }
        if (byte >= 0xe0u && byte <= 0xefu) {
            if (index + 2 >= size) return false;
            const auto b1 = static_cast<unsigned char>(text[index + 1]);
            const auto b2 = static_cast<unsigned char>(text[index + 2]);
            if ((b1 & 0xc0u) != 0x80u || (b2 & 0xc0u) != 0x80u) return false;
            if (byte == 0xe0u && b1 < 0xa0u) return false;
            if (byte == 0xedu && b1 >= 0xa0u) return false;
            index += 3;
            continue;
        }
        if (byte >= 0xf0u && byte <= 0xf4u) {
            if (index + 3 >= size) return false;
            const auto b1 = static_cast<unsigned char>(text[index + 1]);
            const auto b2 = static_cast<unsigned char>(text[index + 2]);
            const auto b3 = static_cast<unsigned char>(text[index + 3]);
            if ((b1 & 0xc0u) != 0x80u || (b2 & 0xc0u) != 0x80u || (b3 & 0xc0u) != 0x80u) return false;
            if (byte == 0xf0u && b1 < 0x90u) return false;
            if (byte == 0xf4u && b1 > 0x8fu) return false;
            index += 4;
            continue;
        }
        return false;
    }
    return true;
}

inline std::string LowercaseAscii(std::string_view text) {
    std::string lower;
    lower.reserve(text.size());
    for (const char ch : text) {
        if (ch >= 'A' && ch <= 'Z') {
            lower.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            lower.push_back(ch);
        }
    }
    return lower;
}

inline bool IsBlockedGuestVariable(std::string_view name) {
    if (name.empty()) return true;
    const std::string lower = LowercaseAscii(name);
    constexpr std::array<std::string_view, 39> BlockedPrefixes = {
        "ld_",
        "dyld_",
        "anyps5_",
        "aps5_",
        "python",
        "perl",
        "sdl_",
        "vk_",
        "enable_vk_layer_",
        "disable_vk_layer_",
        "renderdoc_",
        "mesa_",
        "libgl_",
        "egl_",
        "__egl_",
        "__glx_",
        "gbm_",
        "gallium_",
        "dri_",
        "drirc_",
        "libva_",
        "vdpau_",
        "radv_",
        "anv_",
        "nvk_",
        "aco_",
        "__gl_",
        "__nv_",
        "nv_",
        "nvidia_",
        "cuda_",
        "amd_",
        "amdvlk_",
        "hsa_",
        "rocr_",
        "dxvk_",
        "vkd3d_",
        "wine",
        "xdg_",
    };
    for (const std::string_view prefix : BlockedPrefixes) {
        if (lower.starts_with(prefix)) return true;
    }
    constexpr std::array<std::string_view, 31> BlockedNames = {
        "appdata",
        "bash_env",
        "comspec",
        "env",
        "gconv_path",
        "getconf_dir",
        "glibc_tunables",
        "home",
        "hostaliases",
        "ifs",
        "localappdata",
        "localdomain",
        "malloc_check_",
        "malloc_trace",
        "nlspath",
        "node_options",
        "openssl_conf",
        "openssl_engines",
        "path",
        "pathext",
        "res_options",
        "resolv_host_conf",
        "ssl_cert_dir",
        "ssl_cert_file",
        "systemroot",
        "temp",
        "tmp",
        "tmpdir",
        "userprofile",
        "windir",
        "zdotdir",
    };
    return std::binary_search(BlockedNames.begin(), BlockedNames.end(), std::string_view(lower));
}

inline bool IsBlockedGuestEntry(std::string_view name, std::string_view value) {
    if (LowercaseAscii(name) == "aps5_report" && value == "0") {
        return false;
    }
    return IsBlockedGuestVariable(name);
}

inline bool IsAnyPs5HostVariable(std::string_view name) {
    if (name.empty()) return false;
    const std::string lower = LowercaseAscii(name);
    return lower.starts_with("anyps5_") || lower.starts_with("aps5_");
}

inline bool IsForwardedAnyPs5HostEntry(std::string_view name, bool isEmpty, bool isZero, LaunchKind kind = LaunchKind::Spawn) {
    if (name.empty()) return false;
    const std::string lower = LowercaseAscii(name);
    if (lower == "aps5_report") {
        return isZero;
    }
    if (lower == "aps5_net_disconnected") {
        return true;
    }
    if (lower == "aps5_eboot") {
        return !isEmpty;
    }
    constexpr std::array<std::string_view, 4> NonZeroOptOutNames = {
        "anyps5_no_shader_cache",
        "aps5_pipeline_cache_no_load",
        "aps5_pipeline_cache_no_save",
        "aps5_shader_cache_no_prune",
    };
    if (std::binary_search(NonZeroOptOutNames.begin(), NonZeroOptOutNames.end(), std::string_view(lower))) {
        return !isEmpty && !isZero;
    }
    if (kind == LaunchKind::Replace) {
        constexpr std::array<std::string_view, 3> ReplaceForwardedNames = {
            "anyps5_log_file",
            "anyps5_log_keep",
            "anyps5_log_max_bytes",
        };
        return std::binary_search(ReplaceForwardedNames.begin(), ReplaceForwardedNames.end(), std::string_view(lower));
    }
    return false;
}

inline bool IsForwardedAnyPs5HostEntry(std::string_view name, std::string_view value, LaunchKind kind = LaunchKind::Spawn) {
    return IsForwardedAnyPs5HostEntry(name, value.empty(), value == "0", kind);
}

inline bool IsParentOnlyHostEntry(std::string_view name, std::string_view value, LaunchKind kind = LaunchKind::Spawn) {
    if (!IsAnyPs5HostVariable(name)) return false;
    return !IsForwardedAnyPs5HostEntry(name, value, kind);
}

inline bool IsPolicyRequiredHostEntry(std::string_view name, std::string_view value, LaunchKind kind = LaunchKind::Spawn) {
    return IsAnyPs5HostVariable(name) && IsForwardedAnyPs5HostEntry(name, value, kind);
}

inline bool IsValidGuestEntry(std::string_view entry, std::string_view& name) {
    if (entry.empty()) return false;
    if (!IsValidUtf8(entry)) return false;
    const std::size_t separator = entry.find('=');
    if (separator == std::string_view::npos || separator == 0) return false;
    name = entry.substr(0, separator);
    return true;
}

inline void AppendPosixHostEntry(std::string_view entry, std::vector<std::string>& merged, std::unordered_map<std::string, std::size_t>& indices, LaunchKind kind = LaunchKind::Spawn, bool policyOnly = false) {
    const std::size_t separator = entry.find('=');
    const std::string_view keyView = separator == std::string_view::npos ? entry : entry.substr(0, separator);
    const std::string_view valueView = separator == std::string_view::npos ? std::string_view{} : entry.substr(separator + 1);
    if (policyOnly ? !IsPolicyRequiredHostEntry(keyView, valueView, kind) : IsParentOnlyHostEntry(keyView, valueView, kind)) return;
    const std::string key(keyView);
    if (const auto existing = indices.find(key); existing != indices.end()) {
        merged[existing->second] = std::string(entry);
    } else {
        indices.emplace(key, merged.size());
        merged.emplace_back(entry);
    }
}

inline void AppendPosixHostEnvironment(char* const* hostEnvironment, std::vector<std::string>& merged, std::unordered_map<std::string, std::size_t>& indices, LaunchKind kind = LaunchKind::Spawn, bool policyOnly = false) {
    if (hostEnvironment == nullptr) return;
    for (std::size_t index = 0; hostEnvironment[index] != nullptr; ++index) {
        AppendPosixHostEntry(hostEnvironment[index], merged, indices, kind, policyOnly);
    }
}

inline void AppendPosixHostEnvironment(const std::vector<std::string>& hostEnvironment, std::vector<std::string>& merged, std::unordered_map<std::string, std::size_t>& indices, LaunchKind kind = LaunchKind::Spawn, bool policyOnly = false) {
    for (const auto& entry : hostEnvironment) {
        AppendPosixHostEntry(entry, merged, indices, kind, policyOnly);
    }
}

inline void AppendPosixGuestEntry(std::string_view entry, std::vector<std::string>& merged, std::unordered_map<std::string, std::size_t>& indices) {
    std::string_view name;
    if (!IsValidGuestEntry(entry, name)) return;
    const std::string_view value = entry.substr(name.size() + 1);
    if (IsBlockedGuestEntry(name, value)) return;
    const std::string key(name);
    if (const auto existing = indices.find(key); existing != indices.end()) {
        merged[existing->second] = std::string(entry);
    } else {
        indices.emplace(key, merged.size());
        merged.emplace_back(entry);
    }
}

inline std::vector<std::string> MergePosixEnvironment(const std::vector<std::string>& hostEnvironment, const std::vector<std::string>& guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> merged;
    std::unordered_map<std::string, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendPosixHostEnvironment(hostEnvironment, merged, indices, kind, policyOnly);
    if (mergeGuest) {
        for (const auto& entry : guestEnvironment) {
            AppendPosixGuestEntry(entry, merged, indices);
        }
    }
    return merged;
}

inline std::vector<std::string> MergePosixEnvironment(const std::vector<std::string>& hostEnvironment, char* const* guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> merged;
    std::unordered_map<std::string, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendPosixHostEnvironment(hostEnvironment, merged, indices, kind, policyOnly);
    if (mergeGuest && guestEnvironment != nullptr) {
        for (std::size_t index = 0; guestEnvironment[index] != nullptr; ++index) {
            AppendPosixGuestEntry(guestEnvironment[index], merged, indices);
        }
    }
    return merged;
}

inline std::vector<std::string> MergePosixEnvironment(char* const* hostEnvironment, const std::vector<std::string>& guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> merged;
    std::unordered_map<std::string, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendPosixHostEnvironment(hostEnvironment, merged, indices, kind, policyOnly);
    if (mergeGuest) {
        for (const auto& entry : guestEnvironment) {
            AppendPosixGuestEntry(entry, merged, indices);
        }
    }
    return merged;
}

inline std::vector<std::string> MergePosixEnvironment(char* const* hostEnvironment, char* const* guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> merged;
    std::unordered_map<std::string, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendPosixHostEnvironment(hostEnvironment, merged, indices, kind, policyOnly);
    if (mergeGuest && guestEnvironment != nullptr) {
        for (std::size_t index = 0; guestEnvironment[index] != nullptr; ++index) {
            AppendPosixGuestEntry(guestEnvironment[index], merged, indices);
        }
    }
    return merged;
}

#ifndef _WIN32
inline std::vector<std::string> BuildPosixEnvironment(const std::vector<std::string>& guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> hostSnapshot;
    SnapshotHostEnvironment_nid_no_patch(hostSnapshot);
    return MergePosixEnvironment(hostSnapshot, guestEnvironment, mergeGuest, kind);
}

inline std::vector<std::string> BuildPosixEnvironment(char* const* guestEnvironment, bool mergeGuest, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::string> hostSnapshot;
    SnapshotHostEnvironment_nid_no_patch(hostSnapshot);
    return MergePosixEnvironment(hostSnapshot, guestEnvironment, mergeGuest, kind);
}
#endif

#ifdef _WIN32
inline std::wstring LowercaseAsciiWide(std::wstring_view text) {
    std::wstring lower;
    lower.reserve(text.size());
    for (const wchar_t ch : text) {
        if (ch >= L'A' && ch <= L'Z') {
            lower.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            lower.push_back(ch);
        }
    }
    return lower;
}

inline bool IsParentOnlyHostEntryWide(std::wstring_view name, std::wstring_view value, LaunchKind kind = LaunchKind::Spawn) {
    std::string asciiName;
    asciiName.reserve(name.size());
    for (const wchar_t ch : name) {
        if (ch < 0 || ch > 0x7f) return false;
        asciiName.push_back(static_cast<char>(ch));
    }
    if (!IsAnyPs5HostVariable(asciiName)) return false;
    return !IsForwardedAnyPs5HostEntry(asciiName, value.empty(), value == L"0", kind);
}

inline bool IsPolicyRequiredHostEntryWide(std::wstring_view name, std::wstring_view value, LaunchKind kind = LaunchKind::Spawn) {
    std::string asciiName;
    asciiName.reserve(name.size());
    for (const wchar_t ch : name) {
        if (ch < 0 || ch > 0x7f) return false;
        asciiName.push_back(static_cast<char>(ch));
    }
    return IsAnyPs5HostVariable(asciiName) && IsForwardedAnyPs5HostEntry(asciiName, value.empty(), value == L"0", kind);
}

inline void AppendWindowsHostEnvironment(std::vector<std::wstring>& entries, std::unordered_map<std::wstring, std::size_t>& indices, const char* function, LaunchKind kind = LaunchKind::Spawn, bool policyOnly = false) {
    constexpr wchar_t ParentPrefix[] = L"ANYPS5_LOADEXEC_PARENT=";
    constexpr wchar_t SkipPrefix[] = L"ANYPS5_LOADEXEC_ARGV_SKIP=";
    std::vector<std::wstring> inherited;
    if (!SnapshotHostEnvironmentWide_nid_no_patch(inherited)) {
        throw std::runtime_error(std::string(function) + ": cannot read the process environment");
    }
    for (const auto& entry : inherited) {
        if (_wcsnicmp(entry.c_str(), ParentPrefix, std::size(ParentPrefix) - 1) == 0 ||
            _wcsnicmp(entry.c_str(), SkipPrefix, std::size(SkipPrefix) - 1) == 0) {
            continue;
        }
        const std::size_t separator = entry.find(L'=');
        if (separator != std::wstring::npos && separator > 0) {
            const std::wstring key = LowercaseAsciiWide(std::wstring_view(entry).substr(0, separator));
            const std::wstring_view value = std::wstring_view(entry).substr(separator + 1);
            if (policyOnly ? !IsPolicyRequiredHostEntryWide(key, value, kind) : IsParentOnlyHostEntryWide(key, value, kind)) continue;
            if (const auto existing = indices.find(key); existing != indices.end()) {
                entries[existing->second] = entry;
            } else {
                indices.emplace(key, entries.size());
                entries.push_back(entry);
            }
        } else if (!policyOnly) {
            entries.push_back(entry);
        }
    }
}

inline void AppendWindowsGuestEntry(std::string_view entry, std::vector<std::wstring>& entries, std::unordered_map<std::wstring, std::size_t>& indices, const char* function) {
    std::string_view name;
    if (!IsValidGuestEntry(entry, name)) return;
    const std::string_view value = entry.substr(name.size() + 1);
    if (IsBlockedGuestEntry(name, value)) return;
    std::wstring wide = HostExecutable::Wide(std::string(entry), function);
    const std::size_t separator = wide.find(L'=');
    if (separator == std::wstring::npos || separator == 0) return;
    const std::wstring key = LowercaseAsciiWide(std::wstring_view(wide).substr(0, separator));
    if (const auto existing = indices.find(key); existing != indices.end()) {
        entries[existing->second] = std::move(wide);
    } else {
        indices.emplace(key, entries.size());
        entries.push_back(std::move(wide));
    }
}

inline std::vector<std::wstring> BuildWindowsEnvironmentEntries(const std::vector<std::string>& guestEnvironment, bool mergeGuest, const char* function, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::wstring> entries;
    std::unordered_map<std::wstring, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendWindowsHostEnvironment(entries, indices, function, kind, policyOnly);
    if (mergeGuest) {
        for (const auto& entry : guestEnvironment) {
            AppendWindowsGuestEntry(entry, entries, indices, function);
        }
    }
    return entries;
}

inline std::vector<std::wstring> BuildWindowsEnvironmentEntries(char* const* guestEnvironment, bool mergeGuest, const char* function, LaunchKind kind = LaunchKind::Spawn) {
    std::vector<std::wstring> entries;
    std::unordered_map<std::wstring, std::size_t> indices;
    const bool policyOnly = kind == LaunchKind::Spawn && mergeGuest;
    AppendWindowsHostEnvironment(entries, indices, function, kind, policyOnly);
    if (mergeGuest && guestEnvironment != nullptr) {
        for (std::size_t index = 0; guestEnvironment[index] != nullptr; ++index) {
            AppendWindowsGuestEntry(guestEnvironment[index], entries, indices, function);
        }
    }
    return entries;
}

inline std::vector<wchar_t> EncodeWindowsEnvironmentBlock(std::vector<std::wstring> entries) {
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) { return _wcsicmp(left.c_str(), right.c_str()) < 0; });
    std::vector<wchar_t> block;
    for (const auto& entry : entries) {
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}
#endif

}

#endif
