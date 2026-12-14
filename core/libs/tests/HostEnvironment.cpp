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
        "VK_LAYER_PATH",
        "VK_ADD_LAYER_PATH",
        "VK_INSTANCE_LAYERS",
        "VK_ICD_FILENAMES",
        "VK_DRIVER_FILES",
    };
    for (const char* name : blocked) {
        Require(HostEnvironment::IsBlockedGuestVariable(name), name);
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
    char* const hostEnv[] = {h1, h2, h3, h4, h5, nullptr};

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
    char* const guestEnv[] = {g1, g2, g3, g4, g5, g6, g7, g8, g9, g10, nullptr};

    const auto merged = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, true);
    Require(Contains(merged, "PATH=/usr/bin"), "trusted PATH preserved");
    Require(Contains(merged, "ANYPS5_MAIN_EXECUTABLE=/trusted/eboot"), "trusted ANYPS5_MAIN_EXECUTABLE preserved");
    Require(Contains(merged, "APS5_EBOOT=/trusted/eboot"), "trusted APS5_EBOOT preserved");
    Require(Contains(merged, "LD_LIBRARY_PATH=/trusted/lib"), "trusted LD_LIBRARY_PATH preserved");
    Require(!HasName(merged, "ANYPS5_SHADER_CACHE_DIR"), "guest ANYPS5_SHADER_CACHE_DIR stripped");
    Require(!HasName(merged, "LD_PRELOAD"), "guest LD_PRELOAD stripped");
    Require(!HasName(merged, "NO_EQUALS"), "malformed entry stripped");
    Require(!HasName(merged, "BAD_UTF8"), "invalid UTF-8 entry stripped");
    Require(Contains(merged, "BENIGN_HOST=from_guest"), "benign host variable overridden");
    Require(Contains(merged, "BENIGN_GUEST=ok"), "benign guest variable passed through");

    const auto hostOnly = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, false);
    Require(Contains(hostOnly, "BENIGN_HOST=from_host"), "mergeGuest=false preserves host");
    Require(!HasName(hostOnly, "BENIGN_GUEST"), "mergeGuest=false ignores guest");

    std::puts("host_environment tests passed");
    return 0;
}
