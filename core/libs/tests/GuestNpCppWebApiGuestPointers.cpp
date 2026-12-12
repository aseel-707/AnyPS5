#include "prx/libSceNpCppWebApi/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "libSceNpCppWebApi guest pointer check failed: %s\n", message);
        std::abort();
    }
}

template <typename Call>
bool Faults(Call call) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        return std::strstr(error.what(), "faults on") != nullptr;
    }
    return false;
}

std::size_t PageBytes() {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwPageSize;
#else
    const long size = sysconf(_SC_PAGESIZE);
    Require(size > 0, "sysconf page size");
    return static_cast<std::size_t>(size);
#endif
}

struct GuardedRegion {
    unsigned char* base = nullptr;
    std::size_t pageSize = 0;

    GuardedRegion() : pageSize(PageBytes()) {
#ifdef _WIN32
        base = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, pageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Require(base != nullptr, "VirtualAlloc guarded region");
        std::memset(base, 0, pageSize * 2);
        DWORD previous = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &previous) != 0, "VirtualProtect guard page");
#else
        void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "mmap guarded region");
        base = static_cast<unsigned char*>(mapped);
        std::memset(base, 0, pageSize * 2);
        Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0, "mprotect guard page");
#endif
    }

    ~GuardedRegion() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 2);
#endif
    }

    unsigned char* GuardPage() const { return base + pageSize; }

    unsigned char* Crossing(std::size_t bytesBeforeGuard) const { return base + pageSize - bytesBeforeGuard; }
};

struct ProtectedPage {
    unsigned char* base = nullptr;
    std::size_t pageSize = 0;

    ProtectedPage(const void* initial, std::size_t initialSize, bool readable) : pageSize(PageBytes()) {
#ifdef _WIN32
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Require(base != nullptr, "VirtualAlloc protected page");
        std::memset(base, 0, pageSize);
        if (initial != nullptr && initialSize != 0) std::memcpy(base, initial, initialSize);
        DWORD previous = 0;
        Require(VirtualProtect(base, pageSize, readable ? PAGE_READONLY : PAGE_NOACCESS, &previous) != 0,
                "VirtualProtect protected page");
#else
        void* mapped = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "mmap protected page");
        base = static_cast<unsigned char*>(mapped);
        std::memset(base, 0, pageSize);
        if (initial != nullptr && initialSize != 0) std::memcpy(base, initial, initialSize);
        Require(mprotect(base, pageSize, readable ? PROT_READ : PROT_NONE) == 0, "mprotect protected page");
#endif
    }

    ~ProtectedPage() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize);
#endif
    }

    void SetWritable(bool writable) {
#ifdef _WIN32
        DWORD previous = 0;
        Require(VirtualProtect(base, pageSize, writable ? PAGE_READWRITE : PAGE_READONLY, &previous) != 0,
                "VirtualProtect SetWritable");
#else
        Require(mprotect(base, pageSize, writable ? (PROT_READ | PROT_WRITE) : PROT_READ) == 0,
                "mprotect SetWritable");
#endif
    }
};

void APS5_VABI NoopDeleter(void*) {}

}

int main() {
    GuardedRegion guarded{};
    ProtectedPage unreadable(nullptr, 0, false);

    alignas(16) std::array<std::uint8_t, 64> initParams{};
    Require(_ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(initParams.data()) == 0, "InitParams::C1 valid");

    uint64_t libContext = 0;
    Require(_ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(&libContext) == 0, "LibContext::C1 valid");
    Require(_ZN3sce2Np9CppWebApi6Common10initializeERKNS2_10InitParamsERNS2_10LibContextE(initParams.data(), &libContext) == 0,
            "Common::initialize valid");
    Require(libContext != 0, "LibContext handle non-zero");

    ProtectedPage readOnlyContext(&libContext, sizeof(libContext), true);

    errno = 1357;

    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(nullptr); }), "InitParams::C1 null");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(unreadable.base); }), "InitParams::C1 unmapped");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(guarded.Crossing(8)); }), "InitParams::C1 crossing");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(readOnlyContext.base); }), "InitParams::C1 read-only");

    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(nullptr); }), "LibContext::C1 null");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(reinterpret_cast<uint64_t*>(unreadable.base)); }),
            "LibContext::C1 unmapped");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(reinterpret_cast<uint64_t*>(guarded.Crossing(4))); }),
            "LibContext::C1 crossing");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(reinterpret_cast<uint64_t*>(readOnlyContext.base)); }),
            "LibContext::C1 read-only");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common10initializeERKNS2_10InitParamsERNS2_10LibContextE(
                    initParams.data(), reinterpret_cast<uint64_t*>(readOnlyContext.base));
            }),
            "Common::initialize read-only context");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common9terminateERNS2_10LibContextE(reinterpret_cast<uint64_t*>(readOnlyContext.base));
            }),
            "Common::terminate read-only context");
    Require(errno == 1357, "errno preserved after LibContext faults");

    CommonString validString{};
    _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&validString, &libContext);
    Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&validString, "hello") == 0, "String::copyFrom valid");
    Require(_ZN3sce2Np9CppWebApi6Common6String6appendEPKc(&validString, "_world") == 0, "String::append valid");
    Require(std::strcmp(_ZNK3sce2Np9CppWebApi6Common6String5c_strEv(&validString), "hello_world") == 0, "String::c_str valid");
    Require(_ZNK3sce2Np9CppWebApi6Common6String5emptyEv(&validString) == 0, "String::empty valid");
    Require(_ZN3sce2Np9CppWebApi6Common6StringeqEPKc(&validString, "hello_world") == 1, "String::eq valid");

    ProtectedPage readOnlyString(&validString, sizeof(validString), true);
    std::memcpy(guarded.Crossing(4), "hell", 4);

    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common6StringC1Ev(nullptr); }), "String::C1 null");
    Require(Faults([&] { _ZN3sce2Np9CppWebApi6Common6StringC1Ev(reinterpret_cast<CommonString*>(readOnlyString.base)); }),
            "String::C1 read-only");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6String4sizeEv(nullptr); }), "String::size null");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6String4sizeEv(reinterpret_cast<const CommonString*>(unreadable.base)); }),
            "String::size unmapped");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6String4sizeEv(reinterpret_cast<const CommonString*>(guarded.Crossing(8))); }),
            "String::size crossing");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6String5c_strEv(reinterpret_cast<const CommonString*>(unreadable.base)); }),
            "String::c_str unmapped");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6String5emptyEv(reinterpret_cast<const CommonString*>(unreadable.base)); }),
            "String::empty unmapped");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(
                    reinterpret_cast<CommonString*>(readOnlyString.base), "test");
            }),
            "String::copyFrom read-only self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&validString, reinterpret_cast<const char*>(guarded.Crossing(4)));
            }),
            "String::copyFrom crossing text");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String6appendEPKc(
                    reinterpret_cast<CommonString*>(readOnlyString.base), "more");
            }),
            "String::append read-only self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String6appendEPKc(&validString, reinterpret_cast<const char*>(guarded.Crossing(4)));
            }),
            "String::append crossing text");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6StringeqEPKc(&validString, reinterpret_cast<const char*>(guarded.Crossing(4)));
            }),
            "String::eq crossing text");
    Require(std::strcmp(_ZNK3sce2Np9CppWebApi6Common6String5c_strEv(&validString), "hello_world") == 0,
            "String preserved after faulted copyFrom/append");
    Require(errno == 1357, "errno preserved after String faults");

    CommonBinary validBinary{};
    _ZN3sce2Np9CppWebApi6Common6BinaryC1EPNS2_10LibContextE(&validBinary, &libContext);
    ProtectedPage readOnlyBinary(&validBinary, sizeof(validBinary), true);
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6BinaryC1EPNS2_10LibContextE(
                    reinterpret_cast<CommonBinary*>(readOnlyBinary.base), &libContext);
            }),
            "Binary::C1 read-only");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6Binary4sizeEv(reinterpret_cast<const CommonBinary*>(unreadable.base)); }),
            "Binary::size unmapped");
    Require(Faults([&] { _ZNK3sce2Np9CppWebApi6Common6Binary9getBinaryEv(reinterpret_cast<const CommonBinary*>(guarded.Crossing(8))); }),
            "Binary::getBinary crossing");

    CommonResponseHeaderBase header{};
    _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseC1Ev(&header);
    ProtectedPage readOnlyHeader(&header, sizeof(header), true);
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseC1Ev(
                    reinterpret_cast<CommonResponseHeaderBase*>(readOnlyHeader.base));
            }),
            "ResponseHeaderBase::C1 read-only");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBase14getHeaderValueEPKcRNS2_12IntrusivePtrINS2_6StringEEE(
                    reinterpret_cast<const CommonResponseHeaderBase*>(unreadable.base), "X-Test", nullptr);
            }),
            "ResponseHeaderBase::getHeaderValue unmapped");

    CommonIterator iterA{0, &validString};
    CommonIterator iterB{0, &validString};
    ProtectedPage readOnlyIter(&iterA, sizeof(iterA), true);
    Require(!_ZNK3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEneERKS5_(&iterA, &iterB), "Iterator::ne equal");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEppEv(reinterpret_cast<CommonIterator*>(readOnlyIter.base));
            }),
            "Iterator::pp read-only");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEneERKS5_(
                    &iterA, reinterpret_cast<const CommonIterator*>(unreadable.base));
            }),
            "Iterator::ne unmapped");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEdeEv(
                    reinterpret_cast<const CommonIterator*>(guarded.Crossing(4)));
            }),
            "Iterator::de crossing");

    std::array<void*, 2> txWithReadOnlyBody{&libContext, readOnlyHeader.base};
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(
                    unreadable.base, nullptr);
            }),
            "TransactionBase::setResponseInformationOption unmapped self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(
                    txWithReadOnlyBody.data(), &libContext);
            }),
            "TransactionBase::setResponseInformationOption read-only body");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERSB_(
                    unreadable.base, nullptr);
            }),
            "Transaction::getResponse unmapped");

    alignas(16) std::array<std::uint8_t, 16> containerParam{};
    Require(_ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainerC1Ev(containerParam.data()) == 0,
            "ParameterToGetContainer::C1 valid");
    ProtectedPage readOnlyParam(containerParam.data(), containerParam.size(), true);
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer10initializeEPNS1_6Common10LibContextE(
                    readOnlyParam.base, &libContext);
            }),
            "ParameterToGetContainer::initialize read-only self");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer13isInitializedEv(unreadable.base);
            }),
            "ParameterToGetContainer::isInitialized unmapped");
    Require(_ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer10initializeEPNS1_6Common10LibContextE(
                containerParam.data(), &libContext) == 0,
            "ParameterToGetContainer::initialize valid");
    Require(_ZNK3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer13isInitializedEv(containerParam.data()),
            "ParameterToGetContainer::isInitialized true");
    Require(_ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer9terminateEv(containerParam.data()) == 0,
            "ParameterToGetContainer::terminate valid");

    alignas(16) std::array<std::uint8_t, 0x100> profile{};
    Require(_ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfileC1EPNS1_6Common10LibContextE(profile.data(), &libContext) == 0,
            "BasicProfile::C1 valid");
    ProtectedPage readOnlyProfile(profile.data(), profile.size(), true);
    std::array<std::uint8_t, 0x14> onlineId{};
    onlineId[0] = 'P';
    onlineId[1] = '5';
    Require(_ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile11setOnlineIdERK13SceNpOnlineId(profile.data(), onlineId.data()) == 0,
            "BasicProfile::setOnlineId valid");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile11setOnlineIdERK13SceNpOnlineId(
                    readOnlyProfile.base, onlineId.data());
            }),
            "BasicProfile::setOnlineId read-only self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile11setOnlineIdERK13SceNpOnlineId(
                    profile.data(), guarded.Crossing(8));
            }),
            "BasicProfile::setOnlineId crossing input");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile11getOnlineIdEv(
                    readOnlyProfile.base, profile.data());
            }),
            "BasicProfile::getOnlineId read-only out");
    bool verified = true;
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile23setIsOfficiallyVerifiedERKb(
                    readOnlyProfile.base, &verified);
            }),
            "BasicProfile::setIsOfficiallyVerified read-only self");

    alignas(16) std::array<std::uint8_t, 0x40> presence{};
    Require(_ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresenceC1EPNS1_6Common10LibContextE(presence.data(), &libContext) == 0,
            "BasicPresence::C1 valid");
    ProtectedPage readOnlyPresence(presence.data(), presence.size(), true);
    std::uint64_t accountId = 42;
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresence12setAccountIdERKm(
                    readOnlyPresence.base, &accountId);
            }),
            "BasicPresence::setAccountId read-only self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresence12setAccountIdERKm(
                    presence.data(), reinterpret_cast<const std::uint64_t*>(guarded.Crossing(4)));
            }),
            "BasicPresence::setAccountId crossing input");

    IntrusivePtr addedPlayer{};
    ProtectedPage readOnlyPtr(&addedPlayer, sizeof(addedPlayer), true);
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(
                    &libContext, "player1", 1, reinterpret_cast<IntrusivePtr*>(readOnlyPtr.base));
            }),
            "AddedPlayerFactory::create read-only out");
    Require(_ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(
                &libContext, "player1", 1, &addedPlayer) == 0,
            "AddedPlayerFactory::create valid");
    Require(addedPlayer.object != nullptr, "AddedPlayerFactory::create object non-null");
    _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(&addedPlayer);

    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEE5resetEPS6_(
                    reinterpret_cast<IntrusivePtr*>(readOnlyPtr.base), unreadable.base);
            }),
            "IntrusivePtr::reset read-only self");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEE5resetEPS6_(
                    &addedPlayer, unreadable.base);
            }),
            "IntrusivePtr::reset unmapped object");

    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead11getPlatformEv(unreadable.base);
            }),
            "PlayerForRead::getPlatform unmapped");
    Require(Faults([&] {
                _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead11getPlatformEv(guarded.Crossing(0x32));
            }),
            "PlayerForRead::getPlatform crossing");

    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String21intrusive_ptr_add_refEPS3_(
                    reinterpret_cast<CommonString*>(guarded.base + 1));
            }),
            "String::intrusive_ptr_add_ref misaligned");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6String21intrusive_ptr_sub_refEPS3_(
                    reinterpret_cast<CommonString*>(guarded.base + 1));
            }),
            "String::intrusive_ptr_sub_ref misaligned");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6Binary21intrusive_ptr_add_refEPS3_(
                    reinterpret_cast<CommonBinary*>(guarded.base + 1));
            }),
            "Binary::intrusive_ptr_add_ref misaligned");
    Require(Faults([&] {
                _ZN3sce2Np9CppWebApi6Common6Binary21intrusive_ptr_sub_refEPS3_(
                    reinterpret_cast<CommonBinary*>(guarded.base + 1));
            }),
            "Binary::intrusive_ptr_sub_ref misaligned");

    {
        std::array<std::uint8_t, 64> dummyRefObj{};
        std::int32_t initialRef = 1;
        std::memcpy(dummyRefObj.data(), &initialRef, sizeof(initialRef));
        ProtectedPage readOnlyRefObj(dummyRefObj.data(), dummyRefObj.size(), true);
        IntrusivePtr sourceReadOnlyRef{readOnlyRefObj.base, nullptr, &libContext};
        IntrusivePtr destCopy{reinterpret_cast<void*>(0x1234), nullptr, nullptr};
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEEC1ERS7_(
                        &destCopy, &sourceReadOnlyRef);
                }),
                "CopyIntrusivePtr read-only refcount faults");
        Require(destCopy.object == reinterpret_cast<void*>(0x1234),
                "CopyIntrusivePtr does not publish destination on refcount fault");
    }

    {
        IntrusivePtr playerForRelease{};
        Require(_ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(
                    &libContext, "ro_release", 1, &playerForRelease) == 0,
                "AddedPlayerFactory::create for read-only release");
        ProtectedPage readOnlyHandle(&playerForRelease, sizeof(playerForRelease), true);
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(
                        reinterpret_cast<IntrusivePtr*>(readOnlyHandle.base));
                }),
                "ReleaseIntrusivePtr read-only handle faults before decrement");
        std::int32_t refAfterFault = 0;
        std::memcpy(&refAfterFault, playerForRelease.object, sizeof(refAfterFault));
        Require(refAfterFault == 1, "ReleaseIntrusivePtr preserves refcount on read-only handle fault");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(&playerForRelease);
        Require(playerForRelease.object == nullptr, "ReleaseIntrusivePtr clears writable handle");

        IntrusivePtr emptyHandle{};
        ProtectedPage readOnlyEmptyHandle(&emptyHandle, sizeof(emptyHandle), true);
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(
            reinterpret_cast<IntrusivePtr*>(readOnlyEmptyHandle.base));
    }

    {
        CommonString refString{};
        _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&refString, &libContext);
        refString.referenceCount = 7;
        Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&refString, "alpha") == 0, "String::copyFrom preserves refcount");
        Require(refString.referenceCount == 7, "String refcount preserved after copyFrom");
        Require(_ZN3sce2Np9CppWebApi6Common6String6appendEPKc(&refString, "_beta") == 0, "String::append preserves refcount");
        Require(refString.referenceCount == 7, "String refcount preserved after append");
        Require(_ZNK3sce2Np9CppWebApi6Common6String4sizeEv(&refString) == 10, "String::size after append");
        Require(_ZNK3sce2Np9CppWebApi6Common6String6lengthEv(&refString) == 10, "String::length after append");
        _ZN3sce2Np9CppWebApi6Common6String10setContextEPNS2_10LibContextE(&refString, &libContext);
        Require(refString.referenceCount == 7, "String refcount preserved after setContext");
        _ZN3sce2Np9CppWebApi6Common6String5clearEv(&refString);
        Require(refString.referenceCount == 7, "String refcount preserved after clear");

        CommonString nearLimit{};
        _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&nearLimit, &libContext);
        Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&nearLimit, "x") == 0, "String nearLimit init");
        nearLimit.bufferSize = std::numeric_limits<std::uint64_t>::max();
        char* const savedBuffer = nearLimit.buffer;
        const std::uint64_t savedBufferSize = nearLimit.bufferSize;
        Require(_ZN3sce2Np9CppWebApi6Common6String6appendEPKc(&nearLimit, "y") == static_cast<int>(0x80553504),
                "String::append rejects overflow past SIZE_MAX");
        Require(nearLimit.buffer == savedBuffer && nearLimit.bufferSize == savedBufferSize,
                "String::append preserves buffer and bufferSize on rejected append");
        nearLimit.bufferSize = 2;
        Require(_ZNK3sce2Np9CppWebApi6Common6String4sizeEv(&nearLimit) == 1, "String::size intact after rejected append");
        _ZN3sce2Np9CppWebApi6Common6String5clearEv(&nearLimit);

        CommonBinary refBinary{};
        _ZN3sce2Np9CppWebApi6Common6BinaryC1EPNS2_10LibContextE(&refBinary, &libContext);
        refBinary.referenceCount = 9;
        const std::array<std::uint8_t, 4> bytes{1, 2, 3, 4};
        Require(_ZN3sce2Np9CppWebApi6Common6Binary9setBinaryEPKvm(&refBinary, bytes.data(), bytes.size()) == 0,
                "Binary::setBinary preserves refcount");
        Require(refBinary.referenceCount == 9, "Binary refcount preserved after setBinary");
        Require(_ZN3sce2Np9CppWebApi6Common6Binary12appendBinaryEPKvm(&refBinary, bytes.data(), bytes.size()) == 0,
                "Binary::appendBinary preserves refcount");
        Require(refBinary.referenceCount == 9, "Binary refcount preserved after appendBinary");
        _ZN3sce2Np9CppWebApi6Common6Binary5clearEv(&refBinary);
        Require(refBinary.referenceCount == 9, "Binary refcount preserved after clear");
    }

    {
        unsigned char* crossingVec = guarded.Crossing(0x38);
        std::memset(crossingVec, 0xAB, sizeof(IntrusivePtr));
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEEC1EPNS2_10LibContextE(
                        reinterpret_cast<IntrusivePtr*>(crossingVec), &libContext);
                }),
                "Vector<String>::C1 faults when +0x38 is on guard page");
        for (std::size_t i = 0; i < sizeof(IntrusivePtr); ++i) {
            Require(crossingVec[i] == 0xAB, "Vector<String>::C1 does not mutate handle before +0x38 check");
        }
        unsigned char* misalignedVec = guarded.base + 1;
        std::memset(misalignedVec, 0xCD, sizeof(IntrusivePtr));
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEEC1EPNS2_10LibContextE(
                        reinterpret_cast<IntrusivePtr*>(misalignedVec), &libContext);
                }),
                "Vector<String>::C1 faults on misaligned +0x38");
        for (std::size_t i = 0; i < sizeof(IntrusivePtr); ++i) {
            Require(misalignedVec[i] == 0xCD, "Vector<String>::C1 does not mutate handle on misaligned self");
        }
    }

    {
        IntrusivePtr existingPlayer{};
        Require(_ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(
                    &libContext, "keeper", 1, &existingPlayer) == 0,
                "AddedPlayerFactory::create initial valid");
        void* const originalObject = existingPlayer.object;
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(
                        &libContext, reinterpret_cast<const char*>(guarded.Crossing(4)), 1, &existingPlayer);
                }),
                "AddedPlayerFactory::create crossing name faults");
        Require(existingPlayer.object == originalObject, "AddedPlayerFactory preserves out on init fault");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(&existingPlayer);
    }

    {
        struct FakeEmptyVectorBody {
            std::uint64_t magic;
            void* libContext;
            std::uint8_t reserved[0x20];
            std::int32_t referenceCount;
            std::int32_t elementKind;
            void* elements;
            std::uint64_t size;
            std::uint64_t capacity;
        };
        FakeEmptyVectorBody emptyBody{};
        emptyBody.magic = 0x434e507056656342ULL;
        emptyBody.libContext = &libContext;
        emptyBody.referenceCount = 1;
        emptyBody.elementKind = 1;
        emptyBody.elements = nullptr;
        emptyBody.size = 0;
        emptyBody.capacity = 0;
        unsigned char* edgeHandleMemory = guarded.Crossing(sizeof(IntrusivePtr));
        const IntrusivePtr edgeHandle{&emptyBody, nullptr, &libContext};
        std::memcpy(edgeHandleMemory, &edgeHandle, sizeof(edgeHandle));
        IntrusivePtr joinReq{};
        Require(_ZN3sce2Np9CppWebApi7Matches2V123JoinMatchRequestFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_11AddedPlayerEEEEEPNS9_INS3_16JoinMatchRequestEEE(
                    &libContext, reinterpret_cast<const IntrusivePtr*>(edgeHandleMemory), &joinReq) == 0,
                "CopyMatchesVector handles empty tagged host vector without reading past 24-byte handle");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEED1Ev(&joinReq);
    }

    {
        unsigned char* crossingPlayer = guarded.Crossing(88);
        std::memset(crossingPlayer, 0, 88);
        CommonString sentinelString{};
        sentinelString.buffer = reinterpret_cast<char*>(0x2468);
        sentinelString.bufferSize = 5;
        std::memcpy(crossingPlayer + 56, &sentinelString, sizeof(sentinelString));
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi7Matches2V111AddedPlayer13setPlayerNameEPKc(crossingPlayer, "alice");
                }),
                "AddedPlayer::setPlayerName faults when flag byte is on guard page");
        CommonString afterFault{};
        std::memcpy(&afterFault, crossingPlayer + 56, sizeof(afterFault));
        Require(afterFault.buffer == reinterpret_cast<char*>(0x2468) && afterFault.bufferSize == 5,
                "AddedPlayer::setPlayerName preserves string when flag byte faults");
    }

    {
        IntrusivePtr rankingBody{};
        Require(_ZN3sce2Np9CppWebApi12Leaderboards2V128GetRankingRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_21GetRankingRequestBodyEEE(
                    &libContext, &rankingBody) == 0,
                "GetRankingRequestBodyFactory::create valid");
        IntrusivePtr validUser{};
        Require(_ZN3sce2Np9CppWebApi12Leaderboards2V111UserFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_4UserEEE(
                    &libContext, &validUser) == 0,
                "UserFactory::create valid");
        std::array<std::uint8_t, 64> readOnlyUserBytes{};
        ProtectedPage readOnlyUserObj(readOnlyUserBytes.data(), readOnlyUserBytes.size(), true);
        std::array<IntrusivePtr, 2> rawUsers{
            validUser,
            IntrusivePtr{readOnlyUserObj.base, nullptr, &libContext},
        };
        struct RawRankingUserVector {
            IntrusivePtr inlineElement;
            IntrusivePtr* begin;
            IntrusivePtr* capacityEnd;
            IntrusivePtr* end;
            std::int32_t references;
            const void* context;
        };
        RawRankingUserVector badVec{};
        badVec.begin = rawUsers.data();
        badVec.end = rawUsers.data() + rawUsers.size();
        badVec.capacityEnd = badVec.end;
        badVec.context = &libContext;
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody8setUsersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_4UserEEEEE(
                        rankingBody.object, &badVec);
                }),
                "GetRankingRequestBody::setUsers faults cleanly on read-only second user");
        std::int32_t userRefAfterRollback = 0;
        std::memcpy(&userRefAfterRollback, validUser.object, sizeof(userRefAfterRollback));
        Require(userRefAfterRollback == 1,
                "GetRankingRequestBody::setUsers rollback releases only completed prefix");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V14UserEED1Ev(&validUser);
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V121GetRankingRequestBodyEED1Ev(&rankingBody);
    }

    {
        Require(Faults([&] {
                    _ZNK3sce2Np9CppWebApi12Leaderboards2V123RecordScoreResponseBody10getTmpRankEv(guarded.Crossing(0x30));
                }),
                "RecordScoreResponseBody::getTmpRank faults on guard page");
        Require(Faults([&] {
                    _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody11getSortModeEv(guarded.Crossing(0x6c));
                }),
                "GetBoardDefinitionResponseBody::getSortMode faults on guard page");
        Require(Faults([&] {
                    _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody13getUpdateModeEv(guarded.Crossing(0x74));
                }),
                "GetBoardDefinitionResponseBody::getUpdateMode faults on guard page");
    }

    {
        unsigned char* truncatedBody = guarded.Crossing(16);
        const std::uint64_t vectorMagic = 0x434e507056656342ULL;
        std::memcpy(truncatedBody, &vectorMagic, sizeof(vectorMagic));
        const IntrusivePtr truncatedHandle{truncatedBody, nullptr, &libContext};
        IntrusivePtr joinReq{};
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi7Matches2V123JoinMatchRequestFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_11AddedPlayerEEEEEPNS9_INS3_16JoinMatchRequestEEE(
                        &libContext, &truncatedHandle, &joinReq);
                }),
                "CopyMatchesVector faults on guard-page-crossing tagged VectorBody");
    }

    {
        std::int32_t oldRefInitial = 2;
        ProtectedPage readOnlyOldObject(&oldRefInitial, sizeof(oldRefInitial), true);
        alignas(8) std::int32_t newObjectRef = 1;
        IntrusivePtr dst{readOnlyOldObject.base, nullptr, &libContext};
        IntrusivePtr src{&newObjectRef, nullptr, &libContext};
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEaSERS7_(&dst, &src);
                }),
                "AssignIntrusivePtr faults when old object refcount is read-only");
        Require(dst.object == readOnlyOldObject.base, "AssignIntrusivePtr preserves old handle on old-refcount fault");
        Require(newObjectRef == 1, "AssignIntrusivePtr rolls back new refcount on old-refcount fault");
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEE5resetEPS6_(
                        &dst, &newObjectRef);
                }),
                "IntrusivePtr::reset faults when old object refcount is read-only");
        Require(dst.object == readOnlyOldObject.base, "IntrusivePtr::reset preserves old handle on old-refcount fault");
        Require(newObjectRef == 1, "IntrusivePtr::reset rolls back new refcount on old-refcount fault");
    }

    {
        struct TestVectorBody {
            std::uint64_t magic;
            void* libContext;
            std::uint8_t reserved[0x20];
            std::int32_t referenceCount;
            std::int32_t elementKind;
            void* elements;
            std::uint64_t size;
            std::uint64_t capacity;
        };
        alignas(8) std::int32_t firstElemRef = 1;
        std::int32_t secondElemRefInit = 1;
        ProtectedPage readOnlySecondElem(&secondElemRefInit, sizeof(secondElemRefInit), true);
        std::array<IntrusivePtr, 2> srcElems{
            IntrusivePtr{&firstElemRef, nullptr, &libContext},
            IntrusivePtr{readOnlySecondElem.base, nullptr, &libContext},
        };
        TestVectorBody srcBody{};
        srcBody.magic = 0x434e507056656342ULL;
        srcBody.libContext = &libContext;
        srcBody.referenceCount = 1;
        srcBody.elementKind = 1;
        srcBody.elements = srcElems.data();
        srcBody.size = srcElems.size();
        srcBody.capacity = srcElems.size();
        const IntrusivePtr srcVec{&srcBody, nullptr, &libContext};
        IntrusivePtr dstVec{nullptr, nullptr, &libContext};
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(
                        &dstVec, &srcVec);
                }),
                "HostVectorCopyFrom faults on read-only second element refcount");
        Require(firstElemRef == 1, "HostVectorCopyFrom rolls back first element refcount on later element fault");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEED1Ev(&dstVec);
    }

    {
        struct TestVectorBody {
            std::uint64_t magic;
            void* libContext;
            std::uint8_t reserved[0x20];
            std::int32_t referenceCount;
            std::int32_t elementKind;
            void* elements;
            std::uint64_t size;
            std::uint64_t capacity;
        };
        std::int32_t elem0RefInit = 1;
        ProtectedPage elem0Page(&elem0RefInit, sizeof(elem0RefInit), true);
        elem0Page.SetWritable(true);
        alignas(8) std::int32_t elem1Ref = 2;
        std::array<IntrusivePtr, 2> seedElems{
            IntrusivePtr{elem0Page.base, &NoopDeleter, &libContext},
            IntrusivePtr{&elem1Ref, &NoopDeleter, &libContext},
        };
        TestVectorBody seedBody{};
        seedBody.magic = 0x434e507056656342ULL;
        seedBody.libContext = &libContext;
        seedBody.referenceCount = 1;
        seedBody.elementKind = 1;
        seedBody.elements = seedElems.data();
        seedBody.size = seedElems.size();
        seedBody.capacity = seedElems.size();
        const IntrusivePtr seedVec{&seedBody, nullptr, &libContext};
        IntrusivePtr dstVec{nullptr, nullptr, &libContext};
        Require(_ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(
                    &dstVec, &seedVec) == 0,
                "HostVectorCopyFrom populates destination for retirement test");
        Require(*reinterpret_cast<std::int32_t*>(elem0Page.base) == 2 && elem1Ref == 3,
                "HostVectorCopyFrom incremented both element refcounts");
        elem0Page.SetWritable(false);
        const IntrusivePtr emptyVec{nullptr, nullptr, &libContext};
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(
                        &dstVec, &emptyVec);
                }),
                "HostVectorCopyFrom faults on read-only destination element during retirement");
        Require(elem1Ref == 2, "HostVectorCopyFrom retired elem1 once before faulting on elem0");
        auto* dstBody = static_cast<TestVectorBody*>(dstVec.object);
        Require(dstBody != nullptr && dstBody->size == 1, "HostVectorCopyFrom recorded retirement progress");
        elem0Page.SetWritable(true);
        Require(_ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(
                    &dstVec, &emptyVec) == 0,
                "HostVectorCopyFrom retry completes after restoring writability");
        Require(elem1Ref == 2, "HostVectorCopyFrom retry does not double-release elem1");
        Require(*reinterpret_cast<std::int32_t*>(elem0Page.base) == 1, "HostVectorCopyFrom retry releases elem0 once");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEED1Ev(&dstVec);
        Require(elem1Ref == 2 && *reinterpret_cast<std::int32_t*>(elem0Page.base) == 1,
                "Destroying retired vector does not double-release elements");
    }

    {
        struct TestVectorBody {
            std::uint64_t magic;
            void* libContext;
            std::uint8_t reserved[0x20];
            std::int32_t referenceCount;
            std::int32_t elementKind;
            void* elements;
            std::uint64_t size;
            std::uint64_t capacity;
        };
        std::int32_t elem0RefInit = 1;
        ProtectedPage elem0Page(&elem0RefInit, sizeof(elem0RefInit), true);
        elem0Page.SetWritable(true);
        alignas(8) std::int32_t elem1Ref = 2;
        std::array<IntrusivePtr, 2> seedElems{
            IntrusivePtr{elem0Page.base, &NoopDeleter, &libContext},
            IntrusivePtr{&elem1Ref, &NoopDeleter, &libContext},
        };
        TestVectorBody seedBody{};
        seedBody.magic = 0x434e507056656342ULL;
        seedBody.libContext = &libContext;
        seedBody.referenceCount = 1;
        seedBody.elementKind = 1;
        seedBody.elements = seedElems.data();
        seedBody.size = seedElems.size();
        seedBody.capacity = seedElems.size();
        const IntrusivePtr seedVec{&seedBody, nullptr, &libContext};
        IntrusivePtr oldVec{nullptr, nullptr, &libContext};
        Require(_ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(
                    &oldVec, &seedVec) == 0,
                "Populate oldVec for AssignIntrusivePtr destruction fault test");
        void* const oldVecObject = oldVec.object;
        auto* oldBody = static_cast<TestVectorBody*>(oldVecObject);
        TestVectorBody replacementBody{};
        replacementBody.magic = 0x434e507056656342ULL;
        replacementBody.libContext = &libContext;
        replacementBody.referenceCount = 1;
        replacementBody.elementKind = 1;
        const IntrusivePtr replacementVec{&replacementBody, &NoopDeleter, &libContext};
        alignas(16) std::array<std::uint8_t, 128> rosterStorage{};
        std::memcpy(rosterStorage.data() + 16, &oldVec, sizeof(oldVec));
        elem0Page.SetWritable(false);
        Require(Faults([&] {
                    _ZN3sce2Np9CppWebApi7Matches2V119RequestInGameRoster10setPlayersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_18RequestMatchPlayerEEEEE(
                        rosterStorage.data(), &replacementVec);
                }),
                "RequestInGameRoster::setPlayers faults when destroying old vector hits read-only element");
        IntrusivePtr observedMember{};
        std::memcpy(&observedMember, rosterStorage.data() + 16, sizeof(observedMember));
        Require(observedMember.object == oldVecObject,
                "AssignIntrusivePtr preserves old handle when old-vector destruction faults");
        Require(rosterStorage[40] == 0,
                "Matches setter leaves presence flag unset when old-vector destruction faults");
        Require(oldBody->referenceCount == 1,
                "AssignIntrusivePtr restores old vector refcount when destruction faults");
        Require(replacementBody.referenceCount == 1,
                "AssignIntrusivePtr rolls back replacement refcount when old-vector destruction faults");
        Require(elem1Ref == 2 && oldBody->size == 1,
                "Old vector recorded partial element retirement before faulting");
        elem0Page.SetWritable(true);
        Require(_ZN3sce2Np9CppWebApi7Matches2V119RequestInGameRoster10setPlayersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_18RequestMatchPlayerEEEEE(
                    rosterStorage.data(), &replacementVec) == 0,
                "RequestInGameRoster::setPlayers retry succeeds after restoring writability");
        std::memcpy(&observedMember, rosterStorage.data() + 16, sizeof(observedMember));
        Require(observedMember.object == &replacementBody && rosterStorage[40] == 1,
                "RequestInGameRoster::setPlayers publishes replacement and flag on retry");
        Require(replacementBody.referenceCount == 2, "Replacement vector refcount incremented on retry");
        Require(elem1Ref == 2 && *reinterpret_cast<std::int32_t*>(elem0Page.base) == 1,
                "Retry finished old vector cleanup without double-releasing elem1");
        _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEED1Ev(
            reinterpret_cast<IntrusivePtr*>(rosterStorage.data() + 16));
        Require(replacementBody.referenceCount == 1, "Releasing member drops replacement refcount back to 1");
    }

    {
        std::string largeA(10240, 'a');
        std::string largeB = largeA;
        largeB.back() = 'b';
        CommonString strA{};
        CommonString strB{};
        CommonString strA2{};
        _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&strA, &libContext);
        _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&strB, &libContext);
        _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(&strA2, &libContext);
        Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&strA, largeA.c_str()) == 0, "copyFrom largeA");
        Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&strB, largeB.c_str()) == 0, "copyFrom largeB");
        Require(_ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(&strA2, largeA.c_str()) == 0, "copyFrom largeA2");
        Require(_ZNK3sce2Np9CppWebApi6Common6String4sizeEv(&strA) == 10240, "String::size multi-chunk");
        Require(_ZNK3sce2Np9CppWebApi6Common6String6lengthEv(&strA) == 10240, "String::length multi-chunk");
        Require(_ZN3sce2Np9CppWebApi6Common6StringeqERKS3_(&strA, &strA2), "String::operator== equal multi-chunk");
        Require(!_ZN3sce2Np9CppWebApi6Common6StringeqERKS3_(&strA, &strB), "String::operator== unequal multi-chunk");
        Require(_ZN3sce2Np9CppWebApi6Common6StringeqEPKc(&strA, largeA.c_str()) == 1,
                "String::operator==(const char*) equal multi-chunk");
        Require(_ZN3sce2Np9CppWebApi6Common6StringeqEPKc(&strA, largeB.c_str()) == 0,
                "String::operator==(const char*) unequal multi-chunk");
        unsigned char* nearGuard = guarded.Crossing(3);
        nearGuard[0] = 'o';
        nearGuard[1] = 'k';
        nearGuard[2] = '\0';
        CommonString edgeStr{};
        edgeStr.buffer = reinterpret_cast<char*>(nearGuard);
        edgeStr.bufferSize = 3;
        Require(_ZNK3sce2Np9CppWebApi6Common6String4sizeEv(&edgeStr) == 2, "String::size guard-adjacent");
        Require(_ZNK3sce2Np9CppWebApi6Common6String6lengthEv(&edgeStr) == 2, "String::length guard-adjacent");
        Require(_ZN3sce2Np9CppWebApi6Common6StringeqEPKc(&edgeStr, reinterpret_cast<const char*>(nearGuard)) == 1,
                "String::operator==(const char*) guard-adjacent");
        _ZN3sce2Np9CppWebApi6Common6StringD1Ev(&strA);
        _ZN3sce2Np9CppWebApi6Common6StringD1Ev(&strB);
        _ZN3sce2Np9CppWebApi6Common6StringD1Ev(&strA2);
    }

    Require(errno == 1357, "errno preserved across all guest pointer faults");

    Require(_ZN3sce2Np9CppWebApi6Common9terminateERNS2_10LibContextE(&libContext) == 0, "Common::terminate valid");
    return 0;
}
