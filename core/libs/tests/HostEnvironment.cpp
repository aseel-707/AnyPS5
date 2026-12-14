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
    char h6[] = "APS5_PAD_RECORD=/tmp/parent-pad.txt";
    char h7[] = "ANYPS5_LOG_FILE=/tmp/parent.log";
    char h8[] = "ANYPS5_LOG_MAX_BYTES=65536";
    char h9[] = "ANYPS5_LOG_KEEP=3";
    char h10[] = "APS5_FRAME_CAPTURE=/tmp/frames";
    char* const hostEnv[] = {h1, h2, h3, h4, h5, h6, h7, h8, h9, h10, nullptr};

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

    Require(HostEnvironment::IsParentOnlyHostVariable("APS5_PAD_RECORD"), "APS5_PAD_RECORD parent-only");
    Require(HostEnvironment::IsParentOnlyHostVariable("aps5_pad_record"), "aps5_pad_record case-insensitive");
    Require(HostEnvironment::IsParentOnlyHostVariable("ANYPS5_LOG_FILE"), "ANYPS5_LOG_FILE parent-only");
    Require(HostEnvironment::IsParentOnlyHostVariable("ANYPS5_LOG_MAX_BYTES"), "ANYPS5_LOG_MAX_BYTES parent-only");
    Require(HostEnvironment::IsParentOnlyHostVariable("ANYPS5_LOG_KEEP"), "ANYPS5_LOG_KEEP parent-only");
    Require(HostEnvironment::IsParentOnlyHostVariable("APS5_FRAME_CAPTURE"), "APS5_FRAME_CAPTURE parent-only");
    Require(!HostEnvironment::IsParentOnlyHostVariable("APS5_EBOOT"), "APS5_EBOOT stays inheritable");
    Require(!HostEnvironment::IsParentOnlyHostVariable("PATH"), "PATH stays inheritable");
    Require(!HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "0"), "APS5_REPORT=0 opt-out stays inheritable");
    Require(!HostEnvironment::IsParentOnlyHostEntry("aps5_report", "0"), "aps5_report=0 case-insensitive opt-out stays inheritable");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", "1"), "APS5_REPORT=1 opt-in is parent-only");
    Require(HostEnvironment::IsParentOnlyHostEntry("APS5_REPORT", ""), "empty APS5_REPORT is parent-only");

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

    const std::vector<std::string> snapshotHost = {"PATH=/usr/bin", "APS5_REPORT=0", "APS5_PAD_RECORD=/tmp/pad.txt"};
    const auto mergedSnapshot = HostEnvironment::MergePosixEnvironment(snapshotHost, guestWithReportOverride, true);
    Require(Contains(mergedSnapshot, "APS5_REPORT=0"), "snapshot merge preserves APS5_REPORT=0");
    Require(!HasName(mergedSnapshot, "APS5_PAD_RECORD"), "snapshot merge strips APS5_PAD_RECORD");
    Require(Contains(mergedSnapshot, "BENIGN_GUEST=ok"), "snapshot merge keeps benign guest var");

    const auto merged = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, true);
    Require(Contains(merged, "PATH=/usr/bin"), "trusted PATH preserved");
    Require(Contains(merged, "ANYPS5_MAIN_EXECUTABLE=/trusted/eboot"), "trusted ANYPS5_MAIN_EXECUTABLE preserved");
    Require(Contains(merged, "APS5_EBOOT=/trusted/eboot"), "trusted APS5_EBOOT preserved");
    Require(Contains(merged, "LD_LIBRARY_PATH=/trusted/lib"), "trusted LD_LIBRARY_PATH preserved");
    Require(!HasName(merged, "APS5_PAD_RECORD"), "parent APS5_PAD_RECORD stripped");
    Require(!HasName(merged, "ANYPS5_LOG_FILE"), "parent ANYPS5_LOG_FILE stripped");
    Require(!HasName(merged, "ANYPS5_LOG_MAX_BYTES"), "parent ANYPS5_LOG_MAX_BYTES stripped");
    Require(!HasName(merged, "ANYPS5_LOG_KEEP"), "parent ANYPS5_LOG_KEEP stripped");
    Require(!HasName(merged, "APS5_FRAME_CAPTURE"), "parent APS5_FRAME_CAPTURE stripped");
    Require(!HasName(merged, "ANYPS5_SHADER_CACHE_DIR"), "guest ANYPS5_SHADER_CACHE_DIR stripped");
    Require(!HasName(merged, "LD_PRELOAD"), "guest LD_PRELOAD stripped");
    Require(!HasName(merged, "NO_EQUALS"), "malformed entry stripped");
    Require(!HasName(merged, "BAD_UTF8"), "invalid UTF-8 entry stripped");
    Require(Contains(merged, "BENIGN_HOST=from_guest"), "benign host variable overridden");
    Require(Contains(merged, "BENIGN_GUEST=ok"), "benign guest variable passed through");

    const std::vector<std::string> copiedGuest = {
        "APS5_PAD_RECORD=/evil/pad.txt",
        "BENIGN_GUEST=from_vector",
    };
    const auto mergedVector = HostEnvironment::MergePosixEnvironment(hostEnv, copiedGuest, true);
    Require(!HasName(mergedVector, "APS5_PAD_RECORD"), "vector merge strips parent and guest APS5_PAD_RECORD");
    Require(Contains(mergedVector, "BENIGN_GUEST=from_vector"), "vector merge passes benign guest var");

    const auto hostOnly = HostEnvironment::MergePosixEnvironment(hostEnv, guestEnv, false);
    Require(Contains(hostOnly, "BENIGN_HOST=from_host"), "mergeGuest=false preserves host");
    Require(!HasName(hostOnly, "BENIGN_GUEST"), "mergeGuest=false ignores guest");
    Require(!HasName(hostOnly, "APS5_PAD_RECORD"), "mergeGuest=false strips parent APS5_PAD_RECORD");
    Require(!HasName(hostOnly, "ANYPS5_LOG_FILE"), "mergeGuest=false strips parent ANYPS5_LOG_FILE");

    std::puts("host_environment tests passed");
    return 0;
}
