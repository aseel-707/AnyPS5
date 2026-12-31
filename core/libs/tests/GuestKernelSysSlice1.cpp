#include "prx/libkernel_sys/include/Api.hpp"
#include "prx/libkernel_sys/include/AdditionalExports.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "ProcessParametersFixture.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestErrno.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#if !defined(_WIN32)
#include <csignal>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

alignas(16) std::array<std::byte, 0x40> g_processParams{};
constexpr std::size_t PageSize = 0x4000;
std::string g_selfExecutable;

struct DirectMemoryQueryInfo {
    std::int64_t start;
    std::int64_t end;
    int memoryType;
};

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "KERNEL SYS SLICE 1: %s\n", message);
        std::abort();
    }
}


void CheckModuleExports() {
    std::vector<KernelModule> handles(256, -1);
    std::size_t actual = 0;
    Require(__sys_dl_get_list_nid_postfix(handles.data(), handles.size(), &actual) == 0 && actual > 0,
            "__sys_dl_get_list failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_list_nid_postfix(nullptr, 0, &actual) == -1 && *__error_nid_postfix() == 14,
            "__sys_dl_get_list null pointer did not set EFAULT");

    const KernelModule exeHandle = sceKernelGetExecutableModuleHandle();

    std::vector<KernelModule> libdbgHandles(256, -1);
    std::size_t libdbgActual = 0;
    Require(__sys_dynlib_get_list_for_libdbg_nid_postfix(libdbgHandles.data(), libdbgHandles.size(), &libdbgActual) == 0 &&
            libdbgActual == actual,
            "__sys_dynlib_get_list_for_libdbg mismatch");
    bool foundExeInLibdbg = false;
    for (std::size_t i = 0; i < libdbgActual; ++i) {
        if (libdbgHandles[i] == exeHandle) {
            foundExeInLibdbg = true;
            break;
        }
    }
    Require(foundExeInLibdbg, "__sys_dynlib_get_list_for_libdbg did not include executable handle");

    std::vector<KernelModule> modListHandles(256, -1);
    std::size_t modListActual = 0;
    Require(get_module_info_list_nid_postfix(modListHandles.data(), modListHandles.size(), &modListActual) == 0 &&
            modListActual == actual,
            "get_module_info_list mismatch");

    std::vector<KernelModule> list2Handles(256, -1);
    std::size_t list2Actual = 0;
    Require(__sys_dynlib_get_list2_nid_postfix(list2Handles.data(), list2Handles.size(), &list2Actual) == 0 &&
            list2Actual <= actual,
            "__sys_dynlib_get_list2 failed");

    ModuleInfo info{};
    info.st_size = sizeof(info);
    Require(__sys_dl_get_info_nid_postfix(exeHandle, &info) == 0 && info.segment_count > 0,
            "__sys_dl_get_info failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_info_nid_postfix(exeHandle, reinterpret_cast<ModuleInfo*>(0x10)) == -1 && *__error_nid_postfix() == 14,
            "__sys_dl_get_info bad pointer did not set EFAULT");

    ModuleInfo info2{};
    info2.st_size = sizeof(info2);
    Require(__sys_dl_get_info_2_nid_postfix(exeHandle, &info2) == 0 &&
            info2.segment_count > 0 && info2.segments[0].address == info.segments[0].address,
            "__sys_dl_get_info_2 failed for executable handle");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_info_2_nid_postfix(-1, &info2) == -1 && *__error_nid_postfix() == 3,
            "__sys_dl_get_info_2 invalid handle did not set ESRCH");

    ModuleInfo dynInfo2{};
    dynInfo2.st_size = sizeof(dynInfo2);
    Require(__sys_dynlib_get_info2_nid_postfix(exeHandle, &dynInfo2) == 0 &&
            dynInfo2.segment_count > 0 && dynInfo2.segments[0].address == info.segments[0].address,
            "__sys_dynlib_get_info2 failed for executable handle");
    *__error_nid_postfix() = 0;
    Require(__sys_dynlib_get_info2_nid_postfix(-1, &dynInfo2) == -1 && *__error_nid_postfix() == 3,
            "__sys_dynlib_get_info2 invalid handle did not set ESRCH");

    ModuleInfoEx infoEx{};
    infoEx.st_size = sizeof(infoEx);
    Require(__sys_dynlib_get_info_for_libdbg_nid_postfix(exeHandle, &infoEx) == 0 && infoEx.id == exeHandle,
            "__sys_dynlib_get_info_for_libdbg failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dynlib_get_info_for_libdbg_nid_postfix(-1, &infoEx) == -1 && *__error_nid_postfix() == 3,
            "__sys_dynlib_get_info_for_libdbg invalid handle did not set ESRCH");

    const std::uint64_t firstAddr = sceKernelGetFirstImageAddr();
    Require(firstAddr != 0 && firstAddr == info.segments[0].address, "sceKernelGetFirstImageAddr mismatch");

    int loadRes = -1;
    Require(sceKernelLoadStartModuleInternalForMono(nullptr, 0, nullptr, 0, nullptr, &loadRes) ==
            static_cast<KernelModule>(SCE_KERNEL_ERROR_EFAULT),
            "sceKernelLoadStartModuleInternalForMono null path did not return EFAULT");
    Require(sceKernelLoadStartModuleInternalForMono("/system/common/lib/nonexistent_mono.sprx", 0, nullptr, 0, nullptr, &loadRes) ==
            static_cast<KernelModule>(SCE_KERNEL_ERROR_ENOENT),
            "sceKernelLoadStartModuleInternalForMono nonexistent path did not return ENOENT");
}

void CheckProcessAndSystemExports() {
    std::int32_t sdkVer = 0;
    Require(get_sdk_compiled_version_nid_postfix(&sdkVer) == 0 && sdkVer == 0x07008001,
            "get_sdk_compiled_version failed");
    *__error_nid_postfix() = 0;
    Require(get_sdk_compiled_version_nid_postfix(nullptr) == -1 && *__error_nid_postfix() == 22,
            "get_sdk_compiled_version null did not set EINVAL");
    *__error_nid_postfix() = 0;
    Require(get_sdk_compiled_version_nid_postfix(reinterpret_cast<std::int32_t*>(0x10)) == -1 && *__error_nid_postfix() == 14,
            "get_sdk_compiled_version bad pointer did not set EFAULT");

    SceKernelSystemSwVersion swVer{};
    Require(sceKernelGetPs4SystemSwVersion(&swVer) == 0 && swVer.version != 0,
            "sceKernelGetPs4SystemSwVersion failed");
    Require(sceKernelGetPs4SystemSwVersion(reinterpret_cast<SceKernelSystemSwVersion*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetPs4SystemSwVersion bad pointer did not return EFAULT");

    std::array<std::uint8_t, 0x58> appInfo1{};
    std::array<std::uint8_t, 0x58> appInfo2{};
    Require(sceKernelGetAppInfo2(getpid_nid_postfix(), appInfo1.data()) == 0, "sceKernelGetAppInfo2 failed");
    Require(sceKernelGetAppInfoByAppId(1, appInfo2.data()) == 0, "sceKernelGetAppInfoByAppId(1) failed");
    Require(appInfo1 == appInfo2, "sceKernelGetAppInfoByAppId mismatch with sceKernelGetAppInfo2");
    Require(sceKernelGetAppInfoByAppId(0, appInfo2.data()) == 0, "sceKernelGetAppInfoByAppId(0) failed");
    Require(sceKernelGetAppInfoByAppId(99, appInfo2.data()) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetAppInfoByAppId invalid appId did not return ESRCH");
    Require(sceKernelGetAppInfoByAppId(1, reinterpret_cast<void*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetAppInfoByAppId bad pointer did not return EFAULT");

    std::uint32_t category = 0;
    Require(sceKernelGetAppCategoryTypeByAppId(1, &category) == 0 && category == 7u,
            "sceKernelGetAppCategoryTypeByAppId(1) failed");
    category = 0;
    Require(sceKernelGetAppCategoryTypeByAppId(0, &category) == 0 && category == 7u,
            "sceKernelGetAppCategoryTypeByAppId(0) failed");
    Require(sceKernelGetAppCategoryTypeByAppId(1, nullptr) == SCE_KERNEL_ERROR_EINVAL,
            "sceKernelGetAppCategoryTypeByAppId null did not return EINVAL");
    Require(sceKernelGetAppCategoryTypeByAppId(42, &category) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetAppCategoryTypeByAppId invalid appId did not return ESRCH");
    Require(sceKernelGetAppCategoryTypeByAppId(1, reinterpret_cast<std::uint32_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetAppCategoryTypeByAppId bad pointer did not return EFAULT");

    errno = 0x51;
    std::size_t sbLen = 0;
    char sbBuf[64]{};
    Require(sceKernelSandboxPath(nullptr, nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelSandboxPath null len did not return EINVAL");
    Require(sceKernelSandboxPath(sbBuf, reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSandboxPath bad len pointer did not return EFAULT");
    Require(sceKernelSandboxPath(sbBuf, &sbLen) == SCE_KERNEL_ERROR_ENOMEM && sbLen >= 2,
            "sceKernelSandboxPath zero capacity did not return ENOMEM");
    const std::size_t requiredLen = sbLen;
    Require(sceKernelSandboxPath(reinterpret_cast<char*>(0x10), &sbLen) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSandboxPath bad buf pointer did not return EFAULT");
    sbLen = sizeof(sbBuf);
    Require(sceKernelSandboxPath(sbBuf, &sbLen) == 0 && sbLen == requiredLen && sbBuf[0] == '/',
            "sceKernelSandboxPath failed");
    Require(errno == 0x51, "sceKernelSandboxPath clobbered errno");

    errno = 0x52;
    char procName[32]{};
    Require(sceKernelGetProcessName(0, nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelGetProcessName null did not return EINVAL");
    Require(sceKernelGetProcessName(getpid_nid_postfix() + 999, procName) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetProcessName invalid pid did not return ESRCH");
    Require(sceKernelGetProcessName(0, reinterpret_cast<char*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetProcessName bad pointer did not return EFAULT");
    Require(sceKernelGetProcessName(0, procName) == 0 && std::strcmp(procName, "eboot.bin") == 0,
            "sceKernelGetProcessName default name mismatch");

    Require(sceKernelSetProcessName(nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelSetProcessName null did not return EINVAL");
    Require(sceKernelSetProcessName(reinterpret_cast<const char*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSetProcessName bad pointer did not return EFAULT");
    const std::string tooLong(40, 'a');
    Require(sceKernelSetProcessName(tooLong.c_str()) == SCE_KERNEL_ERROR_ENAMETOOLONG,
            "sceKernelSetProcessName too long did not return ENAMETOOLONG");
    Require(sceKernelSetProcessName("slice1_proc") == 0, "sceKernelSetProcessName failed");
    std::memset(procName, 0, sizeof(procName));
    Require(sceKernelGetProcessName(getpid_nid_postfix(), procName) == 0 && std::strcmp(procName, "slice1_proc") == 0,
            "sceKernelGetProcessName after set mismatch");
    Require(errno == 0x52, "process name functions clobbered errno");

    Require(sceKernelInternalHeapPrintBacktraceWithModuleInfo() == 0,
            "sceKernelInternalHeapPrintBacktraceWithModuleInfo failed");
    Require(sceKernelGetSanitizerMallocReplace() == sceKernelGetSanitizerMallocReplaceExternal(),
            "sceKernelGetSanitizerMallocReplace mismatch");
    Require(sceKernelGetSanitizerNewReplace() == sceKernelGetSanitizerNewReplaceExternal(),
            "sceKernelGetSanitizerNewReplace mismatch");

    const int kq = __sys_kqueueex_nid_postfix("slice1_kq", 0);
    Require(kq >= 0, "__sys_kqueueex failed");
    Require(close_nid_postfix(kq) == 0, "close after __sys_kqueueex failed");
    const int kqNull = __sys_kqueueex_nid_postfix(nullptr, 0);
    Require(kqNull >= 0, "__sys_kqueueex null name flags=0 failed");
    Require(close_nid_postfix(kqNull) == 0, "close after __sys_kqueueex(null, 0) failed");
    bool kqFlagsThrew = false;
    try {
        __sys_kqueueex_nid_postfix(nullptr, 1);
    } catch (const std::runtime_error& err) {
        kqFlagsThrew = std::string(err.what()).find("__sys_kqueueex: non-zero flags") != std::string::npos;
    }
    Require(kqFlagsThrew, "__sys_kqueueex non-zero flags did not throw expected NotImplemented diagnostic");
    *__error_nid_postfix() = 0;
    Require(__sys_kqueueex_nid_postfix(reinterpret_cast<const char*>(0x10), 0) == -1 && *__error_nid_postfix() == 14,
            "__sys_kqueueex bad name pointer did not set EFAULT");

    PthreadMutex mutex{};
    Require(pthread_mutex_init_for_mono_nid_postfix(&mutex, nullptr) == 0, "pthread_mutex_init_for_mono failed");
    Require(pthread_mutex_lock_nid_postfix(&mutex) == 0, "lock mono mutex failed");
    Require(pthread_mutex_unlock_nid_postfix(&mutex) == 0, "unlock mono mutex failed");
    Require(pthread_mutex_destroy_nid_postfix(&mutex) == 0, "destroy mono mutex failed");

    const Pthread self = pthread_self_nid_postfix();
    KernelSchedParam param{};
    int policy = 0;
    Require(pthread_getschedparam_nid_postfix(self, &policy, &param) == 0,
            "pthread_getschedparam failed");
    const int originalPrio = param.sched_priority;
    const int updatedPrio = originalPrio == 700 ? 701 : 700;
    Require(pthread_setschedother_np_nid_postfix(self, updatedPrio) == 0,
            "pthread_setschedother_np failed");
    KernelSchedParam verified{};
    int verifiedPolicy = 0;
    Require(pthread_getschedparam_nid_postfix(self, &verifiedPolicy, &verified) == 0 && verified.sched_priority == updatedPrio,
            "pthread_setschedother_np did not apply priority");
    Require(pthread_setschedother_np_nid_postfix(self, originalPrio) == 0,
            "pthread_setschedother_np restore failed");
    Require(pthread_setschedother_np_nid_postfix(nullptr, originalPrio) == 22,
            "pthread_setschedother_np null thread did not return EINVAL");
    Require(pthread_setschedother_np_nid_postfix(self, 100) == 22,
            "pthread_setschedother_np invalid priority did not return EINVAL");

    sceKernelSetGPI(0x12345678u);
    Require(sceKernelGetGPO() == 0x12345678u, "sceKernelGetGPO/sceKernelSetGPI roundtrip failed");
    sceKernelSetGPI(0u);
    Require(sceKernelGetGPO() == 0u, "sceKernelGetGPO reset failed");
}

}

int main(int argc, char** argv) {
    if (argc > 0 && argv[0] != nullptr) {
        g_selfExecutable = std::filesystem::absolute(argv[0]).string();
    }
    const std::uint64_t size = g_processParams.size();
    const std::uint32_t magic = 0x4942524f;
    const std::uint32_t ps4SdkVersion = 0x07008001;
    const std::uint32_t ps5SdkVersion = 0x0a008001;
    std::memcpy(g_processParams.data(), &size, sizeof(size));
    std::memcpy(g_processParams.data() + 8, &magic, sizeof(magic));
    std::memcpy(g_processParams.data() + 0x10, &ps4SdkVersion, sizeof(ps4SdkVersion));
    std::memcpy(g_processParams.data() + 0x14, &ps5SdkVersion, sizeof(ps5SdkVersion));
    Require(ProcessParametersFixture::Install(g_processParams.data(), g_processParams.size()),
            "process parameters were not installed");

    const auto original = std::filesystem::current_path();
    const auto directory = original / ("kernel-sys-slice1-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(directory), "test directory could not be created");
    std::filesystem::current_path(directory);
    std::filesystem::create_directories("app0/sce_sys");
    {
        std::ofstream param("app0/sce_sys/param.json", std::ios::binary);
        param << R"({"titleId":"PPSA00001","applicationCategoryType":7,"localizedParameters":{"en-US":{"titleName":"Slice1"}}})";
        Require(static_cast<bool>(param), "param.json could not be written");
    }

    CheckModuleExports();
    CheckProcessAndSystemExports();

    std::filesystem::current_path(original);
    std::filesystem::remove_all(directory);
    std::puts("KERNEL SYS SLICE 1 tests passed");
    return 0;
}
