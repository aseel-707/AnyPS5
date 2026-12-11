#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdlib>
#include <cstring>

static void Require(bool value) { if (!value) std::abort(); }

int main() {
    char before[1024]{};
    Require(getcwd_nid_postfix(before, sizeof(before)) != nullptr);
    for (int noChdir : {0, 1}) {
        for (int noClose : {0, 1}) {
            *__error_nid_postfix() = 0;
            Require(daemon_nid_postfix(noChdir, noClose) == -1);
            Require(*__error_nid_postfix() == 1);
            char after[1024]{};
            Require(getcwd_nid_postfix(after, sizeof(after)) != nullptr);
            Require(std::strcmp(before, after) == 0);
        }
    }
}
