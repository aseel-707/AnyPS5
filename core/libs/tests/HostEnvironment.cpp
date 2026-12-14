#include "prx/libc/include/HostEnvironment.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "host_environment: %s\n", message);
        std::abort();
    }
}

bool Contains(const std::vector<std::string>& entries, std::string_view expected) {
    for (const auto& entry : entries) {
        if (entry == expected) return true;
    }
    return false;
}

bool HasName(const std::vector<std::string>& entries, std::string_view name) {
    for (const auto& entry : entries) {
        const std::size_t sep = entry.find('=');
        const std::string_view key = sep == std::string::npos ? std::string_view(entry) : std::string_view(entry).substr(0, sep);
        if (key == name) return true;
    }
    return false;
}

}

int main() {
    const char* const blocked[] = {
        "",
        "LD_PRELOAD",
        "ld_library_path",
        "Ld_Audit",
        "DYLD_INSERT_LIBRARIES",
        "dyld_framework_path",
        "ANYPS5_MAIN_EXECUTABLE",
        "anyps5_shader_cache_dir",
        "AnyPs5_LoadExec_Parent",
        "APS5_EBOOT",
        "aps5_dump_shaders",
        "GCONV_PATH",
        "GETCONF_DIR",
        "GLIBC_TUNABLES",
        "HOSTALIASES",
        "LOCALDOMAIN",
        "MALLOC_CHECK_",
        "MALLOC_TRACE",
        "NLSPATH",
        "RESOLV_HOST_CONF",
        "RES_OPTIONS",
        "SDL_DYNAMIC_API",
        "sdl_dynamic_api",
        "Sdl_Dynamic_Api",
        "TMPDIR",
        "SSL_CERT_FILE",
        "SSL_CERT_DIR",
        "OPENSSL_CONF",
        "OPENSSL_ENGINES",
        "PATH",
        "path",
        "IFS",
        "ENV",
        "BASH_ENV",
        "ZDOTDIR",
        "PYTHONPATH",
        "pythonhome",
        "PERL5LIB",
        "perlopt",
        "NODE_OPTIONS",
        "PATHEXT",
        "COMSPEC",
        "SYSTEMROOT",
        "WINDIR",
        "APPDATA",
        "LOCALAPPDATA",
        "USERPROFILE",
        "TEMP",
        "TMP",
        "HOME",
        "XDG_CONFIG_HOME",
        "XDG_CONFIG_DIRS",
        "XDG_DATA_HOME",
        "XDG_DATA_DIRS",
        "XDG_CACHE_HOME",
        "VK_DRIVER_FILES",
        "VK_ADD_DRIVER_FILES",
        "vk_add_driver_files",
        "VK_ICD_FILENAMES",
        "VK_LAYER_PATH",
        "VK_ADD_LAYER_PATH",
        "VK_IMPLICIT_LAYER_PATH",
        "VK_ADD_IMPLICIT_LAYER_PATH",
        "VK_INSTANCE_LAYERS",
        "VK_LOADER_DEBUG",
        "VK_LOADER_LAYERS_ENABLE",
        "VK_LOADER_LAYERS_DISABLE",
        "VK_LOADER_LAYERS_ALLOW",
        "VK_LOADER_DRIVERS_SELECT",
        "VK_LOADER_DRIVERS_DISABLE",
        "VK_LOADER_SETTINGS_PATH",
        "VK_LOADER_DISABLE_INST_EXT_FILTER",
        "VK_LAYER_SETTINGS_PATH",
        "VK_KHRONOS_VALIDATION_VALIDATE_CORE",
        "ENABLE_VK_LAYER_VALVE_steam_overlay_1",
        "DISABLE_VK_LAYER_AMD_SWITCHABLE_GRAPHICS_1",
        "RENDERDOC_HOOK_EGL",
        "SDL_VIDEODRIVER",
        "SDL_GAMECONTROLLERCONFIG_FILE",
        "MESA_LOADER_DRIVER_OVERRIDE",
        "MESA_VK_DEVICE_SELECT",
        "MESA_SHADER_CACHE_DIR",
        "MESA_GLSL_CACHE_DIR",
        "MESA_DRIRC",
        "LIBGL_DRIVERS_PATH",
        "EGL_DRIVERS_PATH",
        "EGL_DRIVER",
        "__EGL_VENDOR_LIBRARY_DIRS",
        "__EGL_VENDOR_LIBRARY_FILENAMES",
        "__EGL_EXTERNAL_PLATFORM_CONFIG_FILENAMES",
        "__GLX_VENDOR_LIBRARY_NAME",
        "GBM_BACKENDS_PATH",
        "GALLIUM_DRIVER",
        "DRI_PRIME",
        "DRIRC_CONFIGDIR",
        "LIBVA_DRIVERS_PATH",
        "VDPAU_DRIVER_PATH",
        "RADV_TRACE_FILE",
        "RADV_TRAP_HANDLER_SHADER",
        "ANV_DEBUG",
        "NVK_DEBUG",
        "ACO_DEBUG",
        "__GL_SHADER_DISK_CACHE_PATH",
        "__GL_APPLICATION_PROFILE",
        "__NV_PRIME_RENDER_OFFLOAD",
        "NV_SHADER_DISK_CACHE_PATH",
        "NVIDIA_DRIVER_CAPABILITIES",
        "CUDA_INJECTION64_PATH",
        "AMD_VULKAN_ICD",
        "AMDVLK_CONFIG_PATH",
        "HSA_TOOLS_LIB",
        "ROCR_VISIBLE_DEVICES",
        "DXVK_CONFIG_FILE",
        "DXVK_STATE_CACHE_PATH",
        "DXVK_LOG_PATH",
        "VKD3D_CONFIG",
        "VKD3D_SHADER_CACHE_PATH",
        "VKD3D_SHADER_OVERRIDE",
        "WINEDLLOVERRIDES",
        "WINEDLLPATH",
    };
    for (const char* name : blocked) {
        Require(HostEnvironment::IsBlockedGuestVariable(name), name);
        Require(HostEnvironment::IsBlockedGuestEntry(name, "/evil/payload"), name);
    }

    {
        const std::vector<std::string> trustedHost = {"PATH=/usr/bin"};
        std::vector<std::string> graphicsGuestEnv;
        for (const char* name : blocked) {
            if (name[0] == '\0') continue;
            graphicsGuestEnv.push_back(std::string(name) + "=/evil/payload");
        }
        graphicsGuestEnv.emplace_back("GUEST_BENIGN_GRAPHICS_CHECK=ok");
        for (const auto kind : {HostEnvironment::LaunchKind::Spawn, HostEnvironment::LaunchKind::Replace}) {
            const auto mergedGraphics = HostEnvironment::MergePosixEnvironment(trustedHost, graphicsGuestEnv, true, kind);
            for (const char* name : blocked) {
                if (name[0] == '\0') continue;
                Require(!Contains(mergedGraphics, std::string(name) + "=/evil/payload"), name);
            }
            Require(Contains(mergedGraphics, "GUEST_BENIGN_GRAPHICS_CHECK=ok"), "benign var kept alongside blocked graphics vars");
        }
    }

    const char* const allowed[] = {
        "GUEST_APP_MODE",
        "EXEC_SECOND",
        "LANG",
        "GAME_SAVE_SLOT",
        "MY_LD_VAR",
        "CUSTOM_PATH_VAR",
    };
    for (const char* name : allowed) {
        Require(!HostEnvironment::IsBlockedGuestVariable(name), name);
    }

    std::string_view parsedName;
    Require(HostEnvironment::IsValidGuestEntry("KEY=VALUE", parsedName) && parsedName == "KEY", "valid KEY=VALUE");
    Require(HostEnvironment::IsValidGuestEntry("KEY=", parsedName) && parsedName == "KEY", "valid empty value");
    Require(HostEnvironment::IsValidGuestEntry("UTF8_KEY=\xd0\x9a\xd0\xb8\xd1\x80", parsedName) && parsedName == "UTF8_KEY", "valid UTF-8");
    Require(!HostEnvironment::IsValidGuestEntry("", parsedName), "empty entry rejected");
    Require(!HostEnvironment::IsValidGuestEntry("NO_EQUALS", parsedName), "missing equals rejected");
    Require(!HostEnvironment::IsValidGuestEntry("=VALUE", parsedName), "empty name rejected");
    Require(!HostEnvironment::IsValidGuestEntry(std::string_view("A=B\0C", 5), parsedName), "embedded NUL rejected");
    Require(!HostEnvironment::IsValidGuestEntry("A=\xff\xfe", parsedName), "invalid UTF-8 bytes rejected");
    Require(!HostEnvironment::IsValidGuestEntry("A=\xc0\xaf", parsedName), "overlong UTF-8 rejected");
    Require(!HostEnvironment::IsValidGuestEntry("A=\xed\xa0\x80", parsedName), "surrogate UTF-8 rejected");

    char h1[] = "PATH=/usr/bin";
    char h2[] = "ANYPS5_MAIN_EXECUTABLE=/trusted/eboot";
    char h3[] = "APS5_EBOOT=/trusted/eboot";
    char h4[] = "LD_LIBRARY_PATH=/trusted/lib";
    char h5[] = "BENIGN_HOST=from_host";
    char h6[] = "APS5_PAD_RECORD=/tmp/parent-pad.txt";
    char h7[] = "ANYPS5_LOG_FILE=/tmp/parent.log";
    char h8[] = "ANYPS5_LOG_MAX_BYTES=65536";
    char h9[] = "ANYPS5_LOG_KEEP=3";
    char h10[] = "APS5_FRAME_CAPTURE=/tmp/frames";
    char h11[] = "ANYPS5_STORAGE_FOLDER=/tmp/usb-mount";
    char h12[] = "APS5_DUMP_FRAMES=4";
    char h13[] = "APS5_DUMP_FRAMES_EVERY=2";
    char h14[] = "AMBIENT_HOST_SECRET=top-secret-token";
    char* const hostEnv[] = {h1, h2, h3, h4, h5, h6, h7, h8, h9, h10, h11, h12, h13, h14, nullptr};

    char g1[] = "ANYPS5_MAIN_EXECUTABLE=/evil/eboot";
    char g2[] = "ANYPS5_SHADER_CACHE_DIR=/evil/cache";
    char g3[] = "APS5_EBOOT=/evil/eboot";
    char g4[] = "LD_LIBRARY_PATH=/evil/lib";
    char g5[] = "LD_PRELOAD=/evil/preload.so";
    char g6[] = "PATH=/evil/bin";
    char g7[] = "NO_EQUALS";
    char g8[] = "BAD_UTF8=\xff\xfe";
    char g9[] = "BENIGN_HOST=from_guest";
    char g10[] = "BENIGN_GUEST=ok";
    char g11[] = "ANYPS5_STORAGE_FOLDER=/evil/usb";
    char g12[] = "ANYPS5_LOG_FILE=/evil/log.txt";
    char g13[] = "APS5_DUMP_FRAMES=99";
    char g14[] = "SDL_DYNAMIC_API=/evil/libSDL2.so";
    char g15[] = "sdl_dynamic_api=/evil/libSDL2-lower.so";
    char* const guestEnv[] = {g1, g2, g3, g4, g5, g6, g7, g8, g9, g10, g11, g12, g13, g14, g15, nullptr};

    const char* const parentOnlyAnyPs5Variables[] = {
        "ANYPS5_STORAGE_FOLDER",
        "APS5_USB_STORAGE_PASSTHROUGH",
        "APS5_PAD_RECORD",
        "aps5_pad_record",
        "APS5_PAD_REPLAY",
        "APS5_PAD_INPUT_FILE",
        "APS5_PAD_SCRIPT",
        "APS5_PAD_SCRIPT_LIVE",
        "APS5_DUMP_FRAMES",
        "APS5_DUMP_FRAMES_EVERY",
        "APS5_FRAME_CAPTURE",
        "APS5_DUMP_SUBMITS",
        "APS5_DUMP_IR",
        "APS5_DUMP_SPIRV",
        "APS5_CAPTURE_TRACE",
        "APS5_CAPTURE_TRACE_PATH",
        "APS5_TRACE_DIR",
        "APS5_TRACE_CALLS_FILE",
        "APS5_TRACE_CALLS_GRAPH_FILE",
        "APS5_TRACE_TRIGGER_FILE",
        "APS5_VIDEOOUT_TELEMETRY_DIR",
        "APS5_VIDEOOUT_FLIP_TIMING",
        "ANYPS5_SCREENSHOTS",
        "APS5_SCREENSHOT_TRIGGER",
        "ANYPS5_OPEN_URLS",
        "ANYPS5_SHADER_CACHE_DIR",
        "ANYPS5_SYSTEM_FONTS",
        "ANYPS5_INPUT_CONFIG",
        "APS5_SKIP_SHADER_FILE",
        "ANYPS5_MAIN_EXECUTABLE",
        "ANYPS5_LOADEXEC_PARENT",
        "ANYPS5_LOADEXEC_ARGV_SKIP",
        "ANYPS5_FUTURE_ACCESS_GRANT",
        "APS5_FUTURE_CAPTURE_PATH",
    };
    for (const char* name : parentOnlyAnyPs5Variables) {
        Require(HostEnvironment::IsAnyPs5HostVariable(name), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "1", HostEnvironment::LaunchKind::Spawn), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "1", HostEnvironment::LaunchKind::Replace), name);
    }

    const char* const replaceForwardedVariables[] = {
        "ANYPS5_LOG_FILE",
        "ANYPS5_LOG_MAX_BYTES",
        "ANYPS5_LOG_KEEP",
    };
    for (const char* name : replaceForwardedVariables) {
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "/trusted/path", HostEnvironment::LaunchKind::Spawn), name);
        Require(!HostEnvironment::IsParentOnlyHostEntry(name, "/trusted/path", HostEnvironment::LaunchKind::Replace), name);
    }

    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_EBOOT", "/trusted/eboot", HostEnvironment::LaunchKind::Spawn), "host APS5_EBOOT forwarded on Spawn");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_EBOOT", "/trusted/eboot", HostEnvironment::LaunchKind::Replace), "host APS5_EBOOT forwarded on Replace");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_EBOOT", "", HostEnvironment::LaunchKind::Spawn), "empty host APS5_EBOOT stripped on Spawn");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_EBOOT", "", HostEnvironment::LaunchKind::Replace), "empty host APS5_EBOOT stripped on Replace");
    Require(HostEnvironment::IsPolicyRequiredHostEntry("APS5_EBOOT", "/trusted/eboot", HostEnvironment::LaunchKind::Spawn), "host APS5_EBOOT is policy-required on Spawn");
    Require(!HostEnvironment::IsPolicyRequiredHostEntry("APS5_EBOOT", "", HostEnvironment::LaunchKind::Spawn), "empty host APS5_EBOOT is not policy-required on Spawn");

    Require(!HostEnvironment::IsBlockedGuestEntry("APS5_REPORT", "0"), "guest APS5_REPORT=0 opt-out allowed");
    Require(!HostEnvironment::IsBlockedGuestEntry("aps5_report", "0"), "guest aps5_report=0 opt-out allowed");
    Require(HostEnvironment::IsBlockedGuestEntry("APS5_REPORT", "1"), "guest APS5_REPORT=1 opt-in blocked");
    Require(HostEnvironment::IsBlockedGuestEntry("APS5_REPORT", ""), "guest empty APS5_REPORT blocked");
    Require(HostEnvironment::IsBlockedGuestEntry("APS5_REPORT", "off"), "guest non-zero APS5_REPORT blocked");

    Require(!HostEnvironment::IsParentOnlyHostEntry("PATH", "/usr/bin", HostEnvironment::LaunchKind::Spawn), "PATH stays inheritable");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "0", HostEnvironment::LaunchKind::Spawn), "APS5_REPORT=0 opt-out stays inheritable on Spawn");
    Require(!HostEnvironment::IsParentOnlyHostEntry("aps5_report", "0", HostEnvironment::LaunchKind::Spawn), "aps5_report=0 case-insensitive opt-out stays inheritable on Spawn");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "0", HostEnvironment::LaunchKind::Replace), "APS5_REPORT=0 opt-out stays inheritable on Replace");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "1", HostEnvironment::LaunchKind::Spawn), "APS5_REPORT=1 opt-in is parent-only on Spawn");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "1", HostEnvironment::LaunchKind::Replace), "APS5_REPORT=1 opt-in is parent-only on Replace");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "", HostEnvironment::LaunchKind::Spawn), "empty APS5_REPORT is parent-only");

    const char* const nonZeroOptOutVariables[] = {
        "ANYPS5_NO_SHADER_CACHE",
        "anyps5_no_shader_cache",
        "APS5_SHADER_CACHE_NO_PRUNE",
        "aps5_shader_cache_no_prune",
        "APS5_PIPELINE_CACHE_NO_SAVE",
        "APS5_PIPELINE_CACHE_NO_LOAD",
    };
    for (const char* name : nonZeroOptOutVariables) {
        Require(HostEnvironment::IsBlockedGuestVariable(name), name);
        Require(!HostEnvironment::IsParentOnlyHostEntry(name, "1", HostEnvironment::LaunchKind::Spawn), name);
        Require(!HostEnvironment::IsParentOnlyHostEntry(name, "1", HostEnvironment::LaunchKind::Replace), name);
        Require(!HostEnvironment::IsParentOnlyHostEntry(name, "true", HostEnvironment::LaunchKind::Spawn), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "0", HostEnvironment::LaunchKind::Spawn), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "0", HostEnvironment::LaunchKind::Replace), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "", HostEnvironment::LaunchKind::Spawn), name);
        Require(HostEnvironment::IsParentOnlyHostEntry(name, "", HostEnvironment::LaunchKind::Replace), name);
    }

    Require(HostEnvironment::IsBlockedGuestVariable("APS5_NET_DISCONNECTED"), "guest APS5_NET_DISCONNECTED blocked");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_NET_DISCONNECTED", "1", HostEnvironment::LaunchKind::Spawn), "host APS5_NET_DISCONNECTED=1 forwarded on Spawn");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_NET_DISCONNECTED", "1", HostEnvironment::LaunchKind::Replace), "host APS5_NET_DISCONNECTED=1 forwarded on Replace");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_NET_DISCONNECTED", "", HostEnvironment::LaunchKind::Spawn), "host APS5_NET_DISCONNECTED presence forwarded on Spawn");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_MIMALLOC_RESTARTED", "1", HostEnvironment::LaunchKind::Spawn), "APS5_MIMALLOC_RESTARTED stripped on Spawn");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_MIMALLOC_RESTARTED", "1", HostEnvironment::LaunchKind::Replace), "APS5_MIMALLOC_RESTARTED stripped on Replace");

    const std::vector<std::string> hostWithProtectiveOptOuts = {
        "PATH=/usr/bin",
        "APS5_REPORT=0",
        "ANYPS5_NO_SHADER_CACHE=1",
        "APS5_SHADER_CACHE_NO_PRUNE=1",
        "APS5_PIPELINE_CACHE_NO_SAVE=1",
        "APS5_PIPELINE_CACHE_NO_LOAD=1",
        "APS5_NET_DISCONNECTED=1",
        "ANYPS5_STORAGE_FOLDER=/tmp/usb-host",
    };
    const std::vector<std::string> guestOptOutOverrides = {
        "APS5_REPORT=1",
        "ANYPS5_NO_SHADER_CACHE=0",
        "APS5_SHADER_CACHE_NO_PRUNE=0",
        "APS5_PIPELINE_CACHE_NO_SAVE=0",
        "APS5_PIPELINE_CACHE_NO_LOAD=0",
        "APS5_NET_DISCONNECTED=0",
        "ANYPS5_STORAGE_FOLDER=/evil/usb",
        "BENIGN_GUEST=ok",
    };
    for (const auto kind : {HostEnvironment::LaunchKind::Spawn, HostEnvironment::LaunchKind::Replace}) {
        const auto mergedOptOuts = HostEnvironment::MergePosixEnvironment(hostWithProtectiveOptOuts, guestOptOutOverrides, true, kind);
        Require(Contains(mergedOptOuts, "APS5_REPORT=0"), "protective opt-out APS5_REPORT=0 forwarded despite guest override");
        Require(Contains(mergedOptOuts, "ANYPS5_NO_SHADER_CACHE=1"), "protective opt-out ANYPS5_NO_SHADER_CACHE=1 forwarded despite guest override");
        Require(Contains(mergedOptOuts, "APS5_SHADER_CACHE_NO_PRUNE=1"), "protective opt-out APS5_SHADER_CACHE_NO_PRUNE=1 forwarded despite guest override");
        Require(Contains(mergedOptOuts, "APS5_PIPELINE_CACHE_NO_SAVE=1"), "protective opt-out APS5_PIPELINE_CACHE_NO_SAVE=1 forwarded despite guest override");
        Require(Contains(mergedOptOuts, "APS5_PIPELINE_CACHE_NO_LOAD=1"), "protective opt-out APS5_PIPELINE_CACHE_NO_LOAD=1 forwarded despite guest override");
        Require(Contains(mergedOptOuts, "APS5_NET_DISCONNECTED=1"), "protective opt-out APS5_NET_DISCONNECTED=1 forwarded despite guest override");
        Require(!HasName(mergedOptOuts, "ANYPS5_STORAGE_FOLDER"), "ANYPS5_STORAGE_FOLDER stripped from host and guest");
        Require(Contains(mergedOptOuts, "BENIGN_GUEST=ok"), "benign guest var kept alongside protective opt-outs");
    }

    const std::vector<std::string> hostWithoutOptOuts = {
        "PATH=/usr/bin",
        "AMBIENT_HOST_SECRET=do-not-leak",
    };
    const std::vector<std::string> guestEnablingOptOuts = {
        "ANYPS5_NO_SHADER_CACHE=1",
        "APS5_SHADER_CACHE_NO_PRUNE=1",
        "APS5_PIPELINE_CACHE_NO_SAVE=1",
        "APS5_PIPELINE_CACHE_NO_LOAD=1",
        "APS5_NET_DISCONNECTED=1",
    };
    const auto mergedGuestBlockedOptOuts = HostEnvironment::MergePosixEnvironment(hostWithoutOptOuts, guestEnablingOptOuts, true, HostEnvironment::LaunchKind::Spawn);
    Require(!HasName(mergedGuestBlockedOptOuts, "ANYPS5_NO_SHADER_CACHE"), "guest cannot inject ANYPS5_NO_SHADER_CACHE");
    Require(!HasName(mergedGuestBlockedOptOuts, "APS5_SHADER_CACHE_NO_PRUNE"), "guest cannot inject APS5_SHADER_CACHE_NO_PRUNE");
    Require(!HasName(mergedGuestBlockedOptOuts, "APS5_PIPELINE_CACHE_NO_SAVE"), "guest cannot inject APS5_PIPELINE_CACHE_NO_SAVE");
    Require(!HasName(mergedGuestBlockedOptOuts, "APS5_PIPELINE_CACHE_NO_LOAD"), "guest cannot inject APS5_PIPELINE_CACHE_NO_LOAD");
    Require(!HasName(mergedGuestBlockedOptOuts, "APS5_NET_DISCONNECTED"), "guest cannot inject APS5_NET_DISCONNECTED");
    Require(!HasName(mergedGuestBlockedOptOuts, "AMBIENT_HOST_SECRET"), "explicit spawn excludes ambient host secret");
    Require(!HasName(mergedGuestBlockedOptOuts, "PATH"), "explicit spawn excludes ambient host PATH");

    const std::vector<std::string> guestWithReportOptOut = {
        "APS5_REPORT=0",
        "BENIGN_GUEST=ok",
    };
    for (const auto kind : {HostEnvironment::LaunchKind::Spawn, HostEnvironment::LaunchKind::Replace}) {
        const auto mergedGuestReportOptOut = HostEnvironment::MergePosixEnvironment(hostWithoutOptOuts, guestWithReportOptOut, true, kind);
        Require(Contains(mergedGuestReportOptOut, "APS5_REPORT=0"), "guest APS5_REPORT=0 opt-out preserved");
        Require(Contains(mergedGuestReportOptOut, "BENIGN_GUEST=ok"), "benign guest var preserved with guest APS5_REPORT=0");
        if (kind == HostEnvironment::LaunchKind::Spawn) {
            Require(!HasName(mergedGuestReportOptOut, "AMBIENT_HOST_SECRET"), "explicit spawn with guest APS5_REPORT=0 excludes ambient host secret");
        }
    }

    const std::vector<std::string> emptyGuestEnv;
    const auto emptyExplicitSpawn = HostEnvironment::MergePosixEnvironment(hostWithProtectiveOptOuts, emptyGuestEnv, true, HostEnvironment::LaunchKind::Spawn);
    Require(Contains(emptyExplicitSpawn, "APS5_REPORT=0"), "empty explicit spawn keeps policy APS5_REPORT=0");
    Require(Contains(emptyExplicitSpawn, "ANYPS5_NO_SHADER_CACHE=1"), "empty explicit spawn keeps policy ANYPS5_NO_SHADER_CACHE=1");
    Require(Contains(emptyExplicitSpawn, "APS5_SHADER_CACHE_NO_PRUNE=1"), "empty explicit spawn keeps policy APS5_SHADER_CACHE_NO_PRUNE=1");
    Require(Contains(emptyExplicitSpawn, "APS5_PIPELINE_CACHE_NO_SAVE=1"), "empty explicit spawn keeps policy APS5_PIPELINE_CACHE_NO_SAVE=1");
    Require(Contains(emptyExplicitSpawn, "APS5_PIPELINE_CACHE_NO_LOAD=1"), "empty explicit spawn keeps policy APS5_PIPELINE_CACHE_NO_LOAD=1");
    Require(Contains(emptyExplicitSpawn, "APS5_NET_DISCONNECTED=1"), "empty explicit spawn keeps policy APS5_NET_DISCONNECTED=1");
    Require(!HasName(emptyExplicitSpawn, "PATH"), "empty explicit spawn excludes ambient host PATH");
    Require(!HasName(emptyExplicitSpawn, "ANYPS5_STORAGE_FOLDER"), "empty explicit spawn excludes parent ANYPS5_STORAGE_FOLDER");
    Require(emptyExplicitSpawn.size() == 6, "empty explicit spawn contains only policy-required entries");

    const auto emptyExplicitSpawnNoPolicy = HostEnvironment::MergePosixEnvironment(hostWithoutOptOuts, emptyGuestEnv, true, HostEnvironment::LaunchKind::Spawn);
    Require(emptyExplicitSpawnNoPolicy.empty(), "empty explicit spawn without host opt-outs yields empty child env");

    char reportOptOut[] = "APS5_REPORT=0";
    char reportOptIn[] = "APS5_REPORT=1";
    char* const hostWithOptOut[] = {h1, h6, reportOptOut, nullptr};
    char* const hostWithOptIn[] = {h1, h6, reportOptIn, nullptr};
    char guestReportOverride[] = "APS5_REPORT=1";
    char* const guestWithReportOverride[] = {guestReportOverride, g10, nullptr};

    const auto mergedOptOut = HostEnvironment::MergePosixEnvironment(hostWithOptOut, guestWithReportOverride, true);
    Require(Contains(mergedOptOut, "APS5_REPORT=0"), "host APS5_REPORT=0 opt-out preserved despite guest override");
    Require(!HasName(mergedOptOut, "APS5_PAD_RECORD"), "host APS5_PAD_RECORD stripped alongside APS5_REPORT=0");
    Require(Contains(mergedOptOut, "BENIGN_GUEST=ok"), "benign guest var kept alongside APS5_REPORT=0");

    const auto hostOnlyOptOut = HostEnvironment::MergePosixEnvironment(hostWithOptOut, guestEnv, false);
    Require(Contains(hostOnlyOptOut, "APS5_REPORT=0"), "mergeGuest=false preserves host APS5_REPORT=0 opt-out");

    const auto mergedOptIn = HostEnvironment::MergePosixEnvironment(hostWithOptIn, guestEnv, true);
    Require(!HasName(mergedOptIn, "APS5_REPORT"), "host APS5_REPORT=1 opt-in stripped");

    const std::vector<std::string> snapshotHost = {
        "PATH=/usr/bin",
        "APS5_REPORT=0",
        "APS5_PAD_RECORD=/tmp/pad.txt",
        "ANYPS5_STORAGE_FOLDER=/tmp/usb",
        "APS5_USB_STORAGE_PASSTHROUGH=1",
        "ANYPS5_OPEN_URLS=always",
        "ANYPS5_SCREENSHOTS=/tmp/shots",
        "APS5_VIDEOOUT_TELEMETRY_DIR=/tmp/tel",
        "APS5_TRACE_DIR=/tmp/trace",
        "ANYPS5_UNKNOWN_ACCESS_VAR=/tmp/secret",
    };
    const auto mergedSnapshot = HostEnvironment::MergePosixEnvironment(snapshotHost, guestWithReportOverride, true);
    Require(Contains(mergedSnapshot, "APS5_REPORT=0"), "snapshot merge preserves APS5_REPORT=0");
    Require(!HasName(mergedSnapshot, "APS5_PAD_RECORD"), "snapshot merge strips APS5_PAD_RECORD");
    Require(!HasName(mergedSnapshot, "ANYPS5_STORAGE_FOLDER"), "snapshot merge strips ANYPS5_STORAGE_FOLDER");
    Require(!HasName(mergedSnapshot, "APS5_USB_STORAGE_PASSTHROUGH"), "snapshot merge strips APS5_USB_STORAGE_PASSTHROUGH");
    Require(!HasName(mergedSnapshot, "ANYPS5_OPEN_URLS"), "snapshot merge strips ANYPS5_OPEN_URLS");
    Require(!HasName(mergedSnapshot, "ANYPS5_SCREENSHOTS"), "snapshot merge strips ANYPS5_SCREENSHOTS");
    Require(!HasName(mergedSnapshot, "APS5_VIDEOOUT_TELEMETRY_DIR"), "snapshot merge strips APS5_VIDEOOUT_TELEMETRY_DIR");
    Require(!HasName(mergedSnapshot, "APS5_TRACE_DIR"), "snapshot merge strips APS5_TRACE_DIR");
    Require(!HasName(mergedSnapshot, "ANYPS5_UNKNOWN_ACCESS_VAR"), "snapshot merge strips unknown ANYPS5_*");
    Require(Contains(mergedSnapshot, "BENIGN_GUEST=ok"), "snapshot merge keeps benign guest var");

    const auto mergedSpawn = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, true, HostEnvironment::LaunchKind::Spawn);
    Require(!HasName(mergedSpawn, "PATH"), "explicit spawn: ambient host PATH excluded and guest PATH blocked");
    Require(!HasName(mergedSpawn, "LD_LIBRARY_PATH"), "explicit spawn: ambient host LD_LIBRARY_PATH excluded and guest LD_LIBRARY_PATH blocked");
    Require(!HasName(mergedSpawn, "AMBIENT_HOST_SECRET"), "explicit spawn: ambient host secret excluded");
    Require(!HasName(mergedSpawn, "ANYPS5_MAIN_EXECUTABLE"), "spawn: unlisted parent ANYPS5_* stripped");
    Require(Contains(mergedSpawn, "APS5_EBOOT=/trusted/eboot"), "spawn: trusted host APS5_EBOOT preserved despite guest override");
    Require(!HasName(mergedSpawn, "ANYPS5_STORAGE_FOLDER"), "spawn: parent ANYPS5_STORAGE_FOLDER stripped");
    Require(!HasName(mergedSpawn, "APS5_DUMP_FRAMES"), "spawn: parent APS5_DUMP_FRAMES stripped");
    Require(!HasName(mergedSpawn, "APS5_DUMP_FRAMES_EVERY"), "spawn: parent APS5_DUMP_FRAMES_EVERY stripped");
    Require(!HasName(mergedSpawn, "APS5_PAD_RECORD"), "spawn: parent APS5_PAD_RECORD stripped");
    Require(!HasName(mergedSpawn, "ANYPS5_LOG_FILE"), "spawn: parent ANYPS5_LOG_FILE stripped");
    Require(!HasName(mergedSpawn, "ANYPS5_LOG_MAX_BYTES"), "spawn: parent ANYPS5_LOG_MAX_BYTES stripped");
    Require(!HasName(mergedSpawn, "ANYPS5_LOG_KEEP"), "spawn: parent ANYPS5_LOG_KEEP stripped");
    Require(!HasName(mergedSpawn, "APS5_FRAME_CAPTURE"), "spawn: parent APS5_FRAME_CAPTURE stripped");
    Require(!HasName(mergedSpawn, "ANYPS5_SHADER_CACHE_DIR"), "spawn: guest ANYPS5_SHADER_CACHE_DIR stripped");
    Require(!HasName(mergedSpawn, "LD_PRELOAD"), "spawn: guest LD_PRELOAD stripped");
    Require(!HasName(mergedSpawn, "SDL_DYNAMIC_API"), "spawn: guest SDL_DYNAMIC_API stripped");
    Require(!HasName(mergedSpawn, "sdl_dynamic_api"), "spawn: guest sdl_dynamic_api stripped");
    Require(!HasName(mergedSpawn, "NO_EQUALS"), "spawn: malformed entry stripped");
    Require(!HasName(mergedSpawn, "BAD_UTF8"), "spawn: invalid UTF-8 entry stripped");
    Require(Contains(mergedSpawn, "BENIGN_HOST=from_guest"), "spawn: benign guest variable passed through");
    Require(Contains(mergedSpawn, "BENIGN_GUEST=ok"), "spawn: benign guest variable passed through");

    const auto mergedReplace = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, true, HostEnvironment::LaunchKind::Replace);
    Require(Contains(mergedReplace, "PATH=/usr/bin"), "replace: trusted PATH preserved");
    Require(Contains(mergedReplace, "APS5_EBOOT=/trusted/eboot"), "replace: trusted APS5_EBOOT preserved");
    Require(Contains(mergedReplace, "ANYPS5_LOG_FILE=/tmp/parent.log"), "replace: trusted ANYPS5_LOG_FILE preserved");
    Require(Contains(mergedReplace, "ANYPS5_LOG_MAX_BYTES=65536"), "replace: trusted ANYPS5_LOG_MAX_BYTES preserved");
    Require(Contains(mergedReplace, "ANYPS5_LOG_KEEP=3"), "replace: trusted ANYPS5_LOG_KEEP preserved");
    Require(!HasName(mergedReplace, "ANYPS5_MAIN_EXECUTABLE"), "replace: unlisted parent ANYPS5_* stripped");
    Require(!HasName(mergedReplace, "ANYPS5_STORAGE_FOLDER"), "replace: parent ANYPS5_STORAGE_FOLDER stripped");
    Require(!HasName(mergedReplace, "APS5_PAD_RECORD"), "replace: parent APS5_PAD_RECORD stripped");
    Require(!HasName(mergedReplace, "APS5_FRAME_CAPTURE"), "replace: parent APS5_FRAME_CAPTURE stripped");
    Require(!HasName(mergedReplace, "APS5_DUMP_FRAMES"), "replace: parent APS5_DUMP_FRAMES stripped");
    Require(!HasName(mergedReplace, "APS5_DUMP_FRAMES_EVERY"), "replace: parent APS5_DUMP_FRAMES_EVERY stripped");
    Require(!HasName(mergedReplace, "LD_PRELOAD"), "replace: guest LD_PRELOAD stripped");
    Require(!HasName(mergedReplace, "SDL_DYNAMIC_API"), "replace: guest SDL_DYNAMIC_API stripped");
    Require(!HasName(mergedReplace, "sdl_dynamic_api"), "replace: guest sdl_dynamic_api stripped");
    Require(Contains(mergedReplace, "BENIGN_GUEST=ok"), "replace: benign guest variable passed through");

    const std::vector<std::string> copiedGuest = {
        "APS5_PAD_RECORD=/evil/pad.txt",
        "SDL_DYNAMIC_API=/evil/libSDL2.so",
        "BENIGN_GUEST=from_vector",
    };
    const auto mergedVector = HostEnvironment::MergePosixEnvironment(hostEnv, copiedGuest, true);
    Require(!HasName(mergedVector, "APS5_PAD_RECORD"), "vector merge strips parent and guest APS5_PAD_RECORD");
    Require(!HasName(mergedVector, "SDL_DYNAMIC_API"), "vector merge strips guest SDL_DYNAMIC_API");
    Require(Contains(mergedVector, "BENIGN_GUEST=from_vector"), "vector merge passes benign guest var");

    const auto hostOnly = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, false);
    Require(Contains(hostOnly, "PATH=/usr/bin"), "mergeGuest=false preserves host PATH");
    Require(Contains(hostOnly, "APS5_EBOOT=/trusted/eboot"), "mergeGuest=false preserves host APS5_EBOOT");
    Require(Contains(hostOnly, "LD_LIBRARY_PATH=/trusted/lib"), "mergeGuest=false preserves host LD_LIBRARY_PATH");
    Require(Contains(hostOnly, "AMBIENT_HOST_SECRET=top-secret-token"), "mergeGuest=false preserves host ambient var");
    Require(Contains(hostOnly, "BENIGN_HOST=from_host"), "mergeGuest=false preserves host");
    Require(!HasName(hostOnly, "BENIGN_GUEST"), "mergeGuest=false ignores guest");
    Require(!HasName(hostOnly, "APS5_PAD_RECORD"), "mergeGuest=false strips parent APS5_PAD_RECORD");
    Require(!HasName(hostOnly, "ANYPS5_LOG_FILE"), "mergeGuest=false strips parent ANYPS5_LOG_FILE");
    Require(!HasName(hostOnly, "ANYPS5_STORAGE_FOLDER"), "mergeGuest=false strips parent ANYPS5_STORAGE_FOLDER");
    Require(!HasName(hostOnly, "APS5_DUMP_FRAMES"), "mergeGuest=false strips parent APS5_DUMP_FRAMES");

    std::puts("host_environment tests passed");
    return 0;
}
