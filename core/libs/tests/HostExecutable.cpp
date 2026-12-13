#include "prx/libc/include/HostExecutable.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

[[noreturn]] void Reject(const std::string& reason) {
    throw std::runtime_error(reason);
}

void ExpectConvertedName(std::string_view input, std::string_view expected) {
    const auto actual = HostExecutable::ConvertedName(input, Reject);
    Require(actual == expected, "expected " + std::string(expected) + " for " + std::string(input) + ", got " + actual);
}

void ExpectConvertedNameRejected(std::string_view input, const std::string& label) {
    bool rejected = false;
    try {
        (void)HostExecutable::ConvertedName(input, [&](const std::string& reason) {
            rejected = true;
            throw std::runtime_error(reason);
        });
    } catch (const std::runtime_error&) {
    }
    Require(rejected, "ConvertedName accepted " + label);
}

void ExpectBeside(const std::filesystem::path& directory, const std::filesystem::path& target, std::string_view guest) {
    HostExecutable::RequireBeside(directory, target, guest, Reject);
}

void ExpectNotBeside(const std::filesystem::path& directory, const std::filesystem::path& target, std::string_view guest, const std::string& label) {
    bool rejected = false;
    try {
        HostExecutable::RequireBeside(directory, target, guest, [&](const std::string& reason) {
            rejected = true;
            throw std::runtime_error(reason);
        });
    } catch (const std::runtime_error&) {
    }
    Require(rejected, "RequireBeside accepted " + label);
}

void CheckConvertedNameValid() {
    ExpectConvertedName("/app0/eboot.bin", "eboot.bin");
    ExpectConvertedName("/app0/bin/helper.elf", "bin.helper.elf");
    ExpectConvertedName("/app0/sub/tool.elf", "sub.tool.elf");
    ExpectConvertedName("/app0/a/b/c/worker.bin", "a.b.c.worker.bin");
}

void CheckConvertedNameRejected() {
    ExpectConvertedNameRejected("/app0/..\\..\\marker", "backslash traversal");
    ExpectConvertedNameRejected("/app0/sub\\helper.elf", "backslash in component");
    ExpectConvertedNameRejected("/app0/C:\\marker", "drive letter with backslash");
    ExpectConvertedNameRejected("/app0/C:marker", "drive letter colon");
    ExpectConvertedNameRejected("/app0/\\\\server\\share\\bin", "UNC prefix");
    ExpectConvertedNameRejected(std::string_view("/app0/bin\0/helper.elf", 21), "embedded NUL byte");
    ExpectConvertedNameRejected(std::string_view("/app0/helper.elf\0", 17), "trailing NUL byte");
    ExpectConvertedNameRejected("/other/helper.elf", "path outside /app0");
    ExpectConvertedNameRejected("/app0/", "empty component");
    ExpectConvertedNameRejected("/app0//helper.elf", "double slash empty component");
    ExpectConvertedNameRejected("/app0/bin/", "trailing slash empty component");
    ExpectConvertedNameRejected("/app0/.", "dot component");
    ExpectConvertedNameRejected("/app0/bin/./helper.elf", "nested dot component");
    ExpectConvertedNameRejected("/app0/..", "dot-dot component");
    ExpectConvertedNameRejected("/app0/bin/../helper.elf", "nested dot-dot component");
}

void CheckRequireBeside() {
    const std::filesystem::path appDir("/opt/game");
    ExpectBeside(appDir, appDir / "bin.helper.elf", "/app0/bin/helper.elf");
    ExpectBeside(std::filesystem::path("/opt/game/"), appDir / "bin.helper.elf", "/app0/bin/helper.elf");
    ExpectBeside(std::filesystem::path("/"), std::filesystem::path("/helper.elf"), "/app0/helper.elf");

    ExpectNotBeside(appDir, appDir / ".." / "marker", "/app0/../marker", "parent traversal");
    ExpectNotBeside(appDir, appDir / "sub" / "helper.elf", "/app0/sub/helper.elf", "nested subdirectory");
    ExpectNotBeside(appDir, std::filesystem::path("/opt/other/helper.elf"), "/app0/helper.elf", "sibling directory");
    ExpectNotBeside(appDir, std::filesystem::path("/etc/passwd"), "/app0/passwd", "absolute root override");
    ExpectNotBeside(std::filesystem::path("relative/dir"), std::filesystem::path("/relative/dir/helper.elf"), "/app0/helper.elf", "relative to absolute root override");
    ExpectNotBeside(appDir, std::filesystem::path("/opt/game/"), "/app0/", "trailing slash target");
    ExpectNotBeside(appDir, appDir / ".", "/app0/.", "dot target");
    ExpectNotBeside(appDir, appDir / "..", "/app0/..", "dot-dot target");
    ExpectNotBeside(appDir, appDir / "..\\..\\marker", "/app0/..\\..\\marker", "backslash filename");
    ExpectNotBeside(appDir, appDir / "C:\\marker", "/app0/C:\\marker", "drive letter filename");
    ExpectNotBeside(appDir, appDir / "\\\\server\\share\\bin", "/app0/\\\\server\\share\\bin", "UNC filename");
}

}

int main() {
    try {
        CheckConvertedNameValid();
        CheckConvertedNameRejected();
        CheckRequireBeside();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
