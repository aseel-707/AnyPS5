#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/HostEnvironment.hpp"
#include "prx/libc/include/HostExecutable.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel_sys/include/AdditionalExports.hpp"
#include "prx/libkernel_web/include/Api.hpp"
#include "prx/libSceLibcInternal/include/Api.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

constexpr const char* SpawnChildFlag = "--verify-sanitized-spawn-env";
constexpr const char* EmptySpawnChildFlag = "--verify-empty-spawn-env";
constexpr const char* InheritingSpawnChildFlag = "--verify-inheriting-spawn-env";
constexpr const char* GuestReportOptOutChildFlag = "--verify-guest-report-optout";
constexpr const char* ExecChildFlag = "--verify-sanitized-exec-env";
constexpr const char* ReportOptOutChildFlag = "--verify-report-optout";
constexpr const char* ChildBinaryName = "env-sanitize-child.bin";
constexpr const char* AmbientHostSecretName = "AMBIENT_HOST_SECRET";
constexpr const char* AmbientHostSecretValue = "parent-ambient-secret-value";

struct BlockedProbe {
    const char* name;
    const char* marker;
};

constexpr std::array<BlockedProbe, 36> Probes = {{
    {"ANYPS5_MAIN_EXECUTABLE", "/nonexistent/inert-main-marker"},
    {"ANYPS5_SHADER_CACHE_DIR", "/nonexistent/inert-cache-marker"},
    {"ANYPS5_NO_SHADER_CACHE", "0"},
    {"ANYPS5_STORAGE_FOLDER", "/nonexistent/inert-storage-marker"},
    {"ANYPS5_LOG_FILE", "/nonexistent/inert-log-marker"},
    {"APS5_EBOOT", "/nonexistent/inert-eboot-marker"},
    {"APS5_DUMP_FRAMES", "99"},
    {"APS5_DUMP_FRAMES_EVERY", "7"},
    {"APS5_NET_DISCONNECTED", "0"},
    {"APS5_PIPELINE_CACHE_NO_LOAD", "0"},
    {"APS5_PIPELINE_CACHE_NO_SAVE", "0"},
    {"APS5_REPORT", "1"},
    {"APS5_SHADER_CACHE_NO_PRUNE", "0"},
    {"LD_LIBRARY_PATH", "/nonexistent/inert-ldpath-marker"},
    {"LD_PRELOAD", "/nonexistent/inert-preload-marker"},
    {"DYLD_INSERT_LIBRARIES", "/nonexistent/inert-dyld-marker"},
    {"PATH", "/nonexistent/inert-path-marker"},
    {"OPENSSL_CONF", "/nonexistent/inert-openssl-marker"},
    {"NODE_OPTIONS", "--require=/nonexistent/inert-node-marker"},
    {"SDL_DYNAMIC_API", "/nonexistent/inert-sdl-dynapi-marker"},
    {"VK_DRIVER_FILES", "/nonexistent/inert-vk-driver-marker.json"},
    {"VK_ADD_DRIVER_FILES", "/nonexistent/inert-vk-add-driver-marker.json"},
    {"VK_ICD_FILENAMES", "/nonexistent/inert-vk-icd-marker.json"},
    {"VK_LAYER_PATH", "/nonexistent/inert-vk-layer-path-marker"},
    {"VK_ADD_LAYER_PATH", "/nonexistent/inert-vk-add-layer-path-marker"},
    {"VK_IMPLICIT_LAYER_PATH", "/nonexistent/inert-vk-implicit-layer-marker"},
    {"VK_INSTANCE_LAYERS", "VK_LAYER_INERT_MARKER"},
    {"VK_LOADER_SETTINGS_PATH", "/nonexistent/inert-vk-loader-settings.json"},
    {"MESA_LOADER_DRIVER_OVERRIDE", "inert-mesa-marker"},
    {"LIBGL_DRIVERS_PATH", "/nonexistent/inert-libgl-marker"},
    {"__EGL_VENDOR_LIBRARY_FILENAMES", "/nonexistent/inert-egl-vendor.json"},
    {"__GL_SHADER_DISK_CACHE_PATH", "/nonexistent/inert-nv-cache-marker"},
    {"CUDA_INJECTION64_PATH", "/nonexistent/inert-cuda-marker.so"},
    {"AMD_VULKAN_ICD", "inert-amd-icd-marker"},
    {"DXVK_CONFIG_FILE", "/nonexistent/inert-dxvk-config.conf"},
    {"XDG_DATA_HOME", "/nonexistent/inert-xdg-data-marker"},
}};

struct ForwardedOptOutProbe {
    const char* name;
    const char* value;
};

constexpr std::array<ForwardedOptOutProbe, 6> ForwardedOptOutProbes = {{
    {"APS5_REPORT", "0"},
    {"ANYPS5_NO_SHADER_CACHE", "1"},
    {"APS5_SHADER_CACHE_NO_PRUNE", "1"},
    {"APS5_PIPELINE_CACHE_NO_SAVE", "1"},
    {"APS5_PIPELINE_CACHE_NO_LOAD", "1"},
    {"APS5_NET_DISCONNECTED", "1"},
}};

struct ParentOnlyProbe {
    const char* name;
    const char* value;
};

constexpr std::array<ParentOnlyProbe, 12> ParentOnlyProbes = {{
    {"APS5_PAD_RECORD", "/nonexistent/parent-pad-record.txt"},
    {"APS5_PAD_REPLAY", "/nonexistent/parent-pad-replay.txt"},
    {"APS5_DUMP_FRAMES", "4"},
    {"APS5_DUMP_FRAMES_EVERY", "2"},
    {"APS5_FRAME_CAPTURE", "/nonexistent/parent-frames"},
    {"APS5_USB_STORAGE_PASSTHROUGH", "1"},
    {"APS5_VIDEOOUT_TELEMETRY_DIR", "/nonexistent/parent-telemetry"},
    {"APS5_TRACE_DIR", "/nonexistent/parent-trace"},
    {"APS5_TRACE_CALLS_FILE", "/nonexistent/parent-trace-calls.txt"},
    {"ANYPS5_SCREENSHOTS", "/nonexistent/parent-screenshots"},
    {"ANYPS5_OPEN_URLS", "always"},
    {"ANYPS5_UNKNOWN_ACCESS_SETTING", "/nonexistent/parent-unknown"},
}};

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "guest_process_environment_sanitization: %s\n", message);
        std::_Exit(99);
    }
}

int VerifyCommonChild() {
    for (const auto& probe : Probes) {
        const char* value = std::getenv(probe.name);
        if (value != nullptr && std::strcmp(value, probe.marker) == 0) {
            std::fprintf(stderr, "leaked blocked guest env var: %s=%s\n", probe.name, value);
            return 10;
        }
    }
    if (std::getenv("NO_EQUALS") != nullptr) {
        std::fprintf(stderr, "leaked malformed env entry NO_EQUALS\n");
        return 11;
    }
    if (std::getenv("INVALID_UTF8") != nullptr) {
        std::fprintf(stderr, "leaked invalid UTF-8 env entry\n");
        return 12;
    }
    const char* benign = std::getenv("GUEST_BENIGN_VAR");
    if (benign == nullptr || std::strcmp(benign, "benign-guest-value") != 0) {
        std::fprintf(stderr, "missing benign guest env var GUEST_BENIGN_VAR\n");
        return 13;
    }
    for (const auto& probe : ParentOnlyProbes) {
        if (std::getenv(probe.name) != nullptr) {
            std::fprintf(stderr, "parent-only %s leaked into child\n", probe.name);
            return 15;
        }
    }
    if (std::getenv("ANYPS5_STORAGE_FOLDER") != nullptr) {
        std::fprintf(stderr, "parent-only ANYPS5_STORAGE_FOLDER leaked into child\n");
        return 24;
    }
    for (const auto& probe : ForwardedOptOutProbes) {
        const char* value = std::getenv(probe.name);
        if (value == nullptr || std::strcmp(value, probe.value) != 0) {
            std::fprintf(stderr, "host protective opt-out %s=%s was lost in child\n", probe.name, probe.value);
            return 17;
        }
    }
    return 0;
}

int VerifySpawnChild() {
    if (const int common = VerifyCommonChild(); common != 0) return common;
    if (std::getenv(AmbientHostSecretName) != nullptr) {
        std::fprintf(stderr, "explicit spawn leaked ambient host secret\n");
        return 29;
    }
    if (std::getenv("PATH") != nullptr) {
        std::fprintf(stderr, "explicit spawn leaked PATH\n");
        return 30;
    }
    if (std::getenv("ANYPS5_LOG_FILE") != nullptr) {
        std::fprintf(stderr, "spawn child inherited parent ANYPS5_LOG_FILE\n");
        return 16;
    }
    const char* eboot = std::getenv("APS5_EBOOT");
    if (eboot == nullptr || eboot[0] == '\0') {
        std::fprintf(stderr, "spawn child lost trusted host APS5_EBOOT\n");
        return 25;
    }
    if (getenv_nid_postfix("APS5_EBOOT") != nullptr) {
        std::fprintf(stderr, "spawn child exposed APS5_EBOOT in guest environment\n");
        return 46;
    }
    return 0;
}

int VerifyEmptySpawnChild() {
    if (std::getenv(AmbientHostSecretName) != nullptr) {
        std::fprintf(stderr, "empty explicit spawn leaked ambient host secret\n");
        return 31;
    }
    if (std::getenv("PATH") != nullptr) {
        std::fprintf(stderr, "empty explicit spawn leaked host PATH\n");
        return 32;
    }
    if (std::getenv("GUEST_BENIGN_VAR") != nullptr) {
        std::fprintf(stderr, "empty explicit spawn unexpectedly had GUEST_BENIGN_VAR\n");
        return 33;
    }
    for (const auto& probe : ParentOnlyProbes) {
        if (std::getenv(probe.name) != nullptr) {
            std::fprintf(stderr, "empty explicit spawn leaked parent-only %s\n", probe.name);
            return 34;
        }
    }
    if (std::getenv("ANYPS5_LOG_FILE") != nullptr || std::getenv("ANYPS5_STORAGE_FOLDER") != nullptr) {
        std::fprintf(stderr, "empty explicit spawn leaked parent handoff or storage var\n");
        return 35;
    }
    const char* eboot = std::getenv("APS5_EBOOT");
    if (eboot == nullptr || eboot[0] == '\0') {
        std::fprintf(stderr, "empty explicit spawn lost trusted host APS5_EBOOT\n");
        return 47;
    }
    if (getenv_nid_postfix("APS5_EBOOT") != nullptr) {
        std::fprintf(stderr, "empty explicit spawn exposed APS5_EBOOT in guest environment\n");
        return 48;
    }
    for (const auto& probe : ForwardedOptOutProbes) {
        const char* value = std::getenv(probe.name);
        if (value == nullptr || std::strcmp(value, probe.value) != 0) {
            std::fprintf(stderr, "empty explicit spawn lost host protective opt-out %s=%s\n", probe.name, probe.value);
            return 36;
        }
    }
    return 0;
}

int VerifyInheritingSpawnChild() {
    if (std::getenv("PATH") == nullptr) {
        std::fprintf(stderr, "inheriting spawn lost host PATH\n");
        return 37;
    }
    const char* ambient = std::getenv(AmbientHostSecretName);
    if (ambient == nullptr || std::strcmp(ambient, AmbientHostSecretValue) != 0) {
        std::fprintf(stderr, "inheriting spawn lost ambient host var\n");
        return 38;
    }
    for (const auto& probe : ParentOnlyProbes) {
        if (std::getenv(probe.name) != nullptr) {
            std::fprintf(stderr, "inheriting spawn leaked parent-only %s\n", probe.name);
            return 39;
        }
    }
    if (std::getenv("ANYPS5_LOG_FILE") != nullptr || std::getenv("ANYPS5_STORAGE_FOLDER") != nullptr) {
        std::fprintf(stderr, "inheriting spawn leaked spawn-stripped parent var\n");
        return 40;
    }
    const char* eboot = std::getenv("APS5_EBOOT");
    if (eboot == nullptr || eboot[0] == '\0') {
        std::fprintf(stderr, "inheriting spawn lost trusted host APS5_EBOOT\n");
        return 49;
    }
    if (getenv_nid_postfix("APS5_EBOOT") != nullptr) {
        std::fprintf(stderr, "inheriting spawn exposed APS5_EBOOT in guest environment\n");
        return 50;
    }
    for (const auto& probe : ForwardedOptOutProbes) {
        const char* value = std::getenv(probe.name);
        if (value == nullptr || std::strcmp(value, probe.value) != 0) {
            std::fprintf(stderr, "inheriting spawn lost host protective opt-out %s=%s\n", probe.name, probe.value);
            return 41;
        }
    }
    return 0;
}

int VerifyGuestReportOptOutChild() {
    const char* report = std::getenv("APS5_REPORT");
    if (report == nullptr || std::strcmp(report, "0") != 0) {
        std::fprintf(stderr, "explicit spawn stripped guest APS5_REPORT=0 opt-out\n");
        return 42;
    }
    const char* benign = std::getenv("GUEST_BENIGN_VAR");
    if (benign == nullptr || std::strcmp(benign, "guest-report-optout") != 0) {
        std::fprintf(stderr, "explicit spawn lost benign var alongside guest APS5_REPORT=0\n");
        return 43;
    }
    if (std::getenv(AmbientHostSecretName) != nullptr) {
        std::fprintf(stderr, "explicit spawn with guest APS5_REPORT=0 leaked ambient host secret\n");
        return 44;
    }
    const char* noPrune = std::getenv("APS5_SHADER_CACHE_NO_PRUNE");
    if (noPrune == nullptr || std::strcmp(noPrune, "1") != 0) {
        std::fprintf(stderr, "explicit spawn lost host APS5_SHADER_CACHE_NO_PRUNE=1\n");
        return 45;
    }
    return 0;
}

int VerifyExecChild() {
    if (const int common = VerifyCommonChild(); common != 0) return common;
    if (std::getenv("PATH") == nullptr) {
        std::fprintf(stderr, "replacement exec lost host PATH\n");
        return 14;
    }
    const char* logFile = std::getenv("ANYPS5_LOG_FILE");
    if (logFile == nullptr || logFile[0] == '\0') {
        std::fprintf(stderr, "replacement exec lost host ANYPS5_LOG_FILE\n");
        return 26;
    }
    const char* eboot = std::getenv("APS5_EBOOT");
    if (eboot == nullptr || eboot[0] == '\0') {
        std::fprintf(stderr, "replacement exec lost host APS5_EBOOT\n");
        return 27;
    }
    return 0;
}

int VerifyReportOptOutChild() {
    for (const auto& probe : ForwardedOptOutProbes) {
        const char* value = std::getenv(probe.name);
        if (value == nullptr || std::strcmp(value, probe.value) != 0) {
            std::fprintf(stderr, "replacement exec lost host protective opt-out %s=%s\n", probe.name, probe.value);
            return 18;
        }
    }
    if (std::getenv("PATH") == nullptr) {
        std::fprintf(stderr, "replacement exec lost host PATH\n");
        return 19;
    }
    if (std::getenv("APS5_PAD_RECORD") != nullptr) {
        std::fprintf(stderr, "replacement exec leaked APS5_PAD_RECORD\n");
        return 20;
    }
    if (std::getenv("APS5_DUMP_FRAMES") != nullptr) {
        std::fprintf(stderr, "replacement exec leaked APS5_DUMP_FRAMES\n");
        return 28;
    }
    const char* logFile = std::getenv("ANYPS5_LOG_FILE");
    if (logFile == nullptr || logFile[0] == '\0') {
        std::fprintf(stderr, "replacement exec lost host ANYPS5_LOG_FILE\n");
        return 21;
    }
    return 0;
}

struct GuestEnvBuffer {
    std::vector<std::string> storage;
    std::vector<char*> pointers;
};

GuestEnvBuffer BuildMaliciousGuestEnv() {
    GuestEnvBuffer buffer;
    for (const auto& probe : Probes) {
        buffer.storage.push_back(std::string(probe.name) + "=" + probe.marker);
    }
    buffer.storage.emplace_back("NO_EQUALS");
    buffer.storage.emplace_back("INVALID_UTF8=\xff\xfe");
    buffer.storage.emplace_back("GUEST_BENIGN_VAR=benign-guest-value");
    buffer.pointers.reserve(buffer.storage.size() + 1);
    for (auto& entry : buffer.storage) buffer.pointers.push_back(entry.data());
    buffer.pointers.push_back(nullptr);
    return buffer;
}

void PrepareFixtures(const std::filesystem::path& own) {
    const auto app0 = std::filesystem::current_path() / "app0";
    std::error_code error;
    std::filesystem::create_directories(app0, error);
    Require(!error, "create app0 directory");
    constexpr char elfHeader[] = {'\x7f', 'E', 'L', 'F', 2, 1, 1, 0};
    for (const char* name : {"eboot.bin", ChildBinaryName}) {
        const auto filePath = app0 / name;
        std::ofstream file(filePath, std::ios::binary);
        file.write(elfHeader, sizeof(elfHeader));
        file.close();
        Require(file.good(), "write guest fixture binary");
#ifndef _WIN32
        std::filesystem::permissions(filePath,
            std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec,
            std::filesystem::perm_options::replace, error);
        Require(!error, "chmod guest fixture binary");
#endif
    }
    const auto convertedChild = own.parent_path() / std::filesystem::path(reinterpret_cast<const char8_t*>((std::string(ChildBinaryName) + own.extension().string()).c_str()));
    std::filesystem::copy_file(own, convertedChild, std::filesystem::copy_options::overwrite_existing, error);
    Require(!error, "copy converted child binary");
}

void CleanupFixtures(const std::filesystem::path& own, const std::filesystem::path& parentLogFile) {
    std::error_code error;
    const auto convertedChild = own.parent_path() / std::filesystem::path(reinterpret_cast<const char8_t*>((std::string(ChildBinaryName) + own.extension().string()).c_str()));
    std::filesystem::remove(convertedChild, error);
    std::filesystem::remove(parentLogFile, error);
    std::filesystem::remove_all(std::filesystem::current_path() / "app0", error);
}

#if defined(__linux__)
template <typename Invoker>
void RunExecCase(const char* label, Invoker invoke) {
    const pid_t child = ::fork();
    Require(child >= 0, "fork for exec case");
    if (child == 0) {
        invoke();
        std::fprintf(stderr, "exec wrapper returned unexpectedly: %s\n", label);
        ::_exit(97);
    }
    int status = 0;
    Require(::waitpid(child, &status, 0) == child, "waitpid for exec case");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "exec case failed (%s): status=%d\n", label, status);
        std::_Exit(98);
    }
}
#endif

}

int main(int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], SpawnChildFlag) == 0) {
            return VerifySpawnChild();
        }
        if (std::strcmp(argv[index], EmptySpawnChildFlag) == 0) {
            return VerifyEmptySpawnChild();
        }
        if (std::strcmp(argv[index], InheritingSpawnChildFlag) == 0) {
            return VerifyInheritingSpawnChild();
        }
        if (std::strcmp(argv[index], GuestReportOptOutChildFlag) == 0) {
            return VerifyGuestReportOptOutChild();
        }
        if (std::strcmp(argv[index], ExecChildFlag) == 0) {
            return VerifyExecChild();
        }
        if (std::strcmp(argv[index], ReportOptOutChildFlag) == 0) {
            return VerifyReportOptOutChild();
        }
    }

    const auto own = HostExecutable::Own("guest_process_environment_sanitization");
    PrepareFixtures(own);
    auto guestEnv = BuildMaliciousGuestEnv();
    const auto parentLogFile = std::filesystem::current_path() / "parent-exec.log";

#ifdef _WIN32
    for (const auto& probe : ParentOnlyProbes) {
        Require(_putenv_s(probe.name, probe.value) == 0, probe.name);
    }
    Require(_putenv_s("ANYPS5_STORAGE_FOLDER", std::filesystem::current_path().string().c_str()) == 0, "set parent ANYPS5_STORAGE_FOLDER");
    Require(_putenv_s("APS5_EBOOT", own.string().c_str()) == 0, "set parent APS5_EBOOT");
    Require(_putenv_s("ANYPS5_LOG_FILE", parentLogFile.string().c_str()) == 0, "set parent ANYPS5_LOG_FILE");
    for (const auto& probe : ForwardedOptOutProbes) {
        Require(_putenv_s(probe.name, probe.value) == 0, probe.name);
    }
    Require(_putenv_s(AmbientHostSecretName, AmbientHostSecretValue) == 0, "set parent AMBIENT_HOST_SECRET");
#else
    for (const auto& probe : ParentOnlyProbes) {
        Require(::setenv(probe.name, probe.value, 1) == 0, probe.name);
    }
    Require(::setenv("ANYPS5_STORAGE_FOLDER", std::filesystem::current_path().c_str(), 1) == 0, "set parent ANYPS5_STORAGE_FOLDER");
    Require(::setenv("APS5_EBOOT", own.c_str(), 1) == 0, "set parent APS5_EBOOT");
    Require(::setenv("ANYPS5_LOG_FILE", parentLogFile.c_str(), 1) == 0, "set parent ANYPS5_LOG_FILE");
    for (const auto& probe : ForwardedOptOutProbes) {
        Require(::setenv(probe.name, probe.value, 1) == 0, probe.name);
    }
    Require(::setenv(AmbientHostSecretName, AmbientHostSecretValue, 1) == 0, "set parent AMBIENT_HOST_SECRET");
    {
        std::string readBack;
        Require(ReadHostEnvironment_nid_no_patch("APS5_EBOOT", readBack) && readBack == own.string(),
            "ReadHostEnvironment_nid_no_patch reads existing variable");
        Require(SetHostEnvironmentIfAbsent_nid_no_patch("APS5_EBOOT", "/nonexistent/override"),
            "SetHostEnvironmentIfAbsent_nid_no_patch succeeds when present");
        Require(ReadHostEnvironment_nid_no_patch("APS5_EBOOT", readBack) && readBack == own.string(),
            "SetHostEnvironmentIfAbsent_nid_no_patch preserves existing value");
        Require(SetHostEnvironmentIfAbsent_nid_no_patch("GUEST_SYNC_ENV_PROBE", "initial"),
            "SetHostEnvironmentIfAbsent_nid_no_patch inserts absent variable");
        Require(ReadHostEnvironment_nid_no_patch("GUEST_SYNC_ENV_PROBE", readBack) && readBack == "initial",
            "ReadHostEnvironment_nid_no_patch reads inserted variable");
        Require(::unsetenv("GUEST_SYNC_ENV_PROBE") == 0, "unset GUEST_SYNC_ENV_PROBE");
    }
#endif

    char ebootProgram[] = "/app0/eboot.bin";
    char childProgram[] = "/app0/env-sanitize-child.bin";
    char childName[] = "env-sanitize-child.bin";
    char spawnFlagArg[] = "--verify-sanitized-spawn-env";
    char emptySpawnFlagArg[] = "--verify-empty-spawn-env";
    char inheritingSpawnFlagArg[] = "--verify-inheriting-spawn-env";
    char guestReportOptOutFlagArg[] = "--verify-guest-report-optout";
    char execFlagArg[] = "--verify-sanitized-exec-env";
    char reportOptOutArg[] = "--verify-report-optout";
    char* spawnEbootArgv[] = {ebootProgram, spawnFlagArg, nullptr};
    char* emptySpawnEbootArgv[] = {ebootProgram, emptySpawnFlagArg, nullptr};
    char* inheritingSpawnEbootArgv[] = {ebootProgram, inheritingSpawnFlagArg, nullptr};
    char* guestReportOptOutArgv[] = {ebootProgram, guestReportOptOutFlagArg, nullptr};
    char* spawnChildArgv[] = {childProgram, spawnFlagArg, nullptr};
    char* execEbootArgv[] = {ebootProgram, execFlagArg, nullptr};
    char* execChildArgv[] = {childProgram, execFlagArg, nullptr};
    char* reportOptOutArgv[] = {ebootProgram, reportOptOutArg, nullptr};

    std::int32_t spawnedPid = 0;
    char* invalidEntryEnv[] = {reinterpret_cast<char*>(static_cast<std::uintptr_t>(0x10)), nullptr};
    Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, spawnEbootArgv, invalidEntryEnv) == 14,
        "posix_spawn returns EFAULT on invalid envp entry pointer");
    auto* invalidTableEnv = reinterpret_cast<char* const*>(static_cast<std::uintptr_t>(0x10));
    Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, spawnEbootArgv, invalidTableEnv) == 14,
        "posix_spawn returns EFAULT on invalid envp array pointer");

    spawnedPid = 0;
    Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, spawnEbootArgv, guestEnv.pointers.data()) == 0,
        "posix_spawn on /app0/eboot.bin");
    int status = -1;
    Require(waitpid_nid_postfix(spawnedPid, &status, 0) == spawnedPid, "waitpid after posix_spawn");
    Require((status & 0x7f) == 0 && ((status >> 8) & 0xff) == 0, "posix_spawn child verified sanitized env");

    char* emptyExplicitEnv[] = {nullptr};
    spawnedPid = 0;
    Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, emptySpawnEbootArgv, emptyExplicitEnv) == 0,
        "posix_spawn with empty explicit envp");
    status = -1;
    Require(waitpid_nid_postfix(spawnedPid, &status, 0) == spawnedPid, "waitpid after empty explicit posix_spawn");
    Require((status & 0x7f) == 0 && ((status >> 8) & 0xff) == 0, "empty explicit posix_spawn child excluded ambient host env");

    spawnedPid = 0;
    Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, inheritingSpawnEbootArgv, nullptr) == 0,
        "inheriting posix_spawn with null envp");
    status = -1;
    Require(waitpid_nid_postfix(spawnedPid, &status, 0) == spawnedPid, "waitpid after inheriting posix_spawn");
    Require((status & 0x7f) == 0 && ((status >> 8) & 0xff) == 0, "inheriting posix_spawn child preserved host opt-outs including APS5_SHADER_CACHE_NO_PRUNE");

    {
#ifdef _WIN32
        Require(_putenv_s("APS5_REPORT", "") == 0, "unset parent APS5_REPORT");
#else
        Require(::unsetenv("APS5_REPORT") == 0, "unset parent APS5_REPORT");
#endif
        char guestReportOptOutEntry[] = "APS5_REPORT=0";
        char guestBenignOptOutEntry[] = "GUEST_BENIGN_VAR=guest-report-optout";
        char* guestReportOptOutEnv[] = {guestReportOptOutEntry, guestBenignOptOutEntry, nullptr};
        spawnedPid = 0;
        Require(posix_spawn_nid_postfix(&spawnedPid, ebootProgram, nullptr, nullptr, guestReportOptOutArgv, guestReportOptOutEnv) == 0,
            "posix_spawn with guest APS5_REPORT=0 opt-out");
        status = -1;
        Require(waitpid_nid_postfix(spawnedPid, &status, 0) == spawnedPid, "waitpid after guest report opt-out posix_spawn");
        Require((status & 0x7f) == 0 && ((status >> 8) & 0xff) == 0, "explicit posix_spawn child preserved guest APS5_REPORT=0 opt-out");
#ifdef _WIN32
        Require(_putenv_s("APS5_REPORT", "0") == 0, "restore parent APS5_REPORT=0");
#else
        Require(::setenv("APS5_REPORT", "0", 1) == 0, "restore parent APS5_REPORT=0");
#endif
    }

    Require(setenv_nid_postfix("PATH", "/app0", 1) == 0, "set guest PATH for posix_spawnp");
    Require(posix_spawnp_nid_postfix(&spawnedPid, childName, nullptr, nullptr, spawnChildArgv, invalidEntryEnv) == 14,
        "posix_spawnp returns EFAULT on invalid envp entry pointer");
    spawnedPid = 0;
    Require(posix_spawnp_nid_postfix(&spawnedPid, childName, nullptr, nullptr, spawnChildArgv, guestEnv.pointers.data()) == 0,
        "posix_spawnp on env-sanitize-child.bin");
    status = -1;
    Require(waitpid_nid_postfix(spawnedPid, &status, 0) == spawnedPid, "waitpid after posix_spawnp");
    Require((status & 0x7f) == 0 && ((status >> 8) & 0xff) == 0, "posix_spawnp child verified sanitized env");

    {
        std::atomic<bool> stopMutating{false};
        std::thread timezoneMutator([&] {
            bool toggle = false;
            std::size_t counter = 0;
            while (!stopMutating.load(std::memory_order_relaxed)) {
                setenv_nid_postfix("TZ", toggle ? "UTC0" : "EST5EDT", 1);
                tzset_nid_postfix();
#ifndef _WIN32
                const std::string key = "GUEST_SYNC_CONCURRENT_" + std::to_string(counter & 31u);
                SetHostEnvironmentIfAbsent_nid_no_patch(key.c_str(), "value");
#endif
                ++counter;
                toggle = !toggle;
            }
        });
        for (int iteration = 0; iteration < 8; ++iteration) {
            std::int32_t concurrentPid = 0;
            Require(posix_spawn_nid_postfix(&concurrentPid, ebootProgram, nullptr, nullptr, spawnEbootArgv, guestEnv.pointers.data()) == 0,
                "concurrent posix_spawn under TZ mutation");
            int concurrentStatus = -1;
            Require(waitpid_nid_postfix(concurrentPid, &concurrentStatus, 0) == concurrentPid,
                "waitpid after concurrent posix_spawn");
            Require((concurrentStatus & 0x7f) == 0 && ((concurrentStatus >> 8) & 0xff) == 0,
                "concurrent posix_spawn child verified sanitized env");
        }
        stopMutating.store(true, std::memory_order_relaxed);
        timezoneMutator.join();
        unsetenv_nid_postfix("TZ");
        tzset_nid_postfix();
    }

#if defined(__linux__)
    RunExecCase("execv_nid_postfix_report_optout", [&] {
        execv_nid_postfix(ebootProgram, reportOptOutArgv);
    });
    RunExecCase("execve_nid_postfix", [&] {
        execve_nid_postfix(ebootProgram, execEbootArgv, guestEnv.pointers.data());
    });
    RunExecCase("execle_nid_postfix", [&] {
        execle_nid_postfix(ebootProgram, ebootProgram, execFlagArg, static_cast<char*>(nullptr), guestEnv.pointers.data());
    });
    RunExecCase("_execve_nid_postfix", [&] {
        _execve_nid_postfix(childProgram, execChildArgv, guestEnv.pointers.data());
    });
    RunExecCase("_execvpe_nid_postfix", [&] {
        _execvpe_nid_postfix(childName, execChildArgv, guestEnv.pointers.data());
    });
    RunExecCase("_execve_nid_disambig1_nid_postfix", [&] {
        _execve_nid_disambig1_nid_postfix(childProgram, execChildArgv, guestEnv.pointers.data());
    });
    RunExecCase("_execvpe_nid_disambig1_nid_postfix", [&] {
        _execvpe_nid_disambig1_nid_postfix(childName, execChildArgv, guestEnv.pointers.data());
    });
#endif

    CleanupFixtures(own, parentLogFile);
    std::puts("guest_process_environment_sanitization passed");
    return 0;
}
