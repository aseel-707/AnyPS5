#include "prx/libSceNpCppWebApi/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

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
};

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
    std::memcpy(guarded.Crossing(4), "abcd", 4);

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

    Require(errno == 1357, "errno preserved across all guest pointer faults");

    Require(_ZN3sce2Np9CppWebApi6Common9terminateERNS2_10LibContextE(&libContext) == 0, "Common::terminate valid");
    return 0;
}
