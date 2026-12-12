#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libScePosixForWebKit/include/Api.hpp"
#include <array>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

static void Require(bool condition) { if (!condition) std::abort(); }

#ifdef _WIN32
int main() {
    int descriptors[2]{-1, -1};
    Require(_pipe(descriptors, 64, _O_BINARY) == 0);
    std::array<char, 64> name{};

    *__error_nid_postfix() = 0;
    Require(ttyname_nid_postfix(descriptors[0]) == nullptr && *__error_nid_postfix() == 25);
    *__error_nid_postfix() = 0;
    Require(ttyname_nid_postfix(-1) == nullptr && *__error_nid_postfix() == 9);
    Require(ttyname_r_nid_postfix(descriptors[0], name.data(), name.size()) == 25);
    Require(ttyname_r_nid_postfix(-1, name.data(), name.size()) == 9);
    Require(ttyname_r_nid_postfix(descriptors[0], nullptr, 16) == 22);
    Require(ttyname_r_nid_postfix(descriptors[0], name.data(), 0) == 34);
    Require(_close(descriptors[0]) == 0 && _close(descriptors[1]) == 0);

    for (int standard = 0; standard <= 2; ++standard) {
        if (isatty_nid_postfix(standard) == 1) {
            const char* resolved = ttyname_nid_postfix(standard);
            Require(resolved != nullptr && resolved[0] != '\0');
            const std::size_t length = std::strlen(resolved);
            Require(ttyname_r_nid_postfix(standard, name.data(), length) == 34);
            Require(ttyname_r_nid_postfix(standard, name.data(), length + 1) == 0);
            Require(std::strcmp(name.data(), resolved) == 0);
        }
    }
    return 0;
}
#else
int main() {
    int descriptors[2];
    Require(pipe(descriptors) == 0);
    std::array<char, 64> name{};

    *__error_nid_postfix() = 0;
    Require(ttyname_nid_postfix(descriptors[0]) == nullptr && *__error_nid_postfix() == 25);
    *__error_nid_postfix() = 0;
    Require(ttyname_nid_postfix(-1) == nullptr && *__error_nid_postfix() == 9);
    Require(ttyname_r_nid_postfix(descriptors[0], name.data(), name.size()) == 25);
    Require(ttyname_r_nid_postfix(-1, name.data(), name.size()) == 9);
    Require(ttyname_r_nid_postfix(descriptors[0], nullptr, 16) == 22);
    Require(ttyname_r_nid_postfix(descriptors[0], name.data(), 0) == 34);
    Require(close(descriptors[0]) == 0 && close(descriptors[1]) == 0);

    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master >= 0) {
        Require(grantpt(master) == 0 && unlockpt(master) == 0);
        const char* slavePath = ptsname(master);
        Require(slavePath != nullptr);
        const int slave = open(slavePath, O_RDWR | O_NOCTTY);
        Require(slave >= 0);

        *__error_nid_postfix() = 77;
        const char* resolved = ttyname_nid_postfix(slave);
        Require(resolved != nullptr && std::strcmp(resolved, slavePath) == 0 && *__error_nid_postfix() == 77);

        const std::size_t pathLength = std::strlen(slavePath);
        std::array<char, 256> terminal{};
        Require(ttyname_r_nid_postfix(slave, terminal.data(), 1) == 34);
        Require(ttyname_r_nid_postfix(slave, terminal.data(), pathLength) == 34);
        Require(ttyname_r_nid_postfix(slave, terminal.data(), pathLength + 1) == 0);
        Require(std::strcmp(terminal.data(), slavePath) == 0);

        const std::size_t pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        void* unwritable = mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(unwritable != MAP_FAILED);
        Require(ttyname_r_nid_postfix(slave, static_cast<char*>(unwritable), pageSize) == 14);
        Require(munmap(unwritable, pageSize) == 0);

        Require(close(slave) == 0 && close(master) == 0);
    }
    return 0;
}
#endif
