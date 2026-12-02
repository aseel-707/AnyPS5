#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t MemoryAllocationError = 7;
constexpr std::int32_t UnsupportedError = 16;
constexpr std::int32_t UsingDefaultWarning = -124;

std::unordered_set<void*> liveAllocations;
std::int32_t reallocCount = 0;
bool failNextAlloc = false;
bool failNextRealloc = false;

void* APS5_VABI Allocate_nid_no_patch(std::size_t size) {
    if (failNextAlloc) {
        failNextAlloc = false;
        return nullptr;
    }
    void* pointer = std::malloc(size);
    if (pointer) liveAllocations.insert(pointer);
    return pointer;
}

void APS5_VABI Free_nid_no_patch(void* pointer) {
    if (!pointer) return;
    liveAllocations.erase(pointer);
    std::free(pointer);
}

void* APS5_VABI Calloc_nid_no_patch(std::size_t, std::size_t) {
    throw std::runtime_error("unexpected calloc");
}

void* APS5_VABI Reallocate_nid_no_patch(void* pointer, std::size_t size) {
    ++reallocCount;
    if (failNextRealloc) {
        failNextRealloc = false;
        return nullptr;
    }
    void* resized = std::realloc(pointer, size);
    if (resized) {
        if (pointer) liveAllocations.erase(pointer);
        liveAllocations.insert(resized);
    }
    return resized;
}

void* APS5_VABI Align_nid_no_patch(std::size_t, std::size_t) {
    throw std::runtime_error("unexpected aligned allocation");
}

void* APS5_VABI Realign_nid_no_patch(void*, std::size_t, std::size_t) {
    throw std::runtime_error("unexpected aligned reallocation");
}

int APS5_VABI PosixAlign_nid_no_patch(void**, std::size_t, std::size_t) {
    throw std::runtime_error("unexpected posix_memalign");
}

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "Enumeration test failed: %s\n", message);
    std::abort();
}

template<class F>
bool Rejects(F call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void ResetAllocatorTracking() {
    liveAllocations.clear();
    reallocCount = 0;
    failNextAlloc = false;
    failNextRealloc = false;
}

void CharStringsEnumeration() {
    ResetAllocatorTracking();
    const char* strings[] = {"alpha", "", "be", "much_longer_gamma_string_to_force_realloc", "hi"};
    std::int32_t status = Success;
    UEnumeration* enumeration = uenum_openCharStringsEnumeration_nid_postfix(strings, 5, &status);
    Require(status == Success && enumeration != nullptr, "openCharStringsEnumeration");
    Require(uenum_count_nid_postfix(enumeration, &status) == 5 && status == Success, "char count");

    std::int32_t length = -1;
    const char* s0 = uenum_next_nid_postfix(enumeration, &length, &status);
    Require(s0 && std::strcmp(s0, "alpha") == 0 && length == 5 && status == Success, "char next 0");

    const char16_t* u1 = uenum_unext_nid_postfix(enumeration, &length, &status);
    Require(u1 && std::u16string(u1) == u"" && length == 0 && status == Success, "char unext empty");

    const char16_t* u2 = uenum_unext_nid_postfix(enumeration, &length, &status);
    Require(u2 && std::u16string(u2) == u"be" && length == 2 && status == Success, "char unext short");

    const std::int32_t reallocBeforeGrow = reallocCount;
    const char16_t* u3 = uenum_unext_nid_postfix(enumeration, &length, &status);
    Require(u3 && std::u16string(u3) == u"much_longer_gamma_string_to_force_realloc" && length == 41 && status == Success, "char unext grow");
    Require(reallocCount > reallocBeforeGrow, "char unext grew baseContext via realloc");

    const std::int32_t reallocAfterGrow = reallocCount;
    const char16_t* u4 = uenum_unext_nid_postfix(enumeration, &length, &status);
    Require(u4 && std::u16string(u4) == u"hi" && length == 2 && status == Success, "char unext reuse");
    Require(reallocCount == reallocAfterGrow, "char unext reused buffer without realloc");

    Require(uenum_next_nid_postfix(enumeration, &length, &status) == nullptr && status == Success, "char end");
    Require(uenum_unext_nid_postfix(enumeration, &length, &status) == nullptr && status == Success, "char unext end");

    uenum_reset_nid_postfix(enumeration, &status);
    Require(status == Success, "char reset");
    const char* s0After = uenum_next_nid_postfix(enumeration, &length, &status);
    Require(s0After && std::strcmp(s0After, "alpha") == 0 && length == 5 && status == Success, "char next after reset");

    uenum_close_nid_postfix(enumeration);
    Require(liveAllocations.empty(), "char close freed all allocations");
}

void UCharStringsEnumeration() {
    ResetAllocatorTracking();
    const char16_t* strings[] = {u"one", u"", u"much_longer_string_for_base_context_growth", u"ok"};
    std::int32_t status = Success;
    UEnumeration* enumeration = uenum_openUCharStringsEnumeration_nid_postfix(strings, 4, &status);
    Require(status == Success && enumeration != nullptr, "openUCharStringsEnumeration");
    Require(uenum_count_nid_postfix(enumeration, &status) == 4 && status == Success, "uchar count");

    std::int32_t length = -1;
    const char16_t* u0 = uenum_unext_nid_postfix(enumeration, &length, &status);
    Require(u0 && std::u16string(u0) == u"one" && length == 3 && status == Success, "uchar unext 0");

    const char* c1 = uenum_next_nid_postfix(enumeration, &length, &status);
    Require(c1 && std::strcmp(c1, "") == 0 && length == 0 && status == Success, "uchar nextDefault empty");

    const std::int32_t reallocBeforeGrow = reallocCount;
    const char* c2 = uenum_next_nid_postfix(enumeration, &length, &status);
    Require(c2 && std::strcmp(c2, "much_longer_string_for_base_context_growth") == 0 && length == 42 && status == Success, "uchar nextDefault grow");
    Require(reallocCount > reallocBeforeGrow, "uchar nextDefault grew baseContext via realloc");

    const char* c3NullLen = uenum_next_nid_postfix(enumeration, nullptr, &status);
    Require(c3NullLen && std::strcmp(c3NullLen, "ok") == 0 && status == Success, "uchar next null len");
    Require(uenum_next_nid_postfix(enumeration, nullptr, &status) == nullptr && status == Success, "uchar end");

    uenum_reset_nid_postfix(enumeration, &status);
    Require(status == Success, "uchar reset");
    const char* c0DirectNullLen = uenum_nextDefault_nid_postfix(enumeration, nullptr, &status);
    Require(c0DirectNullLen && std::strcmp(c0DirectNullLen, "one") == 0 && status == Success, "uchar direct nextDefault null len");

    uenum_close_nid_postfix(enumeration);
    Require(liveAllocations.empty(), "uchar close freed all allocations");
}

void OpenEdgeCases() {
    ResetAllocatorTracking();
    const char* cStrings[] = {"a"};
    const char16_t* uStrings[] = {u"a"};
    std::int32_t status = Success;

    UEnumeration* emptyNull = uenum_openCharStringsEnumeration_nid_postfix(nullptr, 0, &status);
    Require(emptyNull != nullptr && status == Success, "empty char null strings");
    Require(uenum_count_nid_postfix(emptyNull, &status) == 0 && status == Success, "empty char count");
    uenum_close_nid_postfix(emptyNull);

    UEnumeration* emptyNonNull = uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 0, &status);
    Require(emptyNonNull != nullptr && status == Success, "empty uchar non-null strings");
    Require(uenum_count_nid_postfix(emptyNonNull, &status) == 0 && status == Success, "empty uchar count");
    uenum_close_nid_postfix(emptyNonNull);

    Require(uenum_openCharStringsEnumeration_nid_postfix(cStrings, -1, &status) == nullptr && status == Success, "char negative count");
    Require(uenum_openUCharStringsEnumeration_nid_postfix(uStrings, -1, &status) == nullptr && status == Success, "uchar negative count");
    Require(uenum_openCharStringsEnumeration_nid_postfix(nullptr, 1, &status) == nullptr && status == Success, "char null strings positive count");
    Require(uenum_openUCharStringsEnumeration_nid_postfix(nullptr, 1, &status) == nullptr && status == Success, "uchar null strings positive count");

    status = IllegalArgument;
    Require(uenum_openCharStringsEnumeration_nid_postfix(cStrings, 1, &status) == nullptr && status == IllegalArgument, "char pre-failed status");
    Require(uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 1, &status) == nullptr && status == IllegalArgument, "uchar pre-failed status");

    status = UsingDefaultWarning;
    UEnumeration* warnChar = uenum_openCharStringsEnumeration_nid_postfix(cStrings, 1, &status);
    Require(warnChar != nullptr && status == UsingDefaultWarning, "char warning status succeeds");
    uenum_close_nid_postfix(warnChar);

    status = UsingDefaultWarning;
    UEnumeration* warnUChar = uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 1, &status);
    Require(warnUChar != nullptr && status == UsingDefaultWarning, "uchar warning status succeeds");
    uenum_close_nid_postfix(warnUChar);

    Require(Rejects([&] { uenum_openCharStringsEnumeration_nid_postfix(cStrings, 1, nullptr); }), "char null status throws");
    Require(Rejects([&] { uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 1, nullptr); }), "uchar null status throws");
    Require(liveAllocations.empty(), "open edge cases freed all allocations");
}

struct ResetSpy {
    std::int32_t calls = 0;
    bool setWarning = false;
};

void APS5_VABI SpyReset(UEnumeration* enumeration, std::int32_t* status) {
    auto* spy = static_cast<ResetSpy*>(enumeration->context);
    ++spy->calls;
    if (spy->setWarning) *status = UsingDefaultWarning;
}

void ResetAndDefaultsEdgeCases() {
    ResetAllocatorTracking();
    ResetSpy spy{0, true};
    UEnumeration custom{nullptr, &spy, nullptr, nullptr, nullptr, nullptr, SpyReset};
    std::int32_t status = Success;
    uenum_reset_nid_postfix(&custom, &status);
    Require(spy.calls == 1 && status == UsingDefaultWarning, "reset dispatches and keeps callback status");

    status = IllegalArgument;
    uenum_reset_nid_postfix(&custom, &status);
    Require(spy.calls == 1 && status == IllegalArgument, "reset skips on pre-failed status");

    status = Success;
    uenum_reset_nid_postfix(nullptr, &status);
    Require(status == Success, "reset null enumeration preserves status");
    uenum_reset_nid_postfix(nullptr, nullptr);
    Require(Rejects([&] { uenum_reset_nid_postfix(&custom, nullptr); }), "reset null status throws");

    UEnumeration empty{};
    status = Success;
    uenum_reset_nid_postfix(&empty, &status);
    Require(status == UnsupportedError, "reset without callback sets UnsupportedError");

    status = Success;
    std::int32_t length = 55;
    Require(uenum_unextDefault_nid_postfix(&empty, &length, &status) == nullptr && status == UnsupportedError && length == 0, "unextDefault without next");
    status = Success;
    length = 55;
    Require(uenum_nextDefault_nid_postfix(&empty, &length, &status) == nullptr && status == UnsupportedError && length == 55, "nextDefault without uNext");

    status = IllegalArgument;
    Require(uenum_unextDefault_nid_postfix(&empty, &length, &status) == nullptr && status == IllegalArgument, "unextDefault pre-failed");
    Require(uenum_nextDefault_nid_postfix(&empty, &length, &status) == nullptr && status == IllegalArgument, "nextDefault pre-failed");

    status = Success;
    Require(uenum_unextDefault_nid_postfix(nullptr, &length, &status) == nullptr && status == Success, "unextDefault null enum");
    Require(uenum_nextDefault_nid_postfix(nullptr, &length, &status) == nullptr && status == Success, "nextDefault null enum");
    Require(uenum_unextDefault_nid_postfix(nullptr, nullptr, nullptr) == nullptr, "unextDefault null enum and status");
    Require(uenum_nextDefault_nid_postfix(nullptr, nullptr, nullptr) == nullptr, "nextDefault null enum and status");

    Require(Rejects([&] { uenum_unextDefault_nid_postfix(&empty, &length, nullptr); }), "unextDefault null status throws");
    Require(Rejects([&] { uenum_nextDefault_nid_postfix(&empty, &length, nullptr); }), "nextDefault null status throws");

    const char* cStrings[] = {"hello"};
    UEnumeration* charEnum = uenum_openCharStringsEnumeration_nid_postfix(cStrings, 1, &status);
    Require(charEnum != nullptr && status == Success, "open char for null length unextDefault");
    const char16_t* uDirect = uenum_unextDefault_nid_postfix(charEnum, nullptr, &status);
    Require(uDirect && std::u16string(uDirect) == u"hello" && status == Success, "unextDefault null length");
    uenum_close_nid_postfix(charEnum);
    Require(liveAllocations.empty(), "defaults edge cases freed all allocations");
}

void AllocationFailures() {
    ResetAllocatorTracking();
    const char* cStrings[] = {"a", "very_long_string_to_trigger_realloc_failure"};
    const char16_t* uStrings[] = {u"a", u"very_long_string_to_trigger_realloc_failure"};
    std::int32_t status = Success;

    failNextAlloc = true;
    Require(uenum_openCharStringsEnumeration_nid_postfix(cStrings, 2, &status) == nullptr && status == MemoryAllocationError, "openCharStrings alloc fail");

    status = Success;
    failNextAlloc = true;
    Require(uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 2, &status) == nullptr && status == MemoryAllocationError, "openUCharStrings alloc fail");

    status = Success;
    UEnumeration* charEnum = uenum_openCharStringsEnumeration_nid_postfix(cStrings, 2, &status);
    Require(charEnum != nullptr && status == Success, "open char for alloc fail");
    failNextAlloc = true;
    std::int32_t length = -1;
    Require(uenum_unextDefault_nid_postfix(charEnum, &length, &status) == nullptr && status == MemoryAllocationError, "unextDefault initial alloc fail");
    uenum_close_nid_postfix(charEnum);
    Require(liveAllocations.empty(), "char alloc fail cleanup");

    status = Success;
    UEnumeration* ucharEnum = uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 2, &status);
    Require(ucharEnum != nullptr && status == Success, "open uchar for alloc fail");
    failNextAlloc = true;
    Require(uenum_nextDefault_nid_postfix(ucharEnum, &length, &status) == nullptr && status == MemoryAllocationError, "nextDefault initial alloc fail");
    uenum_close_nid_postfix(ucharEnum);
    Require(liveAllocations.empty(), "uchar alloc fail cleanup");

    status = Success;
    charEnum = uenum_openCharStringsEnumeration_nid_postfix(cStrings, 2, &status);
    Require(charEnum != nullptr && status == Success, "open char for realloc fail");
    Require(uenum_unextDefault_nid_postfix(charEnum, &length, &status) != nullptr && status == Success, "unextDefault first item");
    failNextRealloc = true;
    Require(uenum_unextDefault_nid_postfix(charEnum, &length, &status) == nullptr && status == MemoryAllocationError, "unextDefault realloc fail");
    uenum_close_nid_postfix(charEnum);
    Require(liveAllocations.empty(), "char realloc fail freed original baseContext");

    status = Success;
    ucharEnum = uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 2, &status);
    Require(ucharEnum != nullptr && status == Success, "open uchar for realloc fail");
    Require(uenum_nextDefault_nid_postfix(ucharEnum, &length, &status) != nullptr && status == Success, "nextDefault first item");
    failNextRealloc = true;
    Require(uenum_nextDefault_nid_postfix(ucharEnum, &length, &status) == nullptr && status == MemoryAllocationError, "nextDefault realloc fail");
    uenum_close_nid_postfix(ucharEnum);
    Require(liveAllocations.empty(), "uchar realloc fail freed original baseContext");
}

}

int main() {
    std::array<void*, 10> api{
        reinterpret_cast<void*>(Allocate_nid_no_patch), reinterpret_cast<void*>(Free_nid_no_patch), reinterpret_cast<void*>(Calloc_nid_no_patch),
        reinterpret_cast<void*>(Reallocate_nid_no_patch), reinterpret_cast<void*>(Align_nid_no_patch), reinterpret_cast<void*>(Realign_nid_no_patch),
        reinterpret_cast<void*>(PosixAlign_nid_no_patch)};
    ApplicationHeapRegister_nid_no_patch(api.data());
    CharStringsEnumeration();
    UCharStringsEnumeration();
    OpenEdgeCases();
    ResetAndDefaultsEdgeCases();
    AllocationFailures();
    return 0;
}
