#include <dlfcn.h>
#include <stdio.h>

typedef const char* (*FailureFn)(void);

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <libc.prx> <module.so>\n", argv[0]);
        return 2;
    }
    void* libc = dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL);
    if (!libc) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", argv[1], dlerror());
        return 1;
    }
    void* module = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", argv[2], dlerror());
        return 1;
    }
    FailureFn run = (FailureFn)dlsym(module, "HostStaticLibstdcxxExceptionFailure");
    if (!run) {
        fprintf(stderr, "dlsym failed: %s\n", dlerror());
        return 1;
    }
    const char* failure = run();
    if (failure) {
        fprintf(stderr, "%s\n", failure);
        return 1;
    }
    puts("host static libstdc++ exceptions caught");
    return 0;
}
