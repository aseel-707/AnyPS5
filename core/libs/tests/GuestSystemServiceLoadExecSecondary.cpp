#include "prx/libSceSystemService/include/SystemService.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <vector>
#endif

namespace {

constexpr const char* Started = "--started-by-load-exec";
constexpr const char* Secondary = "--secondary";

void Require(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "LoadExec secondary: %s\n", message);
        std::abort();
    }
}

std::filesystem::path Own() {
#ifdef __APPLE__
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> path(size);
    Require(_NSGetExecutablePath(path.data(), &size) == 0, "locating the test executable");
    return std::filesystem::absolute(path.data());
#else
    return std::filesystem::read_symlink("/proc/self/exe");
#endif
}

int StartThirdFromSecond(const std::filesystem::path& own, const std::string& extension) {
    const std::string stem = "anyps5-load-exec-secondary-" + std::to_string(::getpid()) + (extension.empty() ? "-bare" : "-suffixed");
    const auto directory = own.parent_path();
    const auto main = directory / (stem + extension);
    const auto second = directory / (stem + ".second.bin" + extension);
    const auto third = directory / (stem + ".third.bin" + extension);
    for (const auto& link : {main, second, third}) {
        std::filesystem::remove(link);
        std::filesystem::create_hard_link(own, link);
    }
    const std::string guest = "/app0/" + stem + "/third.bin";
    const pid_t child = ::fork();
    Require(child >= 0, "fork");
    if (child == 0) {
        if (::setenv("APS5_EBOOT", main.c_str(), 1) != 0) ::_exit(72);
        ::execl(second.c_str(), second.c_str(), Secondary, guest.c_str(), static_cast<char*>(nullptr));
        ::_exit(73);
    }
    int status = 0;
    const bool waited = ::waitpid(child, &status, 0) == child;
    for (const auto& link : {main, second, third}) std::filesystem::remove(link);
    Require(waited, "waiting for the secondary executable");
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

int StartThirdFromAliasedMain(const std::filesystem::path& own) {
    const std::string stem = "anyps5-load-exec-alias-" + std::to_string(::getpid());
    const auto directory = own.parent_path();
    const auto realMain = directory / (stem + "-host");
    const auto aliasMain = directory / (stem + ".elf");
    const auto second = directory / (stem + ".second.bin.elf");
    const auto third = directory / (stem + ".third.bin.elf");
    std::error_code error;
    for (const auto& path : {realMain, aliasMain, second, third}) std::filesystem::remove(path, error);
    for (const auto& link : {realMain, second, third}) std::filesystem::create_hard_link(own, link);
    std::filesystem::create_symlink(realMain, aliasMain);
    const std::string guest = "/app0/" + stem + "/third.bin";
    const pid_t child = ::fork();
    Require(child >= 0, "fork");
    if (child == 0) {
        if (::setenv("APS5_EBOOT", aliasMain.c_str(), 1) != 0) ::_exit(72);
        ::execl(second.c_str(), second.c_str(), Secondary, guest.c_str(), static_cast<char*>(nullptr));
        ::_exit(73);
    }
    int status = 0;
    const bool waited = ::waitpid(child, &status, 0) == child;
    for (const auto& path : {realMain, aliasMain, second, third}) std::filesystem::remove(path, error);
    Require(waited, "waiting for aliased-main secondary executable");
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

int StartThirdFromAliasedDirectory(const std::filesystem::path& own) {
    const std::string stem = "anyps5-load-exec-diralias-" + std::to_string(::getpid());
    const auto directory = own.parent_path();
    const auto main = directory / (stem + ".elf");
    const auto second = directory / (stem + ".second.bin.elf");
    const auto third = directory / (stem + ".third.bin.elf");
    const auto aliasDir = std::filesystem::temp_directory_path() / (stem + "-dir");
    std::error_code error;
    std::filesystem::remove(aliasDir, error);
    for (const auto& path : {main, second, third}) std::filesystem::remove(path, error);
    for (const auto& link : {main, second, third}) std::filesystem::create_hard_link(own, link);
    std::filesystem::create_directory_symlink(directory, aliasDir, error);
    Require(!error, "creating directory alias symlink");
    const auto aliasedMain = aliasDir / main.filename();
    const std::string guest = "/app0/" + stem + "/third.bin";
    const pid_t child = ::fork();
    Require(child >= 0, "fork");
    if (child == 0) {
        if (::setenv("APS5_EBOOT", aliasedMain.c_str(), 1) != 0) ::_exit(72);
        ::execl(second.c_str(), second.c_str(), Secondary, guest.c_str(), static_cast<char*>(nullptr));
        ::_exit(73);
    }
    int status = 0;
    const bool waited = ::waitpid(child, &status, 0) == child;
    std::filesystem::remove(aliasDir, error);
    for (const auto& path : {main, second, third}) std::filesystem::remove(path, error);
    Require(waited, "waiting for aliased-directory secondary executable");
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

int StartThirdWhenRecordedMainRemoved(const std::filesystem::path& own) {
    const std::string stem = "anyps5-load-exec-missingmain-" + std::to_string(::getpid());
    const auto directory = own.parent_path();
    const auto missingMain = directory / (stem + ".elf");
    const auto second = directory / (stem + ".second.bin.elf");
    const auto third = directory / (stem + ".third.bin.elf");
    std::error_code error;
    for (const auto& path : {missingMain, second, third}) std::filesystem::remove(path, error);
    for (const auto& link : {second, third}) std::filesystem::create_hard_link(own, link);
    const std::string guest = "/app0/" + stem + "/third.bin";
    const pid_t child = ::fork();
    Require(child >= 0, "fork");
    if (child == 0) {
        if (::setenv("APS5_EBOOT", missingMain.c_str(), 1) != 0) ::_exit(72);
        ::execl(second.c_str(), second.c_str(), Secondary, guest.c_str(), static_cast<char*>(nullptr));
        ::_exit(73);
    }
    int status = 0;
    const bool waited = ::waitpid(child, &status, 0) == child;
    for (const auto& path : {second, third}) std::filesystem::remove(path, error);
    Require(waited, "waiting for secondary executable with missing recorded main");
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

int ExpectRejectedMainExecutable(const std::filesystem::path& own, const std::string& ebootValue) {
    const pid_t child = ::fork();
    Require(child >= 0, "fork");
    if (child == 0) {
        if (::setenv("APS5_EBOOT", ebootValue.c_str(), 1) != 0) ::_exit(72);
        ::execl(own.c_str(), own.c_str(), Secondary, "/app0/eboot.bin", static_cast<char*>(nullptr));
        ::_exit(73);
    }
    int status = 0;
    Require(::waitpid(child, &status, 0) == child, "waiting for rejected APS5_EBOOT child");
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

}

int main(int argc, char** argv) {
    if (argc == 1 && std::strcmp(argv[0], Started) == 0) return 0;
    if (argc == 3 && std::strcmp(argv[1], Secondary) == 0) {
        const char* const arguments[] = {Started, nullptr};
        try {
            sceSystemServiceLoadExec(argv[2], arguments);
        } catch (const std::runtime_error& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 75;
        }
        return 76;
    }
    const auto own = Own();
    Require(StartThirdFromSecond(own, ".elf") == 0, "a secondary executable did not start another one beside a main executable with an extension");
    Require(StartThirdFromSecond(own, "") == 0, "a secondary executable did not start another one beside a main executable without an extension");
    Require(StartThirdFromAliasedMain(own) == 0, "a secondary executable did not preserve the configured extension of an aliased APS5_EBOOT");
    Require(StartThirdFromAliasedDirectory(own) == 0, "a secondary executable rejected an APS5_EBOOT through a directory alias");
    Require(StartThirdWhenRecordedMainRemoved(own) == 0, "a secondary executable failed when the recorded main image was absent");
    Require(ExpectRejectedMainExecutable(own, "/bin/sh") == 75, "APS5_EBOOT outside executable directory was not rejected");
    Require(ExpectRejectedMainExecutable(own, "/nonexistent/inert-main-marker") == 75, "nonexistent APS5_EBOOT outside directory was not rejected");
    Require(ExpectRejectedMainExecutable(own, (own.parent_path() / "missing-eboot-marker").string()) == 75, "nonexistent APS5_EBOOT inside directory was not rejected");
    const auto escapingLink = own.parent_path() / ("anyps5-load-exec-escape-" + std::to_string(::getpid()));
    std::error_code error;
    std::filesystem::remove(escapingLink, error);
    std::filesystem::create_symlink("/bin/sh", escapingLink, error);
    Require(!error, "creating escaping symlink for APS5_EBOOT test");
    const int escapeExit = ExpectRejectedMainExecutable(own, escapingLink.string());
    std::filesystem::remove(escapingLink, error);
    Require(escapeExit == 75, "escaping symlink APS5_EBOOT was not rejected");
    std::puts("LoadExec secondary tests passed");
    return 0;
}
