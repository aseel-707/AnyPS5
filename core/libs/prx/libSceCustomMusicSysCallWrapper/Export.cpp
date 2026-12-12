#include "prx/libc/include/general/ExportMacros.hpp"
#include "prx/libSceCustomMusicSysCallWrapper/include/InventoryExports.hpp"
#include "prx/libSceCustomMusicSysCallWrapper/include/Api.hpp"
#include "prx/libSceAudiodec/libSceAudiodec.hpp"
#include "prx/libSceAudiodecCpu/libSceAudiodecCpu.hpp"
#include "prx/libSceNet/libSceNet.hpp"
#include "prx/libSceNetCtl/libSceNetCtl.hpp"
#include "prx/libkernel/libkernel.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include <cstdlib>

namespace {

struct ErrnoGuard {
    int saved = errno;
    ErrnoGuard() = default;
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
    ~ErrnoGuard() { errno = saved; }
};

bool MutexSlotReadable(const PthreadMutex* mutex) {
    const ErrnoGuard guard;
    return GuestReadable_nid_no_patch(mutex, sizeof(PthreadMutex));
}

}

extern "C" {

const char* APS5_VABI sceCustomMusicNetInetNtop(int af, const void* src, char* dst, uint32_t size) {
    return sceNetInetNtop(af, src, dst, size);
}

int APS5_VABI sceCustomMusicNetShutdown(int s, int how) {
    return sceNetShutdown(s, how);
}

int APS5_VABI sceCustomMusicNetSocketAbort(int s, int flags) {
    return sceNetSocketAbort(s, flags);
}

int APS5_VABI sceCustomMusicPthreadAttrGet(Pthread thread, PthreadAttr* attr) {
    return scePthreadAttrGet(thread, attr);
}

Pthread APS5_VABI sceCustomMusicPthreadSelf() {
    return scePthreadSelf();
}

int APS5_VABI sceCustomMusicSelect(int nfds, void* readfds, void* writefds, void* exceptfds, const void* timeout) {
    return select_nid_postfix(nfds, readfds, writefds, exceptfds, timeout);
}

}

extern "C" {

int APS5_VABI sceCustomMusicAudiodecClearContext(int32_t handle) {
    return sceAudiodecClearContext(handle);
}

int APS5_VABI sceCustomMusicAudiodecCpuDecode(const AudiodecCtrl* ctrl, const AudiodecCpuMemory* memory, std::uint32_t type) {
    return sceAudiodecCpuDecode(ctrl, memory, type);
}

int APS5_VABI sceCustomMusicAudiodecCreateDecoder(AudiodecCtrl* ctrl, uint32_t codecType) {
    return sceAudiodecCreateDecoder(ctrl, codecType);
}

int APS5_VABI sceCustomMusicAudiodecDecode(int32_t handle, AudiodecCtrl* ctrl) {
    return sceAudiodecDecode(handle, ctrl);
}

int APS5_VABI sceCustomMusicAudiodecDeleteDecoder(int32_t handle) {
    return sceAudiodecDeleteDecoder(handle);
}

int APS5_VABI sceCustomMusicFileClose(int d) {
    return sceKernelClose(d);
}

std::int64_t APS5_VABI sceCustomMusicFileLseek(int d, std::int64_t offset, int whence) {
    return sceKernelLseek(d, offset, whence);
}

int APS5_VABI sceCustomMusicFileOpenRead(const char* path, int, std::uint16_t) {
    return sceKernelOpen(path, 0, 0555);
}

std::int64_t APS5_VABI sceCustomMusicFileRead(int d, void* buf, std::size_t nbytes) {
    return sceKernelRead(d, buf, nbytes);
}

int APS5_VABI sceCustomMusicKernelClockGetres(KernelClockid clockId, KernelTimespec* tp) {
    return sceKernelClockGetres(clockId, tp);
}

int APS5_VABI sceCustomMusicKernelClockGettime(KernelClockid clockId, KernelTimespec* tp) {
    return sceKernelClockGettime(clockId, tp);
}

std::uint64_t APS5_VABI sceCustomMusicKernelGetProcessTime() {
    return sceKernelGetProcessTime();
}

std::uint64_t APS5_VABI sceCustomMusicKernelGetProcessTimeCounter() {
    return sceKernelGetProcessTimeCounter();
}

std::uint64_t APS5_VABI sceCustomMusicKernelGetProcessTimeCounterFrequency() {
    return sceKernelGetProcessTimeCounterFrequency();
}

int APS5_VABI sceCustomMusicKernelGettimeofday(KernelTimeval* tp) {
    return sceKernelGettimeofday(tp);
}

int APS5_VABI sceCustomMusicKernelNanosleep(const KernelTimespec* rqtp, KernelTimespec* rmtp) {
    return sceKernelNanosleep(rqtp, rmtp);
}

int APS5_VABI sceCustomMusicNetAccept(int s, void* addr, uint32_t* addrlen) {
    return sceNetAccept(s, addr, addrlen);
}

int APS5_VABI sceCustomMusicNetBind(int s, const void* addr, uint32_t addrlen) {
    return sceNetBind_nid_postfix(s, addr, addrlen);
}

int APS5_VABI sceCustomMusicNetConnect(int s, const void* addr, uint32_t addrlen) {
    return sceNetConnect(s, addr, addrlen);
}

int APS5_VABI sceCustomMusicNetCtlGetInfo(int code, NetCtlInfo* info) {
    return sceNetCtlGetInfo(code, info);
}

int APS5_VABI sceCustomMusicNetCtlInit() {
    return sceNetCtlInit();
}

void APS5_VABI sceCustomMusicNetCtlTerm() {
    sceNetCtlTerm();
}

int APS5_VABI sceCustomMusicNetEpollAbort(int eid, int flags) {
    return sceNetEpollAbort(eid, flags);
}

int APS5_VABI sceCustomMusicNetEpollControl(int eid, int op, int id, const NetEpollEvent* event) {
    return sceNetEpollControl(eid, op, id, event);
}

int APS5_VABI sceCustomMusicNetEpollCreate(const char* name, int flags) {
    return sceNetEpollCreate(name, flags);
}

int APS5_VABI sceCustomMusicNetEpollDestroy(int eid) {
    return sceNetEpollDestroy(eid);
}

int APS5_VABI sceCustomMusicNetEpollWait(int eid, NetEpollEvent* events, int maxevents, int timeout) {
    return sceNetEpollWait(eid, events, maxevents, timeout);
}

int* APS5_VABI sceCustomMusicNetErrnoLoc() {
    return sceNetErrnoLoc();
}

int APS5_VABI sceCustomMusicNetGetpeername(int s, void* addr, uint32_t* addrlen) {
    return sceNetGetpeername(s, addr, addrlen);
}

int APS5_VABI sceCustomMusicNetGetsockname(int s, void* addr, uint32_t* addrlen) {
    return sceNetGetsockname(s, addr, addrlen);
}

int APS5_VABI sceCustomMusicNetInetPton(int af, const char* src, void* dst) {
    return sceNetInetPton(af, src, dst);
}

int APS5_VABI sceCustomMusicNetListen(int s, int backlog) {
    return sceNetListen(s, backlog);
}

int APS5_VABI sceCustomMusicNetPoolCreate(const char* name, int size, int flags) {
    return sceNetPoolCreate(name, size, flags);
}

int APS5_VABI sceCustomMusicNetPoolDestroy(int memid) {
    return sceNetPoolDestroy(memid);
}

std::int64_t APS5_VABI sceCustomMusicNetRecv(int s, void* buf, size_t len, int flags) {
    return sceNetRecv(s, buf, len, flags);
}

int APS5_VABI sceCustomMusicNetResolverAbort(int rid, int flags) {
    return sceNetResolverAbort(rid, flags);
}

int APS5_VABI sceCustomMusicNetResolverCreate(const char* name, int memid, int flags) {
    return sceNetResolverCreate(name, memid, flags);
}

int APS5_VABI sceCustomMusicNetResolverDestroy(int rid) {
    return sceNetResolverDestroy(rid);
}

int APS5_VABI sceCustomMusicNetResolverGetError(int rid, int* status) {
    return sceNetResolverGetError(rid, status);
}

int APS5_VABI sceCustomMusicNetResolverStartAton(int rid, const void* addr, char* hostname, int len, int timeout, int retry, int flags) {
    return sceNetResolverStartAton(rid, addr, hostname, len, timeout, retry, flags);
}

int APS5_VABI sceCustomMusicNetResolverStartAton6(int rid, const void* addr, char* hostname, int len, int timeout, int retry, int flags) {
    return sceNetResolverStartAton6(rid, addr, hostname, len, timeout, retry, flags);
}

int APS5_VABI sceCustomMusicNetResolverStartNtoa(int rid, const char* hostname, void* addr, int timeout, int retry, int flags) {
    return sceNetResolverStartNtoa(rid, hostname, addr, timeout, retry, flags);
}

int APS5_VABI sceCustomMusicNetResolverStartNtoa6(int rid, const char* hostname, void* addr, int timeout, int retry, int flags) {
    return sceNetResolverStartNtoa6(rid, hostname, addr, timeout, retry, flags);
}

std::int64_t APS5_VABI sceCustomMusicNetSend(int s, const void* buf, size_t len, int flags) {
    return sceNetSend(s, buf, len, flags);
}

int APS5_VABI sceCustomMusicNetSetsockopt(int s, int level, int optname, const void* optval, uint32_t optlen) {
    return sceNetSetsockopt(s, level, optname, optval, optlen);
}

int APS5_VABI sceCustomMusicNetSocketClose(int s) {
    return sceNetSocketClose(s);
}

int APS5_VABI sceCustomMusicNetSocket(const char* name, int family, int type, int protocol) {
    return sceNetSocket(name, family, type, protocol);
}

int APS5_VABI sceCustomMusicPthreadAttrDestroy(PthreadAttr* attr) {
    return scePthreadAttrDestroy(attr);
}

int APS5_VABI sceCustomMusicPthreadAttrInit(PthreadAttr* attr) {
    return scePthreadAttrInit(attr);
}

int APS5_VABI sceCustomMusicPthreadAttrSetinheritsched(PthreadAttr* attr, int inheritSched) {
    return scePthreadAttrSetinheritsched(attr, inheritSched);
}

int APS5_VABI sceCustomMusicPthreadAttrSetschedparam(PthreadAttr* attr, const KernelSchedParam* param) {
    return scePthreadAttrSetschedparam(attr, param);
}

int APS5_VABI sceCustomMusicPthreadAttrSetschedpolicy(PthreadAttr* attr, int policy) {
    return scePthreadAttrSetschedpolicy(attr, policy);
}

int APS5_VABI sceCustomMusicPthreadAttrSetstacksize(PthreadAttr* attr, std::size_t stacksize) {
    return scePthreadAttrSetstacksize(attr, stacksize);
}

int APS5_VABI sceCustomMusicPthreadCondDestroy(PthreadCond* cond) {
    return scePthreadCondDestroy(cond);
}

int APS5_VABI sceCustomMusicPthreadCondInit(PthreadCond* cond, const PthreadCondattr* attr, const char* name) {
    return scePthreadCondInit(cond, attr, name);
}

int APS5_VABI sceCustomMusicPthreadCondSignal(PthreadCond* cond) {
    return scePthreadCondSignal(cond);
}

int APS5_VABI sceCustomMusicPthreadCondWait(PthreadCond* cond, PthreadMutex* mutex) {
    return scePthreadCondWait(cond, mutex);
}

int APS5_VABI sceCustomMusicPthreadCondattrDestroy(PthreadCondattr* attr) {
    return scePthreadCondattrDestroy(attr);
}

int APS5_VABI sceCustomMusicPthreadCondattrInit(PthreadCondattr* attr) {
    return scePthreadCondattrInit(attr);
}

int APS5_VABI sceCustomMusicPthreadCreate(Pthread* thread, const PthreadAttr* attr, PthreadEntry entry, void* arg, const char* name) {
    return scePthreadCreate(thread, attr, entry, arg, name);
}

int APS5_VABI sceCustomMusicPthreadDetach(Pthread thread) {
    return scePthreadDetach(thread);
}

void APS5_VABI sceCustomMusicPthreadExit(void* retval) {
    scePthreadExit(retval);
    std::abort();
}

int APS5_VABI sceCustomMusicPthreadJoin(Pthread thread, void** retval) {
    return scePthreadJoin(thread, retval);
}

int APS5_VABI sceCustomMusicPthreadMutexDestroy(PthreadMutex* mutex) {
    return scePthreadMutexDestroy(mutex);
}

int APS5_VABI sceCustomMusicPthreadMutexInit(PthreadMutex* mutex, const PthreadMutexattr* attr, const char* name) {
    return scePthreadMutexInit(mutex, attr, name);
}

int APS5_VABI sceCustomMusicPthreadMutexLock(PthreadMutex* mutex) {
    return scePthreadMutexLock(mutex);
}

int APS5_VABI sceCustomMusicPthreadMutexTimedlock(PthreadMutex* mutex, KernelUseconds usec) {
    if (mutex && !MutexSlotReadable(mutex)) {
        return SCE_KERNEL_ERROR_EFAULT;
    }
    return scePthreadMutexTimedlock(mutex, usec);
}

int APS5_VABI sceCustomMusicPthreadMutexTrylock(PthreadMutex* mutex) {
    if (mutex && !MutexSlotReadable(mutex)) {
        return SCE_KERNEL_ERROR_EFAULT;
    }
    return scePthreadMutexTrylock(mutex);
}

int APS5_VABI sceCustomMusicPthreadMutexUnlock(PthreadMutex* mutex) {
    if (mutex && !MutexSlotReadable(mutex)) {
        return SCE_KERNEL_ERROR_EFAULT;
    }
    return scePthreadMutexUnlock(mutex);
}

int APS5_VABI sceCustomMusicPthreadMutexattrDestroy(PthreadMutexattr* attr) {
    return scePthreadMutexattrDestroy(attr);
}

int APS5_VABI sceCustomMusicPthreadMutexattrInit(PthreadMutexattr* attr) {
    return scePthreadMutexattrInit(attr);
}

int APS5_VABI sceCustomMusicPthreadMutexattrSetprioceiling(PthreadMutexattr* attr, int prioceiling) {
    return scePthreadMutexattrSetprioceiling(attr, prioceiling);
}

int APS5_VABI sceCustomMusicPthreadMutexattrSetprotocol(PthreadMutexattr* attr, int protocol) {
    return scePthreadMutexattrSetprotocol(attr, protocol);
}

int APS5_VABI sceCustomMusicPthreadMutexattrSettype(PthreadMutexattr* attr, int type) {
    return scePthreadMutexattrSettype(attr, type);
}

int APS5_VABI sceCustomMusicPthreadSemDestroy(PthreadSem* sem) {
    return scePthreadSemDestroy(sem);
}

int APS5_VABI sceCustomMusicPthreadSemInit(PthreadSem* sem, int flag, unsigned int value, const char* name) {
    return scePthreadSemInit(sem, flag, value, name);
}

int APS5_VABI sceCustomMusicPthreadSemPost(PthreadSem* sem) {
    return scePthreadSemPost(sem);
}

int APS5_VABI sceCustomMusicPthreadSemTimedwait(PthreadSem* sem, KernelUseconds usec) {
    return scePthreadSemTimedwait(sem, usec);
}

int APS5_VABI sceCustomMusicPthreadSemTrywait(PthreadSem* sem) {
    return scePthreadSemTrywait(sem);
}

int APS5_VABI sceCustomMusicPthreadSemWait(PthreadSem* sem) {
    return scePthreadSemWait(sem);
}

int APS5_VABI sceCustomMusicPthreadSetprio(Pthread thread, int prio) {
    const int error = scePthreadSetprio(
        thread, static_cast<int>(static_cast<std::uint32_t>(prio) + 254u));
    return error < 0 ? error : 0;
}

void APS5_VABI sceCustomMusicPthreadYield() {
    scePthreadYield();
}

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_1auNQHxva3I_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("1auNQHxva3I", libSceCustomMusicSysCallWrapperUnknown_1auNQHxva3I_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_2yE7PehS6iI_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("2yE7PehS6iI", libSceCustomMusicSysCallWrapperUnknown_2yE7PehS6iI_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_5I2IqwB0Hes_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("5I2IqwB0Hes", libSceCustomMusicSysCallWrapperUnknown_5I2IqwB0Hes_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_CQv51NIK3i4_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("CQv51NIK3i4", libSceCustomMusicSysCallWrapperUnknown_CQv51NIK3i4_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_EaC0JWOBvy4_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("EaC0JWOBvy4", libSceCustomMusicSysCallWrapperUnknown_EaC0JWOBvy4_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_HNx_minus_bHhat18_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("HNx-bHhat18", libSceCustomMusicSysCallWrapperUnknown_HNx_minus_bHhat18_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_Kxq7i4lQjGg_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Kxq7i4lQjGg", libSceCustomMusicSysCallWrapperUnknown_Kxq7i4lQjGg_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_VTS_plus_zlRk_minus_wo_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("VTS+zlRk-wo", libSceCustomMusicSysCallWrapperUnknown_VTS_plus_zlRk_minus_wo_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_Xkm5tRxA0UQ_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Xkm5tRxA0UQ", libSceCustomMusicSysCallWrapperUnknown_Xkm5tRxA0UQ_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_Y3l3L6A4OYE_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Y3l3L6A4OYE", libSceCustomMusicSysCallWrapperUnknown_Y3l3L6A4OYE_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_ZiO9aSV1ZKc_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("ZiO9aSV1ZKc", libSceCustomMusicSysCallWrapperUnknown_ZiO9aSV1ZKc_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_eTHTXNt0B2k_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("eTHTXNt0B2k", libSceCustomMusicSysCallWrapperUnknown_eTHTXNt0B2k_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_fsQhNY_plus_RJf8_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("fsQhNY+RJf8", libSceCustomMusicSysCallWrapperUnknown_fsQhNY_plus_RJf8_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_hd0MG4ZvfRA_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("hd0MG4ZvfRA", libSceCustomMusicSysCallWrapperUnknown_hd0MG4ZvfRA_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_jETJjJLQtas_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("jETJjJLQtas", libSceCustomMusicSysCallWrapperUnknown_jETJjJLQtas_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_lgRL6Oblmyg_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("lgRL6Oblmyg", libSceCustomMusicSysCallWrapperUnknown_lgRL6Oblmyg_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_sak_plus_IpFmBkk_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("sak+IpFmBkk", libSceCustomMusicSysCallWrapperUnknown_sak_plus_IpFmBkk_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_yM_minus_etuyf_minus_2M_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("yM-etuyf-2M", libSceCustomMusicSysCallWrapperUnknown_yM_minus_etuyf_minus_2M_nid_no_patch);

int APS5_VABI libSceCustomMusicSysCallWrapperUnknown_zUgaEYLIysQ_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("zUgaEYLIysQ", libSceCustomMusicSysCallWrapperUnknown_zUgaEYLIysQ_nid_no_patch);

}
