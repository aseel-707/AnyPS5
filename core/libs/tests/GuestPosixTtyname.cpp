#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libScePosixForWebKit/include/Api.hpp"
#include "TemporaryFile.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <source_location>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

static void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "ttyname check failed at line %u (guest errno %d)\n", location.line(), *__error_nid_postfix());
        std::abort();
    }
}

static void CheckError(int descriptor, int error) {
    std::array<char, 64> name;
    name.fill('!');
    const auto before = name;
    *__error_nid_postfix() = 123;
    Require(ttyname_r_nid_postfix(descriptor, name.data(), name.size()) == error);
    Require(*__error_nid_postfix() == 123 && name == before);
    Require(ttyname_r_nid_postfix(descriptor, nullptr, 16) == 22);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_r_nid_postfix(descriptor, name.data(), 0) == 34);
    Require(*__error_nid_postfix() == 123 && name == before);
    Require(ttyname_r_nid_postfix(descriptor, nullptr, 0) == 34);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_nid_postfix(descriptor) == nullptr && *__error_nid_postfix() == error);
}

#ifdef _WIN32
static void CheckConsoleHandle(int descriptor, const char* expected) {
    const auto length = std::strlen(expected);
    std::array<char, 16> name;
    name.fill('!');
    const auto before = name;
    *__error_nid_postfix() = 123;
    Require(ttyname_r_nid_postfix(descriptor, nullptr, 0) == 34);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_r_nid_postfix(descriptor, nullptr, 16) == 22);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_r_nid_postfix(descriptor, name.data(), length) == 34);
    Require(*__error_nid_postfix() == 123 && name == before);
    Require(ttyname_r_nid_postfix(descriptor, reinterpret_cast<char*>(std::uintptr_t{1}), length + 1) == 14);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_r_nid_postfix(descriptor, name.data(), length + 1) == 0);
    Require(*__error_nid_postfix() == 123);
    Require(std::memcmp(name.data(), expected, length + 1) == 0 && name[length + 1] == '!');
    const char* result = ttyname_nid_postfix(descriptor);
    Require(result && std::strcmp(result, expected) == 0 && *__error_nid_postfix() == 123);
}

static void CheckTerminal() {
    const int nullDevice = ::_open("NUL", _O_RDWR);
    Require(nullDevice >= 0);
    CheckError(nullDevice, 25);
    Require(::_close(nullDevice) == 0);

    const int consoleIn = ::_open("CONIN$", _O_RDONLY);
    if (consoleIn >= 0) {
        CheckConsoleHandle(consoleIn, "CONIN$");
        Require(::_close(consoleIn) == 0);
    }

    const int consoleOut = ::_open("CONOUT$", _O_RDWR);
    if (consoleOut >= 0) {
        CheckConsoleHandle(consoleOut, "CONOUT$");
        Require(::_close(consoleOut) == 0);
    }
}
#else
static void CheckTerminal() {
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
    Require(master >= 0 && ::grantpt(master) == 0 && ::unlockpt(master) == 0);
    const char* path = ::ptsname(master);
    Require(path);
    const int slave = ::open(path, O_RDWR | O_NOCTTY);
    Require(slave >= 0);
    std::array<char, 1024> expected{};
    Require(::ttyname_r(slave, expected.data(), expected.size()) == 0);
    const auto length = std::strlen(expected.data());
    std::array<char, 1025> name;
    name.fill('!');
    const auto before = name;
    *__error_nid_postfix() = 123;
    Require(ttyname_r_nid_postfix(slave, name.data(), length) == 34);
    Require(*__error_nid_postfix() == 123 && name == before);
    Require(ttyname_r_nid_postfix(slave, reinterpret_cast<char*>(std::uintptr_t{1}), length + 1) == 14);
    Require(*__error_nid_postfix() == 123);
    Require(ttyname_r_nid_postfix(slave, name.data(), length + 1) == 0);
    Require(*__error_nid_postfix() == 123);
    Require(std::memcmp(name.data(), expected.data(), length + 1) == 0 && name[length + 1] == '!');
    const char* result = ttyname_nid_postfix(slave);
    Require(result && std::strcmp(result, expected.data()) == 0 && *__error_nid_postfix() == 123);
    Require(::close(slave) == 0 && ::close(master) == 0);
}
#endif

int main() {
    CheckError(-1, 9);
    CheckError(100000, 9);
    int descriptors[2];
#ifndef _WIN32
    Require(::pipe(descriptors) == 0);
    CheckError(descriptors[0], 25);
    Require(::close(descriptors[0]) == 0 && ::close(descriptors[1]) == 0);
#endif
    Require(pipe_nid_postfix(descriptors) == 0);
    for (int descriptor : descriptors) {
        CheckError(descriptor, 25);
        Require(close_nid_postfix(descriptor) == 0);
        CheckError(descriptor, 9);
    }

    std::FILE* file = TemporaryFile::Open();
    Require(file);
#ifdef _WIN32
    const int regular = ::_fileno(file);
#else
    const int regular = ::fileno(file);
#endif
    Require(regular >= 0);
    CheckError(regular, 25);
    Require(std::fclose(file) == 0);
    CheckError(regular, 9);

    const int socket = socket_nid_postfix(2, 2, 0);
    Require(socket >= 0);
    CheckError(socket, 25);
    Require(close_nid_postfix(socket) == 0);
    CheckError(socket, 9);
    CheckTerminal();
    return 0;
}
