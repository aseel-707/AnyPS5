#include "prx/libSceJson/include/Api.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include "SceTypes.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

using namespace SceJson;

extern "C" {

const std::int64_t _ZN3sce4Json5Value13s_nullintegerE_nid_no_patch = 0;
APS5_EXPORT("dJSD90mnj1w", _ZN3sce4Json5Value13s_nullintegerE_nid_no_patch);
const std::uint64_t _ZN3sce4Json5Value14s_nulluintegerE_nid_no_patch = 0;
APS5_EXPORT("xxBnIBiUVzY", _ZN3sce4Json5Value14s_nulluintegerE_nid_no_patch);
const double _ZN3sce4Json5Value10s_nullrealE_nid_no_patch = 0.0;
APS5_EXPORT("GpEG1IcP86s", _ZN3sce4Json5Value10s_nullrealE_nid_no_patch);
const bool _ZN3sce4Json5Value10s_nullboolE_nid_no_patch = false;
APS5_EXPORT("bUw2Go-rxtE", _ZN3sce4Json5Value10s_nullboolE_nid_no_patch);
String* _ZN3sce4Json5Value12s_nullstringE_nid_no_patch = nullptr;
APS5_EXPORT("24kDIV0aDzs", _ZN3sce4Json5Value12s_nullstringE_nid_no_patch);
Array* _ZN3sce4Json5Value11s_nullarrayE_nid_no_patch = nullptr;
APS5_EXPORT("zwDiN3-CRTA", _ZN3sce4Json5Value11s_nullarrayE_nid_no_patch);
Object* _ZN3sce4Json5Value12s_nullobjectE_nid_no_patch = nullptr;
APS5_EXPORT("3YODFwSqgtc", _ZN3sce4Json5Value12s_nullobjectE_nid_no_patch);
InitParameter* _ZN3sce4Json11s_initparamE_nid_no_patch = nullptr;
APS5_EXPORT("7Xc95EMbk9I", _ZN3sce4Json11s_initparamE_nid_no_patch);

}

namespace {

constexpr int ErrorParse = static_cast<int>(0x80848101);
constexpr int ErrorNoMemory = static_cast<int>(0x80848102);
constexpr int ErrorFileOpen = static_cast<int>(0x80848103);
constexpr int ErrorNotRoot = static_cast<int>(0x80848104);
constexpr int ErrorFileBufferSize = static_cast<int>(0x80848105);
constexpr int ErrorNotInitialized = static_cast<int>(0x80848110);
constexpr int ErrorAlreadyInitialized = static_cast<int>(0x80848111);
constexpr std::size_t InlineCapacity = 15;
constexpr std::size_t MaxNestingDepth = 512;
constexpr std::size_t MaxStringSize = std::numeric_limits<std::size_t>::max() - 2;
constexpr std::size_t CopyChunkSize = 256;
constexpr std::size_t ScratchChunkSize = 512;
constexpr char Red = 0;
constexpr char Black = 1;

using AllocateFunction = void* (APS5_VABI*)(MemAllocator*, std::size_t, void*);
using DeallocateFunction = void (APS5_VABI*)(MemAllocator*, void*, void*);

Value fallbackValue {};

struct ErrnoGuard {
    int saved;

    ErrnoGuard() : saved(errno) {}
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
    ~ErrnoGuard() { errno = saved; }
};

struct GuestFaultSignal {
    const char* function;
    const char* file;
    int line;
};

thread_local int parseCatchDepth = 0;
thread_local std::uint64_t allocatorCallbackEpoch = 0;

struct AllocatorCallbackEpochBump {
    ~AllocatorCallbackEpochBump() { ++allocatorCallbackEpoch; }
};

struct ParseCatchScope {
    ParseCatchScope() { ++parseCatchDepth; }
    ParseCatchScope(const ParseCatchScope&) = delete;
    ParseCatchScope& operator=(const ParseCatchScope&) = delete;
    ~ParseCatchScope() { --parseCatchDepth; }
};

[[noreturn]] void RaiseGuestFault(const char* function, const char* file, int line) {
    if (parseCatchDepth > 0) throw GuestFaultSignal {function, file, line};
    GuestFaultAt_nid_no_patch(function, file, line);
}

bool ReadGuestBytes(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    if (source == nullptr) return false;
    ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(destination, source, bytes);
}

bool WriteGuestBytes(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    if (destination == nullptr) return false;
    ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(destination, source, bytes);
}

bool ProbeGuestReadable(const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    if (source == nullptr) return false;
    ErrnoGuard guard;
    return GuestReadable_nid_no_patch(source, bytes);
}

bool ProbeGuestWritable(void* destination, std::size_t bytes) {
    if (bytes == 0) return true;
    if (destination == nullptr) return false;
    ErrnoGuard guard;
    return GuestWritable_nid_no_patch(destination, bytes);
}

template <typename T>
T RequireGuestRead(const T* source, const char* caller) {
    T value {};
    if (source == nullptr || !ReadGuestBytes(&value, source, sizeof(T))) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    return value;
}

template <typename T>
void RequireGuestWrite(T* destination, const T& value, const char* caller) {
    if (destination == nullptr || !WriteGuestBytes(destination, &value, sizeof(T))) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
}

template <typename T>
void RequireGuestWritable(T* destination, const char* caller) {
    if (destination == nullptr || !ProbeGuestWritable(destination, sizeof(T))) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
}

template <typename T>
T* PayloadAddress(Value* self) {
    return reinterpret_cast<T*>(reinterpret_cast<std::uintptr_t>(self) + offsetof(Value, payload));
}

template <typename T>
const T* PayloadAddress(const Value* self) {
    return reinterpret_cast<const T*>(reinterpret_cast<std::uintptr_t>(self) + offsetof(Value, payload));
}

template <typename T>
T* MemberAddress(void* base, std::size_t offset) {
    return reinterpret_cast<T*>(reinterpret_cast<std::uintptr_t>(base) + offset);
}

template <typename T>
const T* MemberAddress(const void* base, std::size_t offset) {
    return reinterpret_cast<const T*>(reinterpret_cast<std::uintptr_t>(base) + offset);
}

[[noreturn]] void AllocationFailed() {
    throw -1;
}

void* AllocateFrom(const InitParameter& parameter, std::size_t size, const char* caller) {
    const MemAllocator allocator = RequireGuestRead(parameter.allocator, caller);
    if (allocator.vtable == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    void* slot = nullptr;
    if (!ReadGuestBytes(&slot, allocator.vtable + 2, sizeof(slot)) || slot == nullptr) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    const auto allocate = reinterpret_cast<AllocateFunction>(slot);
    AllocatorCallbackEpochBump epochBump;
    return allocate(parameter.allocator, size, parameter.userData);
}

void* Allocate(std::size_t size, const char* caller) {
    const InitParameter* initParam = _ZN3sce4Json11s_initparamE_nid_no_patch;
    if (initParam == nullptr) return nullptr;
    const InitParameter parameter = RequireGuestRead(initParam, caller);
    if (parameter.allocator == nullptr) return nullptr;
    void* result = AllocateFrom(parameter, size, caller);
    if (result == nullptr) AllocationFailed();
    return result;
}

void* AllocateRequired(std::size_t size, const char* caller) {
    void* result = Allocate(size, caller);
    if (result == nullptr) throw std::runtime_error("sce::Json: allocation before Initializer::initialize, where the console dereferences a null pointer");
    return result;
}

void ReleaseFrom(const InitParameter& parameter, void* pointer, const char* caller) {
    if (parameter.allocator == nullptr) AllocationFailed();
    const MemAllocator allocator = RequireGuestRead(parameter.allocator, caller);
    if (allocator.vtable == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    void* slot = nullptr;
    if (!ReadGuestBytes(&slot, allocator.vtable + 3, sizeof(slot)) || slot == nullptr) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    const auto deallocate = reinterpret_cast<DeallocateFunction>(slot);
    AllocatorCallbackEpochBump epochBump;
    deallocate(parameter.allocator, pointer, parameter.userData);
}

void Release(void* pointer, const char* caller) {
    const InitParameter* initParam = _ZN3sce4Json11s_initparamE_nid_no_patch;
    if (initParam == nullptr) AllocationFailed();
    const InitParameter parameter = RequireGuestRead(initParam, caller);
    ReleaseFrom(parameter, pointer, caller);
}

template <typename T>
T* Required(T* pointer) {
    if (pointer == nullptr) throw std::runtime_error("sce::Json: null container, where the console dereferences a null pointer");
    return pointer;
}

char* StringDataAddress(String* text, const String& snapshot) {
    return snapshot.capacity > InlineCapacity ? snapshot.storage.pointer : MemberAddress<char>(text, offsetof(String, storage));
}

const char* StringDataAddress(const String* text, const String& snapshot) {
    return snapshot.capacity > InlineCapacity ? snapshot.storage.pointer : MemberAddress<const char>(text, offsetof(String, storage));
}

void ValidateStringSnapshot(const String& snapshot, const char* caller) {
    if (snapshot.capacity <= InlineCapacity && snapshot.size > InlineCapacity) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    if (snapshot.size > snapshot.capacity) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    if (snapshot.capacity > InlineCapacity && snapshot.storage.pointer == nullptr) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
}

void ConstructString(String* text, const char* caller) {
    String local {};
    local.capacity = InlineCapacity;
    local.size = 0;
    local.storage.buffer[0] = '\0';
    RequireGuestWrite(text, local, caller);
}

void DestroyString(String* text, const char* caller) {
    String local = RequireGuestRead(text, caller);
    char* const oldPointer = local.capacity > InlineCapacity ? local.storage.pointer : nullptr;
    local.capacity = InlineCapacity;
    local.size = 0;
    local.storage.buffer[0] = '\0';
    RequireGuestWrite(text, local, caller);
    if (oldPointer != nullptr) Release(oldPointer, caller);
}

void CopyBetweenGuestBuffers(char* destination, const char* source, std::size_t count, const char* caller, bool destinationVerified = false, bool sourceVerified = false) {
    if (count == 0 || destination == source) return;
    if ((!sourceVerified && !ProbeGuestReadable(source, count)) || (!destinationVerified && !ProbeGuestWritable(destination, count))) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    const auto dstAddr = reinterpret_cast<std::uintptr_t>(destination);
    const auto srcAddr = reinterpret_cast<std::uintptr_t>(source);
    char chunk[CopyChunkSize]{};
    if (dstAddr > srcAddr && dstAddr - srcAddr < count) {
        std::size_t remaining = count;
        while (remaining > 0) {
            const std::size_t step = std::min(remaining, sizeof(chunk));
            remaining -= step;
            if (!ReadGuestBytes(chunk, source + remaining, step) || !WriteGuestBytes(destination + remaining, chunk, step)) {
                RaiseGuestFault(caller, __FILE__, __LINE__);
            }
        }
        return;
    }
    std::size_t offset = 0;
    while (offset < count) {
        const std::size_t step = std::min(count - offset, sizeof(chunk));
        if (!ReadGuestBytes(chunk, source + offset, step) || !WriteGuestBytes(destination + offset, chunk, step)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        offset += step;
    }
}

void Reserve(String* text, String& local, std::size_t required, const char* caller, bool textVerified = false) {
    if (required > MaxStringSize) throw std::length_error("sce::Json: string too long");
    ValidateStringSnapshot(local, caller);
    if (!textVerified) RequireGuestWritable(text, caller);
    std::size_t capacity = required | InlineCapacity;
    if (capacity > MaxStringSize) {
        capacity = required;
    } else if (local.capacity / 2 > capacity / 3) {
        capacity = local.capacity <= MaxStringSize - local.capacity / 2 ? local.capacity + local.capacity / 2 : MaxStringSize;
    }
    char* const oldPointer = local.capacity > InlineCapacity ? local.storage.pointer : nullptr;
    auto* fresh = static_cast<char*>(AllocateRequired(capacity + 1, caller));
    String updated = local;
    updated.storage.pointer = fresh;
    updated.capacity = capacity;
    try {
        if (!ProbeGuestWritable(fresh, capacity + 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
        const char* oldData = StringDataAddress(text, local);
        CopyBetweenGuestBuffers(fresh, oldData, local.size, caller, true);
        const char nul = '\0';
        if (!WriteGuestBytes(fresh + local.size, &nul, 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
        RequireGuestWrite(text, updated, caller);
    } catch (...) {
        Release(fresh, caller);
        throw;
    }
    local = updated;
    if (oldPointer != nullptr) Release(oldPointer, caller);
}

void AppendHost(String* text, const char* source, std::size_t count, const char* caller, bool textVerified = false) {
    if (count == 0) return;
    String local = RequireGuestRead(text, caller);
    ValidateStringSnapshot(local, caller);
    if (count > MaxStringSize - local.size) throw std::length_error("sce::Json: string too long");
    const std::size_t size = local.size + count;
    const bool reserved = size > local.capacity;
    if (!textVerified && (reserved || local.capacity > InlineCapacity)) {
        RequireGuestWritable(text, caller);
    }
    if (reserved) Reserve(text, local, size, caller, true);
    if (local.capacity > InlineCapacity) {
        char* dest = local.storage.pointer;
        const char nul = '\0';
        if (!WriteGuestBytes(dest + local.size, source, count) || !WriteGuestBytes(dest + size, &nul, 1)) {
            (void)WriteGuestBytes(dest + local.size, &nul, 1);
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
    } else {
        std::memcpy(local.storage.buffer + local.size, source, count);
        local.storage.buffer[size] = '\0';
    }
    local.size = size;
    RequireGuestWrite(text, local, caller);
}

void AppendHost(String* text, const char* source, const char* caller, bool textVerified = false) {
    AppendHost(text, source, std::strlen(source), caller, textVerified);
}

void AppendHostChar(String* text, char character, const char* caller, bool textVerified = false) {
    AppendHost(text, &character, 1, caller, textVerified);
}

struct ChunkedStringWriter {
    String* target;
    const char* caller;
    bool targetVerified;
    char buffer[ScratchChunkSize];
    std::size_t length;

    void Flush() {
        if (length == 0) return;
        AppendHost(target, buffer, length, caller, targetVerified);
        targetVerified = true;
        length = 0;
    }

    void Append(const char* data, std::size_t count) {
        if (count == 0) return;
        if (count > sizeof(buffer) - length) {
            Flush();
            if (count >= sizeof(buffer)) {
                AppendHost(target, data, count, caller, targetVerified);
                targetVerified = true;
                return;
            }
        }
        std::memcpy(buffer + length, data, count);
        length += count;
    }

    void Push(char character) {
        if (length == sizeof(buffer)) Flush();
        buffer[length++] = character;
    }
};

struct LocalString {
    String value {};
    const char* caller;

    explicit LocalString(const char* callerName) : caller(callerName) {
        value.capacity = InlineCapacity;
        value.size = 0;
        value.storage.buffer[0] = '\0';
    }
    LocalString(const LocalString&) = delete;
    LocalString& operator=(const LocalString&) = delete;

    void Clear() {
        if (value.capacity > InlineCapacity) {
            const char nul = '\0';
            if (!WriteGuestBytes(value.storage.pointer, &nul, 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
        } else {
            value.storage.buffer[0] = '\0';
        }
        value.size = 0;
    }

    ~LocalString() {
        try {
            if (value.capacity > InlineCapacity) Release(value.storage.pointer, caller);
        } catch (...) {
        }
    }
};

void AppendGuestBytes(String* text, const char* source, std::size_t count, const char* caller, bool textVerified = false) {
    if (count == 0) return;
    if (!ProbeGuestReadable(source, count)) RaiseGuestFault(caller, __FILE__, __LINE__);
    String local = RequireGuestRead(text, caller);
    ValidateStringSnapshot(local, caller);
    if (count > MaxStringSize - local.size) throw std::length_error("sce::Json: string too long");
    const auto base = reinterpret_cast<std::uintptr_t>(StringDataAddress(text, local));
    const auto address = reinterpret_cast<std::uintptr_t>(source);
    const bool inside = address >= base && address < base + local.size;
    const std::size_t offset = inside ? address - base : 0;
    const std::size_t size = local.size + count;
    const bool reserved = size > local.capacity;
    if (!textVerified && (reserved || local.capacity > InlineCapacity)) {
        RequireGuestWritable(text, caller);
    }
    if (reserved) Reserve(text, local, size, caller, true);
    if (inside) source = StringDataAddress(text, local) + offset;
    if (local.capacity > InlineCapacity) {
        char* dest = local.storage.pointer;
        if (!reserved && !ProbeGuestWritable(dest + local.size, count + 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
        CopyBetweenGuestBuffers(dest + local.size, source, count, caller, true, !inside);
        const char nul = '\0';
        if (!WriteGuestBytes(dest + size, &nul, 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
    } else {
        char chunk[InlineCapacity + 1]{};
        if (!ReadGuestBytes(chunk, source, count)) RaiseGuestFault(caller, __FILE__, __LINE__);
        std::memcpy(local.storage.buffer + local.size, chunk, count);
        local.storage.buffer[size] = '\0';
    }
    local.size = size;
    RequireGuestWrite(text, local, caller);
}

std::size_t ValidateGuestCString(const char* source, const char* caller) {
    if (source == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    const auto base = reinterpret_cast<std::uintptr_t>(source);
    std::size_t offset = 0;
    char chunk[CopyChunkSize]{};
    for (;;) {
        if (offset > std::numeric_limits<std::uintptr_t>::max() - base) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        const auto current = base + offset;
        const std::size_t pageRemaining = 4096 - (current % 4096);
        const std::size_t step = std::min(sizeof(chunk), pageRemaining);
        if (ReadGuestBytes(chunk, reinterpret_cast<const void*>(current), step)) {
            if (const auto* end = static_cast<const char*>(std::memchr(chunk, '\0', step))) {
                return offset + static_cast<std::size_t>(end - chunk);
            }
            offset += step;
            continue;
        }
        char byte = 0;
        if (!ReadGuestBytes(&byte, reinterpret_cast<const void*>(current), 1)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        if (byte == '\0') return offset;
        ++offset;
    }
}

void Assign(String* text, const String* source, const char* caller, bool textVerified = false) {
    if (text == source) {
        const String local = RequireGuestRead(text, caller);
        ValidateStringSnapshot(local, caller);
        return;
    }
    String dstLocal = RequireGuestRead(text, caller);
    ValidateStringSnapshot(dstLocal, caller);
    const String srcLocal = RequireGuestRead(source, caller);
    ValidateStringSnapshot(srcLocal, caller);
    const std::size_t size = srcLocal.size;
    if (size > MaxStringSize) throw std::length_error("sce::Json: string too long");
    const char* srcData = StringDataAddress(source, srcLocal);
    if (size != 0 && !ProbeGuestReadable(srcData, size)) RaiseGuestFault(caller, __FILE__, __LINE__);
    const bool reserved = size > dstLocal.capacity;
    if (!textVerified && (reserved || dstLocal.capacity > InlineCapacity)) {
        RequireGuestWritable(text, caller);
    }
    if (reserved) Reserve(text, dstLocal, size, caller, true);
    if (dstLocal.capacity > InlineCapacity) {
        char* dstData = dstLocal.storage.pointer;
        if (!reserved && !ProbeGuestWritable(dstData, size + 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
        CopyBetweenGuestBuffers(dstData, srcData, size, caller, true, true);
        const char nul = '\0';
        if (!WriteGuestBytes(dstData + size, &nul, 1)) RaiseGuestFault(caller, __FILE__, __LINE__);
    } else {
        if (size != 0) {
            char buf[InlineCapacity + 1]{};
            if (!ReadGuestBytes(buf, srcData, size)) RaiseGuestFault(caller, __FILE__, __LINE__);
            std::memcpy(dstLocal.storage.buffer, buf, size);
        }
        dstLocal.storage.buffer[size] = '\0';
    }
    dstLocal.size = size;
    RequireGuestWrite(text, dstLocal, caller);
}

bool Less(const String* left, const String* right, const char* caller) {
    const String leftLocal = RequireGuestRead(left, caller);
    ValidateStringSnapshot(leftLocal, caller);
    const String rightLocal = RequireGuestRead(right, caller);
    ValidateStringSnapshot(rightLocal, caller);
    const std::size_t count = leftLocal.size < rightLocal.size ? leftLocal.size : rightLocal.size;
    const char* leftData = StringDataAddress(left, leftLocal);
    const char* rightData = StringDataAddress(right, rightLocal);
    char leftBuf[CopyChunkSize]{};
    char rightBuf[CopyChunkSize]{};
    std::size_t offset = 0;
    while (offset < count) {
        const std::size_t step = std::min(count - offset, sizeof(leftBuf));
        if (!ReadGuestBytes(leftBuf, leftData + offset, step) || !ReadGuestBytes(rightBuf, rightData + offset, step)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        const int result = std::memcmp(leftBuf, rightBuf, step);
        if (result != 0) return result < 0;
        offset += step;
    }
    return leftLocal.size < rightLocal.size;
}

int CompareGuestStringWithGuestBytes(const String* left, const char* right, std::size_t rightSize, const char* caller) {
    const String leftLocal = RequireGuestRead(left, caller);
    ValidateStringSnapshot(leftLocal, caller);
    const std::size_t count = leftLocal.size < rightSize ? leftLocal.size : rightSize;
    const char* leftData = StringDataAddress(left, leftLocal);
    char leftBuf[CopyChunkSize]{};
    char rightBuf[CopyChunkSize]{};
    std::size_t offset = 0;
    while (offset < count) {
        const std::size_t step = std::min(count - offset, sizeof(leftBuf));
        if (!ReadGuestBytes(leftBuf, leftData + offset, step) || !ReadGuestBytes(rightBuf, right + offset, step)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        const int result = std::memcmp(leftBuf, rightBuf, step);
        if (result != 0) return result;
        offset += step;
    }
    if (leftLocal.size < rightSize) return -1;
    if (leftLocal.size > rightSize) return 1;
    return 0;
}

void InitValue(Value* value, const char* caller) {
    Value local {};
    local.parent = nullptr;
    local.root = nullptr;
    local.payload.uinteger = 0;
    local.type = TypeNull;
    RequireGuestWrite(value, local, caller);
}

void DestroyRootParam(RootParam* root, const char* caller);
void DestroyValue(Value* value, const char* caller);
void SetValue(Value* value, const Value* source, const char* caller, bool valueVerified = false);
void SetParent(Value* value, const Value* parent, const char* caller, bool valueVerified = false);

void CopyValue(Value* value, const Value* source, const char* caller, bool valueVerified = false) {
    if (!valueVerified) RequireGuestWritable(value, caller);
    const Value srcCheck = RequireGuestRead(source, caller);
    (void)srcCheck;
    InitValue(value, caller);
    try {
        SetValue(value, source, caller, true);
    } catch (...) {
        try {
            DestroyValue(value, caller);
        } catch (...) {
        }
        throw;
    }
}

struct ListNodeGuard {
    ListNode* node;
    const bool& valueConstructed;
    const bool& linked;
    const char* caller;

    ~ListNodeGuard() {
        if (linked || node == nullptr) return;
        try {
            if (valueConstructed) DestroyValue(MemberAddress<Value>(node, offsetof(ListNode, value)), caller);
            Release(node, caller);
        } catch (...) {
        }
    }
};

void WriteListNext(ListNode* node, ListNode* next, const char* caller) {
    RequireGuestWrite(MemberAddress<ListNode*>(node, offsetof(ListNode, next)), next, caller);
}

void WriteListPrevious(ListNode* node, ListNode* previous, const char* caller) {
    RequireGuestWrite(MemberAddress<ListNode*>(node, offsetof(ListNode, previous)), previous, caller);
}

ListNode* InsertBefore(Array* array, ListNode* where, const Value* value, const char* caller) {
    auto* node = static_cast<ListNode*>(AllocateRequired(sizeof(ListNode), caller));
    bool valueConstructed = false;
    bool linked = false;
    ListNodeGuard guard {node, valueConstructed, linked, caller};
    ListNode initNode {};
    initNode.value.type = TypeNull;
    RequireGuestWrite(node, initNode, caller);
    valueConstructed = true;
    Value* nodeValue = MemberAddress<Value>(node, offsetof(ListNode, value));
    if (value != nullptr) SetValue(nodeValue, value, caller, true);
    Array arrayLocal = RequireGuestRead(array, caller);
    ListNode whereLocal = RequireGuestRead(where, caller);
    ListNode* prevPtr = whereLocal.previous;
    ListNode prevLocal {};
    if (prevPtr != where) {
        prevLocal = RequireGuestRead(prevPtr, caller);
    }
    WriteListNext(node, where, caller);
    WriteListPrevious(node, prevPtr, caller);
    bool wherePrevWritten = false;
    bool whereNextWritten = false;
    bool prevNextWritten = false;
    try {
        if (prevPtr == where) {
            WriteListPrevious(where, node, caller);
            wherePrevWritten = true;
            WriteListNext(where, node, caller);
            whereNextWritten = true;
        } else {
            WriteListPrevious(where, node, caller);
            wherePrevWritten = true;
            WriteListNext(prevPtr, node, caller);
            prevNextWritten = true;
        }
        ++arrayLocal.size;
        RequireGuestWrite(array, arrayLocal, caller);
        linked = true;
    } catch (...) {
        if (prevNextWritten) {
            (void)WriteGuestBytes(MemberAddress<ListNode*>(prevPtr, offsetof(ListNode, next)), &prevLocal.next, sizeof(ListNode*));
        }
        if (whereNextWritten) {
            (void)WriteGuestBytes(MemberAddress<ListNode*>(where, offsetof(ListNode, next)), &whereLocal.next, sizeof(ListNode*));
        }
        if (wherePrevWritten) {
            (void)WriteGuestBytes(MemberAddress<ListNode*>(where, offsetof(ListNode, previous)), &whereLocal.previous, sizeof(ListNode*));
        }
        throw;
    }
    return node;
}

ListNode* Erase(Array* array, ListNode* node, const char* caller, bool arrayVerified = false) {
    (void)RequireGuestRead(array, caller);
    if (!arrayVerified) RequireGuestWritable(array, caller);
    ListNode nodeLocal = RequireGuestRead(node, caller);
    ListNode* next = nodeLocal.next;
    ListNode* prev = nodeLocal.previous;
    ListNode prevLocal = RequireGuestRead(prev, caller);
    if (next != prev) {
        (void)RequireGuestRead(next, caller);
    }
    if (prev == next) {
        prevLocal.next = next;
        prevLocal.previous = prev;
        RequireGuestWrite(prev, prevLocal, caller);
    } else {
        WriteListNext(prev, next, caller);
        try {
            WriteListPrevious(next, prev, caller);
        } catch (...) {
            (void)WriteGuestBytes(MemberAddress<ListNode*>(prev, offsetof(ListNode, next)), &prevLocal.next, sizeof(ListNode*));
            throw;
        }
    }
    DestroyValue(MemberAddress<Value>(node, offsetof(ListNode, value)), caller);
    Release(node, caller);
    Array arrayLocal = RequireGuestRead(array, caller);
    --arrayLocal.size;
    RequireGuestWrite(array, arrayLocal, caller);
    return next;
}

void ConstructArray(Array* array, const char* caller) {
    Array local {};
    local.head = nullptr;
    local.size = 0;
    RequireGuestWrite(array, local, caller);
    auto* head = static_cast<ListNode*>(AllocateRequired(sizeof(ListNode), caller));
    try {
        ListNode headLocal {};
        headLocal.next = head;
        headLocal.previous = head;
        RequireGuestWrite(head, headLocal, caller);
        local.head = head;
        RequireGuestWrite(array, local, caller);
    } catch (...) {
        Release(head, caller);
        throw;
    }
}

void ClearArray(Array* array, const char* caller) {
    Array arrayLocal = RequireGuestRead(array, caller);
    ListNode headLocal = RequireGuestRead(arrayLocal.head, caller);
    const ListNode savedHead = headLocal;
    ListNode* node = headLocal.next;
    headLocal.next = arrayLocal.head;
    headLocal.previous = arrayLocal.head;
    RequireGuestWrite(arrayLocal.head, headLocal, caller);
    try {
        arrayLocal.size = 0;
        RequireGuestWrite(array, arrayLocal, caller);
    } catch (...) {
        (void)WriteGuestBytes(arrayLocal.head, &savedHead, sizeof(savedHead));
        throw;
    }
    while (node != arrayLocal.head) {
        const ListNode nodeLocal = RequireGuestRead(node, caller);
        ListNode* next = nodeLocal.next;
        DestroyValue(MemberAddress<Value>(node, offsetof(ListNode, value)), caller);
        Release(node, caller);
        node = next;
    }
}

void DestroyArray(Array* array, const char* caller) {
    Array arrayLocal = RequireGuestRead(array, caller);
    ClearArray(array, caller);
    Release(arrayLocal.head, caller);
    arrayLocal.head = nullptr;
    arrayLocal.size = 0;
    RequireGuestWrite(array, arrayLocal, caller);
}

void AssignArray(Array* array, const Array* source, const char* caller) {
    if (array == source) {
        (void)RequireGuestRead(array, caller);
        return;
    }
    const Array dstLocal = RequireGuestRead(array, caller);
    const Array srcLocal = RequireGuestRead(source, caller);
    ListNode* target = RequireGuestRead(dstLocal.head, caller).next;
    const ListNode* item = RequireGuestRead(srcLocal.head, caller).next;
    for (; item != srcLocal.head && target != dstLocal.head;) {
        const ListNode itemLocal = RequireGuestRead(item, caller);
        const ListNode targetLocal = RequireGuestRead(target, caller);
        SetValue(MemberAddress<Value>(target, offsetof(ListNode, value)), MemberAddress<const Value>(item, offsetof(ListNode, value)), caller);
        item = itemLocal.next;
        target = targetLocal.next;
    }
    if (item == srcLocal.head) {
        if (target != dstLocal.head) RequireGuestWritable(array, caller);
        while (target != dstLocal.head) target = Erase(array, target, caller, true);
    } else {
        for (; item != srcLocal.head;) {
            const ListNode itemLocal = RequireGuestRead(item, caller);
            InsertBefore(array, dstLocal.head, MemberAddress<const Value>(item, offsetof(ListNode, value)), caller);
            item = itemLocal.next;
        }
    }
}

ListNode* ArrayAt(const Array* array, std::size_t index, const char* caller) {
    const Array arrayLocal = RequireGuestRead(array, caller);
    ListNode* node = RequireGuestRead(arrayLocal.head, caller).next;
    for (; index != 0; --index) node = RequireGuestRead(node, caller).next;
    return node;
}

TreeNode* Root(const Object* object, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    return RequireGuestRead(objectLocal.head, caller).parent;
}

TreeNode* Minimum(TreeNode* node, const char* caller) {
    for (;;) {
        const TreeNode current = RequireGuestRead(node, caller);
        const TreeNode left = RequireGuestRead(current.left, caller);
        if (left.isNil) return node;
        node = current.left;
    }
}

TreeNode* Maximum(TreeNode* node, const char* caller) {
    for (;;) {
        const TreeNode current = RequireGuestRead(node, caller);
        const TreeNode right = RequireGuestRead(current.right, caller);
        if (right.isNil) return node;
        node = current.right;
    }
}

TreeNode* Next(TreeNode* node, const char* caller) {
    const TreeNode current = RequireGuestRead(node, caller);
    const TreeNode right = RequireGuestRead(current.right, caller);
    if (!right.isNil) return Minimum(current.right, caller);
    TreeNode* parent = current.parent;
    for (;;) {
        const TreeNode parentLocal = RequireGuestRead(parent, caller);
        if (parentLocal.isNil || node != parentLocal.right) return parent;
        node = parent;
        parent = parentLocal.parent;
    }
}

TreeNode* ObjectAt(const Object* object, std::size_t index, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* node = RequireGuestRead(objectLocal.head, caller).left;
    for (; index != 0; --index) node = Next(node, caller);
    return node;
}

void ConstructObject(Object* object, const char* caller) {
    Object local {};
    local.head = nullptr;
    local.size = 0;
    RequireGuestWrite(object, local, caller);
    auto* head = static_cast<TreeNode*>(AllocateRequired(sizeof(TreeNode), caller));
    try {
        TreeNode headLocal {};
        headLocal.left = head;
        headLocal.parent = head;
        headLocal.right = head;
        headLocal.color = Black;
        headLocal.isNil = 1;
        RequireGuestWrite(head, headLocal, caller);
        local.head = head;
        RequireGuestWrite(object, local, caller);
    } catch (...) {
        Release(head, caller);
        throw;
    }
}

TreeNode* BuyNode(Object* object, const String* key, const Value* value, char color, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    auto* node = static_cast<TreeNode*>(AllocateRequired(sizeof(TreeNode), caller));
    try {
        TreeNode nodeLocal {};
        nodeLocal.left = objectLocal.head;
        nodeLocal.parent = objectLocal.head;
        nodeLocal.right = objectLocal.head;
        nodeLocal.color = color;
        nodeLocal.isNil = 0;
        RequireGuestWrite(node, nodeLocal, caller);
        String* nodeKey = MemberAddress<String>(node, offsetof(TreeNode, key));
        Value* nodeValue = MemberAddress<Value>(node, offsetof(TreeNode, value));
        ConstructString(nodeKey, caller);
        try {
            Assign(nodeKey, key, caller, true);
            if (value == nullptr) InitValue(nodeValue, caller);
            else CopyValue(nodeValue, value, caller, true);
        } catch (...) {
            try {
                DestroyString(nodeKey, caller);
            } catch (...) {
            }
            throw;
        }
    } catch (...) {
        Release(node, caller);
        throw;
    }
    return node;
}

void WriteNodeLeft(TreeNode* node, TreeNode* left, const char* caller) {
    RequireGuestWrite(MemberAddress<TreeNode*>(node, offsetof(TreeNode, left)), left, caller);
}

void WriteNodeParent(TreeNode* node, TreeNode* parent, const char* caller) {
    RequireGuestWrite(MemberAddress<TreeNode*>(node, offsetof(TreeNode, parent)), parent, caller);
}

void WriteNodeRight(TreeNode* node, TreeNode* right, const char* caller) {
    RequireGuestWrite(MemberAddress<TreeNode*>(node, offsetof(TreeNode, right)), right, caller);
}

void WriteNodeColor(TreeNode* node, char color, const char* caller) {
    RequireGuestWrite(MemberAddress<char>(node, offsetof(TreeNode, color)), color, caller);
}

void RotateLeft(Object* object, TreeNode* where, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    const TreeNode whereLocal = RequireGuestRead(where, caller);
    TreeNode* node = whereLocal.right;
    const TreeNode nodeLocal = RequireGuestRead(node, caller);
    WriteNodeRight(where, nodeLocal.left, caller);
    if (!RequireGuestRead(nodeLocal.left, caller).isNil) WriteNodeParent(nodeLocal.left, where, caller);
    WriteNodeParent(node, whereLocal.parent, caller);
    if (where == Root(object, caller)) {
        WriteNodeParent(objectLocal.head, node, caller);
    } else if (where == RequireGuestRead(whereLocal.parent, caller).left) {
        WriteNodeLeft(whereLocal.parent, node, caller);
    } else {
        WriteNodeRight(whereLocal.parent, node, caller);
    }
    WriteNodeLeft(node, where, caller);
    WriteNodeParent(where, node, caller);
}

void RotateRight(Object* object, TreeNode* where, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    const TreeNode whereLocal = RequireGuestRead(where, caller);
    TreeNode* node = whereLocal.left;
    const TreeNode nodeLocal = RequireGuestRead(node, caller);
    WriteNodeLeft(where, nodeLocal.right, caller);
    if (!RequireGuestRead(nodeLocal.right, caller).isNil) WriteNodeParent(nodeLocal.right, where, caller);
    WriteNodeParent(node, whereLocal.parent, caller);
    if (where == Root(object, caller)) {
        WriteNodeParent(objectLocal.head, node, caller);
    } else if (where == RequireGuestRead(whereLocal.parent, caller).right) {
        WriteNodeRight(whereLocal.parent, node, caller);
    } else {
        WriteNodeLeft(whereLocal.parent, node, caller);
    }
    WriteNodeRight(node, where, caller);
    WriteNodeParent(where, node, caller);
}

void Link(Object* object, bool addLeft, TreeNode* where, TreeNode* node, bool& linked, const char* caller) {
    Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* head = objectLocal.head;
    const TreeNode headLocal = RequireGuestRead(head, caller);
    WriteNodeParent(node, where, caller);
    const std::size_t oldSize = objectLocal.size;
    bool objectUpdated = false;
    bool whereUpdated = false;
    bool headParentUpdated = false;
    bool headLeftUpdated = false;
    bool headRightUpdated = false;
    try {
        ++objectLocal.size;
        RequireGuestWrite(object, objectLocal, caller);
        objectUpdated = true;
        if (where == head) {
            WriteNodeParent(head, node, caller);
            headParentUpdated = true;
            WriteNodeLeft(head, node, caller);
            headLeftUpdated = true;
            WriteNodeRight(head, node, caller);
            headRightUpdated = true;
            linked = true;
        } else if (addLeft) {
            WriteNodeLeft(where, node, caller);
            whereUpdated = true;
            if (where == headLocal.left) {
                WriteNodeLeft(head, node, caller);
                headLeftUpdated = true;
            }
            linked = true;
        } else {
            WriteNodeRight(where, node, caller);
            whereUpdated = true;
            if (where == headLocal.right) {
                WriteNodeRight(head, node, caller);
                headRightUpdated = true;
            }
            linked = true;
        }
    } catch (...) {
        if (!linked) {
            if (headRightUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, right)), &headLocal.right, sizeof(TreeNode*));
            if (headLeftUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, left)), &headLocal.left, sizeof(TreeNode*));
            if (headParentUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, parent)), &headLocal.parent, sizeof(TreeNode*));
            if (whereUpdated) {
                const std::size_t childOffset = addLeft ? offsetof(TreeNode, left) : offsetof(TreeNode, right);
                (void)WriteGuestBytes(MemberAddress<TreeNode*>(where, childOffset), &head, sizeof(TreeNode*));
            }
            if (objectUpdated) {
                objectLocal.size = oldSize;
                (void)WriteGuestBytes(object, &objectLocal, sizeof(objectLocal));
            }
        }
        throw;
    }
    TreeNode* current = node;
    for (;;) {
        TreeNode* parent = RequireGuestRead(current, caller).parent;
        const TreeNode parentLocal = RequireGuestRead(parent, caller);
        if (parentLocal.color != Red) break;
        TreeNode* grandparent = parentLocal.parent;
        const TreeNode grandparentLocal = RequireGuestRead(grandparent, caller);
        if (parent == grandparentLocal.left) {
            TreeNode* uncle = grandparentLocal.right;
            if (RequireGuestRead(uncle, caller).color == Red) {
                WriteNodeColor(parent, Black, caller);
                WriteNodeColor(uncle, Black, caller);
                WriteNodeColor(grandparent, Red, caller);
                current = grandparent;
            } else {
                if (current == parentLocal.right) {
                    current = parent;
                    RotateLeft(object, current, caller);
                }
                TreeNode* updatedParent = RequireGuestRead(current, caller).parent;
                TreeNode* updatedGrandparent = RequireGuestRead(updatedParent, caller).parent;
                WriteNodeColor(updatedParent, Black, caller);
                WriteNodeColor(updatedGrandparent, Red, caller);
                RotateRight(object, updatedGrandparent, caller);
            }
        } else {
            TreeNode* uncle = grandparentLocal.left;
            if (RequireGuestRead(uncle, caller).color == Red) {
                WriteNodeColor(parent, Black, caller);
                WriteNodeColor(uncle, Black, caller);
                WriteNodeColor(grandparent, Red, caller);
                current = grandparent;
            } else {
                if (current == parentLocal.left) {
                    current = parent;
                    RotateRight(object, current, caller);
                }
                TreeNode* updatedParent = RequireGuestRead(current, caller).parent;
                TreeNode* updatedGrandparent = RequireGuestRead(updatedParent, caller).parent;
                WriteNodeColor(updatedParent, Black, caller);
                WriteNodeColor(updatedGrandparent, Red, caller);
                RotateLeft(object, updatedGrandparent, caller);
            }
        }
    }
    WriteNodeColor(Root(object, caller), Black, caller);
}

TreeNode* LowerBound(const Object* object, const String* key, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* where = objectLocal.head;
    TreeNode* node = Root(object, caller);
    for (;;) {
        const TreeNode nodeLocal = RequireGuestRead(node, caller);
        if (nodeLocal.isNil) break;
        if (Less(MemberAddress<const String>(node, offsetof(TreeNode, key)), key, caller)) {
            node = nodeLocal.right;
        } else {
            where = node;
            node = nodeLocal.left;
        }
    }
    return where;
}

TreeNode* Find(const Object* object, const String* key, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* where = LowerBound(object, key, caller);
    if (where == objectLocal.head || Less(key, MemberAddress<const String>(where, offsetof(TreeNode, key)), caller)) {
        return objectLocal.head;
    }
    return where;
}

TreeNode* LowerBoundGuestBytes(const Object* object, const char* key, std::size_t keySize, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* where = objectLocal.head;
    TreeNode* node = Root(object, caller);
    for (;;) {
        const TreeNode nodeLocal = RequireGuestRead(node, caller);
        if (nodeLocal.isNil) break;
        if (CompareGuestStringWithGuestBytes(MemberAddress<const String>(node, offsetof(TreeNode, key)), key, keySize, caller) < 0) {
            node = nodeLocal.right;
        } else {
            where = node;
            node = nodeLocal.left;
        }
    }
    return where;
}

TreeNode* FindGuestBytes(const Object* object, const char* key, std::size_t keySize, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* where = LowerBoundGuestBytes(object, key, keySize, caller);
    if (where == objectLocal.head || CompareGuestStringWithGuestBytes(MemberAddress<const String>(where, offsetof(TreeNode, key)), key, keySize, caller) != 0) {
        return objectLocal.head;
    }
    return where;
}

struct TreeNodeGuard {
    TreeNode* node;
    const bool& linked;
    const char* caller;

    ~TreeNodeGuard() {
        if (linked || node == nullptr) return;
        try {
            DestroyString(MemberAddress<String>(node, offsetof(TreeNode, key)), caller);
            DestroyValue(MemberAddress<Value>(node, offsetof(TreeNode, value)), caller);
            Release(node, caller);
        } catch (...) {
        }
    }
};

Value* Subscript(Object* object, const String* key, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* where = LowerBound(object, key, caller);
    if (where != objectLocal.head && !Less(key, MemberAddress<const String>(where, offsetof(TreeNode, key)), caller)) {
        return MemberAddress<Value>(where, offsetof(TreeNode, value));
    }
    TreeNode* parent = objectLocal.head;
    TreeNode* current = Root(object, caller);
    bool addLeft = true;
    for (;;) {
        const TreeNode currentLocal = RequireGuestRead(current, caller);
        if (currentLocal.isNil) break;
        parent = current;
        addLeft = Less(key, MemberAddress<const String>(current, offsetof(TreeNode, key)), caller);
        current = addLeft ? currentLocal.left : currentLocal.right;
    }
    TreeNode* node = BuyNode(object, key, nullptr, Red, caller);
    bool linked = false;
    TreeNodeGuard guard {node, linked, caller};
    Link(object, addLeft, parent, node, linked, caller);
    return MemberAddress<Value>(node, offsetof(TreeNode, value));
}

void EraseSubtree(TreeNode* node, const char* caller) {
    for (;;) {
        const TreeNode nodeLocal = RequireGuestRead(node, caller);
        if (nodeLocal.isNil) break;
        EraseSubtree(nodeLocal.right, caller);
        TreeNode* left = nodeLocal.left;
        DestroyString(MemberAddress<String>(node, offsetof(TreeNode, key)), caller);
        DestroyValue(MemberAddress<Value>(node, offsetof(TreeNode, value)), caller);
        Release(node, caller);
        node = left;
    }
}

void ClearObject(Object* object, const char* caller) {
    Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* const head = objectLocal.head;
    const TreeNode headLocal = RequireGuestRead(head, caller);
    TreeNode* const root = headLocal.parent;
    bool headParentUpdated = false;
    bool headLeftUpdated = false;
    bool headRightUpdated = false;
    try {
        WriteNodeParent(head, head, caller);
        headParentUpdated = true;
        WriteNodeLeft(head, head, caller);
        headLeftUpdated = true;
        WriteNodeRight(head, head, caller);
        headRightUpdated = true;
        objectLocal.size = 0;
        RequireGuestWrite(object, objectLocal, caller);
    } catch (...) {
        if (headRightUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, right)), &headLocal.right, sizeof(TreeNode*));
        if (headLeftUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, left)), &headLocal.left, sizeof(TreeNode*));
        if (headParentUpdated) (void)WriteGuestBytes(MemberAddress<TreeNode*>(head, offsetof(TreeNode, parent)), &headLocal.parent, sizeof(TreeNode*));
        throw;
    }
    EraseSubtree(root, caller);
}

void DestroyObject(Object* object, const char* caller) {
    Object objectLocal = RequireGuestRead(object, caller);
    ClearObject(object, caller);
    Release(objectLocal.head, caller);
    objectLocal.head = nullptr;
    objectLocal.size = 0;
    RequireGuestWrite(object, objectLocal, caller);
}

void ReleaseDetachedTreeNode(TreeNode* node, const char* caller) {
    TreeNode nodeLocal {};
    if (ReadGuestBytes(&nodeLocal, node, sizeof(nodeLocal))) {
        if (nodeLocal.key.capacity > InlineCapacity && nodeLocal.key.storage.pointer != nullptr) {
            try {
                Release(nodeLocal.key.storage.pointer, caller);
            } catch (...) {
            }
        }
        if (nodeLocal.value.type == TypeString && nodeLocal.value.payload.string != nullptr) {
            try {
                DestroyString(nodeLocal.value.payload.string, caller);
            } catch (...) {
            }
            try {
                Release(nodeLocal.value.payload.string, caller);
            } catch (...) {
            }
        } else if (nodeLocal.value.type == TypeArray && nodeLocal.value.payload.array != nullptr) {
            try {
                DestroyArray(nodeLocal.value.payload.array, caller);
            } catch (...) {
            }
            try {
                Release(nodeLocal.value.payload.array, caller);
            } catch (...) {
            }
        } else if (nodeLocal.value.type == TypeObject && nodeLocal.value.payload.object != nullptr) {
            try {
                DestroyObject(nodeLocal.value.payload.object, caller);
            } catch (...) {
            }
            try {
                Release(nodeLocal.value.payload.object, caller);
            } catch (...) {
            }
        }
        if (nodeLocal.value.root != nullptr) {
            try {
                DestroyRootParam(nodeLocal.value.root, caller);
            } catch (...) {
            }
            try {
                Release(nodeLocal.value.root, caller);
            } catch (...) {
            }
        }
    }
    try {
        Release(node, caller);
    } catch (...) {
    }
}

TreeNode* CopySubtree(Object* object, const TreeNode* source, TreeNode* where, std::size_t& copiedCount, bool& sourceMutated, const char* caller) {
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* result = objectLocal.head;
    const TreeNode srcLocal = RequireGuestRead(source, caller);
    if (srcLocal.isNil) return result;
    TreeNode* node = BuyNode(object, MemberAddress<const String>(source, offsetof(TreeNode, key)),
                             MemberAddress<const Value>(source, offsetof(TreeNode, value)), srcLocal.color, caller);
    result = node;
    TreeNode* left = objectLocal.head;
    TreeNode* right = objectLocal.head;
    try {
        WriteNodeParent(node, where, caller);
        const TreeNode srcAfterBuy = RequireGuestRead(source, caller);
        if (srcAfterBuy.left != srcLocal.left || srcAfterBuy.right != srcLocal.right ||
            srcAfterBuy.parent != srcLocal.parent || srcAfterBuy.color != srcLocal.color ||
            srcAfterBuy.isNil != srcLocal.isNil) {
            sourceMutated = true;
            ++copiedCount;
            return result;
        }
        left = CopySubtree(object, srcAfterBuy.left, node, copiedCount, sourceMutated, caller);
        WriteNodeLeft(node, left, caller);
        if (sourceMutated) {
            ++copiedCount;
            return result;
        }
        const TreeNode srcAfterLeft = RequireGuestRead(source, caller);
        if (srcAfterLeft.left != srcLocal.left || srcAfterLeft.right != srcLocal.right ||
            srcAfterLeft.parent != srcLocal.parent || srcAfterLeft.color != srcLocal.color ||
            srcAfterLeft.isNil != srcLocal.isNil) {
            sourceMutated = true;
            ++copiedCount;
            return result;
        }
        right = CopySubtree(object, srcAfterLeft.right, node, copiedCount, sourceMutated, caller);
        WriteNodeRight(node, right, caller);
    } catch (...) {
        if (right != objectLocal.head) {
            try {
                EraseSubtree(right, caller);
            } catch (...) {
            }
        }
        if (left != objectLocal.head) {
            try {
                EraseSubtree(left, caller);
            } catch (...) {
            }
        }
        ReleaseDetachedTreeNode(node, caller);
        throw;
    }
    ++copiedCount;
    return result;
}

void AssignObject(Object* object, const Object* source, const char* caller) {
    if (object == source) {
        (void)RequireGuestRead(object, caller);
        return;
    }
    Object dstLocal = RequireGuestRead(object, caller);
    (void)RequireGuestRead(source, caller);
    ClearObject(object, caller);
    TreeNode* root = dstLocal.head;
    bool sentinelLinked = false;
    bool published = false;
    try {
        constexpr std::size_t MaxCopyAttempts = 4;
        std::size_t copiedCount = 0;
        bool stable = false;
        for (std::size_t attempt = 0; attempt < MaxCopyAttempts; ++attempt) {
            const Object srcBefore = RequireGuestRead(source, caller);
            TreeNode* const srcRootBefore = RequireGuestRead(srcBefore.head, caller).parent;
            copiedCount = 0;
            bool sourceMutated = false;
            root = CopySubtree(object, srcRootBefore, dstLocal.head, copiedCount, sourceMutated, caller);
            const Object srcAfter = RequireGuestRead(source, caller);
            TreeNode* const srcRootAfter = RequireGuestRead(srcAfter.head, caller).parent;
            const bool mutated = sourceMutated || srcAfter.head != srcBefore.head ||
                                 srcRootAfter != srcRootBefore || srcAfter.size != srcBefore.size ||
                                 copiedCount != srcAfter.size;
            if (!mutated) {
                stable = true;
                break;
            }
            if (root != dstLocal.head) {
                TreeNode* const staleRoot = root;
                root = dstLocal.head;
                EraseSubtree(staleRoot, caller);
            }
        }
        if (!stable) {
            throw std::runtime_error("sce::Json: source object mutated during assignment");
        }
        TreeNode* leftMost = dstLocal.head;
        TreeNode* rightMost = dstLocal.head;
        if (!RequireGuestRead(root, caller).isNil) {
            leftMost = Minimum(root, caller);
            rightMost = Maximum(root, caller);
        }
        RequireGuestWritable(dstLocal.head, caller);
        sentinelLinked = true;
        WriteNodeParent(dstLocal.head, root, caller);
        WriteNodeLeft(dstLocal.head, leftMost, caller);
        WriteNodeRight(dstLocal.head, rightMost, caller);
        dstLocal.size = copiedCount;
        RequireGuestWrite(object, dstLocal, caller);
        published = true;
    } catch (...) {
        bool detached = !sentinelLinked;
        if (sentinelLinked) {
            try {
                WriteNodeParent(dstLocal.head, dstLocal.head, caller);
                WriteNodeLeft(dstLocal.head, dstLocal.head, caller);
                WriteNodeRight(dstLocal.head, dstLocal.head, caller);
                detached = true;
            } catch (...) {
            }
        }
        try {
            dstLocal.size = 0;
            RequireGuestWrite(object, dstLocal, caller);
        } catch (...) {
        }
        if (!published && detached && root != dstLocal.head) {
            try {
                EraseSubtree(root, caller);
            } catch (...) {
            }
        }
        throw;
    }
}

void SetType(Value* value, ValueType type, const char* caller, bool valueVerified = false) {
    (void)valueVerified;
    Value local = RequireGuestRead(value, caller);
    if (local.type == type) return;
    const ValueType oldType = local.type;
    String* const oldString = oldType == TypeString ? local.payload.string : nullptr;
    Array* const oldArray = oldType == TypeArray ? local.payload.array : nullptr;
    Object* const oldObject = oldType == TypeObject ? local.payload.object : nullptr;
    local.type = TypeNull;
    local.payload.uinteger = 0;
    RequireGuestWrite(value, local, caller);
    if (oldString != nullptr) {
        DestroyString(oldString, caller);
        Release(oldString, caller);
    } else if (oldArray != nullptr) {
        DestroyArray(oldArray, caller);
        Release(oldArray, caller);
    } else if (oldObject != nullptr) {
        DestroyObject(oldObject, caller);
        Release(oldObject, caller);
    }
    switch (type) {
    case TypeBoolean:
        local.payload.boolean = false;
        break;
    case TypeInteger:
        local.payload.integer = 0;
        break;
    case TypeUInteger:
        local.payload.uinteger = 0;
        break;
    case TypeReal:
        local.payload.real = 0.0;
        break;
    case TypeString:
        if (auto* text = static_cast<String*>(Allocate(sizeof(String), caller))) {
            try {
                ConstructString(text, caller);
            } catch (...) {
                Release(text, caller);
                throw;
            }
            local.payload.string = text;
        }
        break;
    case TypeArray:
        if (auto* array = static_cast<Array*>(Allocate(sizeof(Array), caller))) {
            try {
                ConstructArray(array, caller);
            } catch (...) {
                Release(array, caller);
                throw;
            }
            local.payload.array = array;
        }
        break;
    case TypeObject:
        if (auto* object = static_cast<Object*>(Allocate(sizeof(Object), caller))) {
            try {
                ConstructObject(object, caller);
            } catch (...) {
                Release(object, caller);
                throw;
            }
            local.payload.object = object;
        }
        break;
    default:
        break;
    }
    local.type = type;
    try {
        RequireGuestWrite(value, local, caller);
    } catch (...) {
        if (type == TypeString && local.payload.string != nullptr) {
            try {
                DestroyString(local.payload.string, caller);
            } catch (...) {
            }
            try {
                Release(local.payload.string, caller);
            } catch (...) {
            }
        } else if (type == TypeArray && local.payload.array != nullptr) {
            try {
                DestroyArray(local.payload.array, caller);
            } catch (...) {
            }
            try {
                Release(local.payload.array, caller);
            } catch (...) {
            }
        } else if (type == TypeObject && local.payload.object != nullptr) {
            try {
                DestroyObject(local.payload.object, caller);
            } catch (...) {
            }
            try {
                Release(local.payload.object, caller);
            } catch (...) {
            }
        }
        throw;
    }
}

void SetBoolean(Value* value, bool source, const char* caller, bool valueVerified = false) {
    SetType(value, TypeBoolean, caller, valueVerified);
    Value local = RequireGuestRead(value, caller);
    local.payload.boolean = source;
    RequireGuestWrite(value, local, caller);
}

void SetInteger(Value* value, std::int64_t source, const char* caller, bool valueVerified = false) {
    SetType(value, TypeInteger, caller, valueVerified);
    Value local = RequireGuestRead(value, caller);
    local.payload.integer = source;
    RequireGuestWrite(value, local, caller);
}

void SetUInteger(Value* value, std::uint64_t source, const char* caller, bool valueVerified = false) {
    SetType(value, TypeUInteger, caller, valueVerified);
    Value local = RequireGuestRead(value, caller);
    local.payload.uinteger = source;
    RequireGuestWrite(value, local, caller);
}

void SetReal(Value* value, double source, const char* caller, bool valueVerified = false) {
    SetType(value, TypeReal, caller, valueVerified);
    Value local = RequireGuestRead(value, caller);
    local.payload.real = source;
    RequireGuestWrite(value, local, caller);
}

const void* OwnedPayload(const Value& local) {
    if (local.type == TypeString) return local.payload.string;
    if (local.type == TypeArray) return local.payload.array;
    if (local.type == TypeObject) return local.payload.object;
    return nullptr;
}

bool OwnsPayload(const Value* owner, const void* payload, const char* caller) {
    const Value local = RequireGuestRead(owner, caller);
    if (OwnedPayload(local) == payload) return true;
    if (local.type == TypeArray && local.payload.array != nullptr) {
        ListNode* const head = RequireGuestRead(local.payload.array, caller).head;
        for (ListNode* node = RequireGuestRead(head, caller).next; node != head; node = RequireGuestRead(node, caller).next) {
            if (OwnsPayload(MemberAddress<const Value>(node, offsetof(ListNode, value)), payload, caller)) return true;
        }
    } else if (local.type == TypeObject && local.payload.object != nullptr) {
        TreeNode* const head = RequireGuestRead(local.payload.object, caller).head;
        for (TreeNode* node = RequireGuestRead(head, caller).left; node != head; node = Next(node, caller)) {
            if (MemberAddress<const String>(node, offsetof(TreeNode, key)) == payload) return true;
            if (OwnsPayload(MemberAddress<const Value>(node, offsetof(TreeNode, value)), payload, caller)) return true;
        }
    }
    return false;
}

// The source lives inside the value being replaced, so replacing the value would free it mid-copy.
bool NestedPayload(const Value* value, const void* payload, const char* caller) {
    return OwnedPayload(RequireGuestRead(value, caller)) != payload && OwnsPayload(value, payload, caller);
}

struct DetachedValue {
    Value* value;
    const char* caller;
    int unwinding;

    explicit DetachedValue(const char* callerName)
        : value(nullptr), caller(callerName), unwinding(std::uncaught_exceptions()) {
        Value* fresh = static_cast<Value*>(AllocateRequired(sizeof(Value), caller));
        try {
            InitValue(fresh, caller);
        } catch (...) {
            Release(fresh, caller);
            throw;
        }
        value = fresh;
    }
    DetachedValue(const DetachedValue&) = delete;
    DetachedValue& operator=(const DetachedValue&) = delete;

    ~DetachedValue() noexcept(false) {
        Value* const owned = value;
        value = nullptr;
        try {
            DestroyValue(owned, caller);
            Release(owned, caller);
        } catch (...) {
            // Keep the first error when a copy step already threw.
            if (std::uncaught_exceptions() == unwinding) throw;
        }
    }
};

void SetString(Value* value, const String* source, const char* caller, bool valueVerified = false) {
    const String srcCheck = RequireGuestRead(source, caller);
    ValidateStringSnapshot(srcCheck, caller);
    if (srcCheck.size != 0 && !ProbeGuestReadable(StringDataAddress(source, srcCheck), srcCheck.size)) {
        RaiseGuestFault(caller, __FILE__, __LINE__);
    }
    if (NestedPayload(value, source, caller)) {
        DetachedValue copy(caller);
        SetString(copy.value, source, caller, true);
        SetString(value, Required(RequireGuestRead(copy.value, caller).payload.string), caller, valueVerified);
        return;
    }
    SetType(value, TypeString, caller, valueVerified);
    const Value local = RequireGuestRead(value, caller);
    Assign(Required(local.payload.string), source, caller);
}

void SetArray(Value* value, const Array* source, const char* caller, bool valueVerified = false) {
    const Array srcCheck = RequireGuestRead(source, caller);
    (void)RequireGuestRead(srcCheck.head, caller);
    if (NestedPayload(value, source, caller)) {
        DetachedValue copy(caller);
        SetArray(copy.value, source, caller, true);
        SetArray(value, Required(RequireGuestRead(copy.value, caller).payload.array), caller, valueVerified);
        return;
    }
    SetType(value, TypeArray, caller, valueVerified);
    const Value local = RequireGuestRead(value, caller);
    AssignArray(Required(local.payload.array), source, caller);
}

void SetObject(Value* value, const Object* source, const char* caller, bool valueVerified = false) {
    const Object srcCheck = RequireGuestRead(source, caller);
    (void)RequireGuestRead(srcCheck.head, caller);
    if (NestedPayload(value, source, caller)) {
        DetachedValue copy(caller);
        SetObject(copy.value, source, caller, true);
        SetObject(value, Required(RequireGuestRead(copy.value, caller).payload.object), caller, valueVerified);
        return;
    }
    SetType(value, TypeObject, caller, valueVerified);
    const Value local = RequireGuestRead(value, caller);
    AssignObject(Required(local.payload.object), source, caller);
}

void SetValue(Value* value, const Value* source, const char* caller, bool valueVerified) {
    const Value srcLocal = RequireGuestRead(source, caller);
    switch (srcLocal.type) {
    case TypeNull:
        SetType(value, TypeNull, caller, valueVerified);
        break;
    case TypeBoolean:
        SetBoolean(value, srcLocal.payload.boolean, caller, valueVerified);
        break;
    case TypeInteger:
        SetInteger(value, srcLocal.payload.integer, caller, valueVerified);
        break;
    case TypeUInteger:
        SetUInteger(value, srcLocal.payload.uinteger, caller, valueVerified);
        break;
    case TypeReal:
        SetReal(value, srcLocal.payload.real, caller, valueVerified);
        break;
    case TypeString:
        SetString(value, Required(srcLocal.payload.string), caller, valueVerified);
        break;
    case TypeArray:
        SetArray(value, Required(srcLocal.payload.array), caller, valueVerified);
        break;
    case TypeObject:
        SetObject(value, Required(srcLocal.payload.object), caller, valueVerified);
        break;
    default:
        break;
    }
}

void ConstructRootParam(RootParam* root, const char* caller) {
    RequireGuestWritable(root, caller);
    auto* value = static_cast<Value*>(AllocateRequired(sizeof(Value), caller));
    try {
        InitValue(value, caller);
    } catch (...) {
        Release(value, caller);
        throw;
    }
    RootParam local {};
    local.callback = nullptr;
    local.context = nullptr;
    local.nullValue = value;
    try {
        RequireGuestWrite(root, local, caller);
    } catch (...) {
        DestroyValue(value, caller);
        Release(value, caller);
        throw;
    }
}

void DestroyRootParam(RootParam* root, const char* caller) {
    RootParam local = RequireGuestRead(root, caller);
    if (local.nullValue == nullptr) return;
    Value* const oldNullValue = local.nullValue;
    local.nullValue = nullptr;
    RequireGuestWrite(root, local, caller);
    DestroyValue(oldNullValue, caller);
    Release(oldNullValue, caller);
}

void DestroyValue(Value* value, const char* caller) {
    Value local = RequireGuestRead(value, caller);
    SetType(value, TypeNull, caller);
    local = RequireGuestRead(value, caller);
    if (local.root == nullptr) return;
    RootParam* const oldRoot = local.root;
    local.root = nullptr;
    RequireGuestWrite(value, local, caller);
    DestroyRootParam(oldRoot, caller);
    Release(oldRoot, caller);
}

void SetParent(Value* value, const Value* parent, const char* caller, bool valueVerified) {
    (void)valueVerified;
    Value local = RequireGuestRead(value, caller);
    local.parent = parent;
    RequireGuestWrite(value, local, caller);
    if (parent == nullptr) {
        if (local.root == nullptr) {
            auto* root = static_cast<RootParam*>(AllocateRequired(sizeof(RootParam), caller));
            try {
                ConstructRootParam(root, caller);
            } catch (...) {
                Release(root, caller);
                throw;
            }
            local.root = root;
            RequireGuestWrite(value, local, caller);
            const RootParam rootLocal = RequireGuestRead(root, caller);
            SetParent(rootLocal.nullValue, value, caller, true);
        }
        RootParam rootLocal = RequireGuestRead(local.root, caller);
        rootLocal.context = nullptr;
        rootLocal.callback = nullptr;
        RequireGuestWrite(local.root, rootLocal, caller);
    } else if (local.root != nullptr) {
        RootParam* const oldRoot = local.root;
        local.root = nullptr;
        RequireGuestWrite(value, local, caller);
        DestroyRootParam(oldRoot, caller);
        Release(oldRoot, caller);
    }
}

const Value* RootOf(const Value* value, const char* caller) {
    const Value* current = value;
    for (;;) {
        const Value local = RequireGuestRead(current, caller);
        if (local.parent == nullptr) return current;
        current = local.parent;
    }
}

const Value* NullAccess(const Value* value, ValueType requested, const char* caller) {
    const Value local = RequireGuestRead(value, caller);
    if (local.type != TypeNull) return nullptr;
    const Value* root = RootOf(value, caller);
    const Value rootLocal = RequireGuestRead(root, caller);
    if (rootLocal.root == nullptr) return nullptr;
    const RootParam rootParam = RequireGuestRead(rootLocal.root, caller);
    if (rootParam.callback == nullptr) return nullptr;
    return &rootParam.callback(requested, local.parent, rootParam.context);
}

const Value* Missing(const Value* value, const char* caller) {
    const Value* root = RootOf(value, caller);
    if (root != nullptr) {
        const Value rootLocal = RequireGuestRead(root, caller);
        if (rootLocal.root != nullptr) {
            const RootParam rootParam = RequireGuestRead(rootLocal.root, caller);
            return rootParam.nullValue;
        }
    }
    return &fallbackValue;
}

const Value* ValueAt(const Value* value, std::size_t index, const char* caller) {
    const Value local = RequireGuestRead(value, caller);
    if (local.type == TypeArray) {
        const Array* array = Required(local.payload.array);
        if (index < RequireGuestRead(array, caller).size) {
            return MemberAddress<const Value>(ArrayAt(array, index, caller), offsetof(ListNode, value));
        }
    }
    if (local.type == TypeObject) {
        const Object* object = Required(local.payload.object);
        if (index < RequireGuestRead(object, caller).size) {
            return MemberAddress<const Value>(ObjectAt(object, index, caller), offsetof(TreeNode, value));
        }
    }
    return nullptr;
}

const Value* ValueFor(const Value* value, const String* key, const char* caller) {
    const Value local = RequireGuestRead(value, caller);
    const String keyCheck = RequireGuestRead(key, caller);
    ValidateStringSnapshot(keyCheck, caller);
    if (local.type != TypeObject) return nullptr;
    const Object* object = Required(local.payload.object);
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* node = Find(object, key, caller);
    if (node == objectLocal.head) return nullptr;
    return MemberAddress<const Value>(node, offsetof(TreeNode, value));
}

const Value* ValueForGuestBytes(const Value* value, const char* key, std::size_t keySize, const char* caller) {
    const Value local = RequireGuestRead(value, caller);
    if (local.type != TypeObject) return nullptr;
    const Object* object = Required(local.payload.object);
    const Object objectLocal = RequireGuestRead(object, caller);
    TreeNode* node = FindGuestBytes(object, key, keySize, caller);
    if (node == objectLocal.head) return nullptr;
    return MemberAddress<const Value>(node, offsetof(TreeNode, value));
}

void AppendReal(String* out, double value, const char* caller, bool outVerified = false) {
    char buffer[512]{};
    std::size_t length = 0;
    if (std::isnan(value)) {
        std::memcpy(buffer, "nan", 3);
        length = 3;
    } else {
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, 6);
        if (result.ec != std::errc()) throw std::runtime_error("sce::Json: real formatting failed");
        length = static_cast<std::size_t>(result.ptr - buffer);
    }
    if (length > 255) length = 255;
    buffer[length] = '\0';
    char* point = std::strchr(buffer, '.');
    if (point != nullptr) {
        for (const char* digit = point + 1; *digit != '\0'; ++digit) {
            if (*digit != '0') point = nullptr;
        }
        if (point != nullptr) *point = '\0';
    }
    AppendHost(out, buffer, caller, outVerified);
}

template <typename T>
void AppendInteger(String* out, T value, const char* caller, bool outVerified = false) {
    char buffer[32]{};
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    AppendHost(out, buffer, static_cast<std::size_t>(result.ptr - buffer), caller, outVerified);
}

void ToString(const Value* value, String* out, const char* caller, bool outVerified = false) {
    const Value local = RequireGuestRead(value, caller);
    if (!outVerified) {
        (void)RequireGuestRead(out, caller);
        RequireGuestWritable(out, caller);
    }
    switch (local.type) {
    case TypeNull:
        AppendHost(out, "null", caller, true);
        break;
    case TypeBoolean:
        AppendHost(out, local.payload.boolean ? "true" : "false", caller, true);
        break;
    case TypeInteger:
        AppendInteger(out, local.payload.integer, caller, true);
        break;
    case TypeUInteger:
        AppendInteger(out, local.payload.uinteger, caller, true);
        break;
    case TypeReal:
        AppendReal(out, local.payload.real, caller, true);
        break;
    case TypeString: {
        const String* text = Required(local.payload.string);
        const String textLocal = RequireGuestRead(text, caller);
        ValidateStringSnapshot(textLocal, caller);
        AppendGuestBytes(out, StringDataAddress(text, textLocal), textLocal.size, caller, true);
        break;
    }
    case TypeArray:
        AppendHost(out, "array", caller, true);
        break;
    case TypeObject:
        AppendHost(out, "object", caller, true);
        break;
    default:
        break;
    }
}

void AppendEscaped(ChunkedStringWriter& writer, const String* text, const char* caller) {
    const String textLocal = RequireGuestRead(text, caller);
    ValidateStringSnapshot(textLocal, caller);
    const char* data = StringDataAddress(text, textLocal);
    char chunk[CopyChunkSize]{};
    std::size_t offset = 0;
    while (offset < textLocal.size) {
        const std::size_t step = std::min(textLocal.size - offset, sizeof(chunk));
        if (!ReadGuestBytes(chunk, data + offset, step)) RaiseGuestFault(caller, __FILE__, __LINE__);
        for (std::size_t index = 0; index < step; ++index) {
            const auto character = static_cast<unsigned char>(chunk[index]);
            switch (character) {
            case '\b':
                writer.Append("\\b", 2);
                break;
            case '\t':
                writer.Append("\\t", 2);
                break;
            case '\n':
                writer.Append("\\n", 2);
                break;
            case '\f':
                writer.Append("\\f", 2);
                break;
            case '\r':
                writer.Append("\\r", 2);
                break;
            case '"':
                writer.Append("\\\"", 2);
                break;
            case '/':
                writer.Append("\\/", 2);
                break;
            case '\\':
                writer.Append("\\\\", 2);
                break;
            default:
                if (character < 0x20 || character == 0x7f) {
                    static constexpr char Hex[] = "0123456789abcdef";
                    const char escape[6] = {'\\', 'u', '0', '0', Hex[character >> 4], Hex[character & 0xf]};
                    writer.Append(escape, sizeof(escape));
                } else {
                    writer.Push(static_cast<char>(character));
                }
                break;
            }
        }
        offset += step;
    }
}

void AppendQuoted(String* out, const String* text, const char* caller, bool outVerified = false) {
    if (!outVerified) {
        (void)RequireGuestRead(out, caller);
        RequireGuestWritable(out, caller);
    }
    ChunkedStringWriter writer {out, caller, true, {}, 0};
    writer.Push('"');
    AppendEscaped(writer, text, caller);
    writer.Push('"');
    writer.Flush();
}

int APS5_VABI DiscardSerialized(String&, void*) {
    return 0;
}

int Serialize(Value* value, String* out, SerializeCallback callback, void* context, Value* parent, const char* caller, bool outVerified = false) {
    if (!outVerified) {
        (void)RequireGuestRead(out, caller);
        RequireGuestWritable(out, caller);
    }
    if (callback == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    SetParent(value, parent, caller, true);
    const Value local = RequireGuestRead(value, caller);
    int result = 0;
    switch (local.type) {
    case TypeNull:
    case TypeBoolean:
    case TypeInteger:
    case TypeUInteger:
    case TypeReal:
        ToString(value, out, caller, true);
        result = callback(*out, context);
        break;
    case TypeString:
        AppendQuoted(out, Required(local.payload.string), caller, true);
        result = callback(*out, context);
        break;
    case TypeArray: {
        AppendHostChar(out, '[', caller, true);
        result = callback(*out, context);
        if (result < 0) break;
        const Array* array = Required(local.payload.array);
        const Array arrayLocal = RequireGuestRead(array, caller);
        ListNode* first = RequireGuestRead(arrayLocal.head, caller).next;
        for (ListNode* node = first; node != arrayLocal.head;) {
            const ListNode nodeLocal = RequireGuestRead(node, caller);
            if (node != first) AppendHostChar(out, ',', caller, true);
            result = Serialize(MemberAddress<Value>(node, offsetof(ListNode, value)), out, callback, context, value, caller, true);
            if (result < 0) break;
            node = nodeLocal.next;
        }
        if (result < 0) break;
        AppendHostChar(out, ']', caller, true);
        result = callback(*out, context);
        break;
    }
    case TypeObject: {
        AppendHostChar(out, '{', caller, true);
        result = callback(*out, context);
        if (result < 0) break;
        const Object* object = Required(local.payload.object);
        const Object objectLocal = RequireGuestRead(object, caller);
        TreeNode* first = RequireGuestRead(objectLocal.head, caller).left;
        for (TreeNode* node = first; node != objectLocal.head; node = Next(node, caller)) {
            if (node != first) AppendHostChar(out, ',', caller, true);
            AppendQuoted(out, MemberAddress<const String>(node, offsetof(TreeNode, key)), caller, true);
            AppendHostChar(out, ':', caller, true);
            result = Serialize(MemberAddress<Value>(node, offsetof(TreeNode, value)), out, callback, context, value, caller, true);
            if (result < 0) break;
        }
        if (result < 0) break;
        AppendHostChar(out, '}', caller, true);
        result = callback(*out, context);
        break;
    }
    default:
        break;
    }
    return result;
}

struct BufferReader {
    const char* base;
    std::size_t offset;
    std::size_t size;
    const char* caller;
    char cache[CopyChunkSize];
    std::size_t cachePosition;
    std::size_t cacheFilled;
    std::uint64_t cacheEpoch;
};

int APS5_VABI ReadBuffer(char& character, void* context) {
    auto* reader = static_cast<BufferReader*>(context);
    if (reader->cacheEpoch == allocatorCallbackEpoch && reader->cachePosition < reader->cacheFilled) {
        character = reader->cache[reader->cachePosition++];
        ++reader->offset;
        return 0;
    }
    reader->cachePosition = 0;
    reader->cacheFilled = 0;
    if (reader->offset == reader->size) return 0;
    const auto base = reinterpret_cast<std::uintptr_t>(reader->base);
    if (reader->offset > std::numeric_limits<std::uintptr_t>::max() - base) {
        RaiseGuestFault(reader->caller, __FILE__, __LINE__);
    }
    const std::size_t remaining = reader->size - reader->offset;
    const std::size_t step = std::min(remaining, sizeof(reader->cache));
    if (ReadGuestBytes(reader->cache, reinterpret_cast<const void*>(base + reader->offset), step)) {
        reader->cacheEpoch = allocatorCallbackEpoch;
        reader->cacheFilled = step;
        reader->cachePosition = 1;
        character = reader->cache[0];
        ++reader->offset;
        return 0;
    }
    char byte = 0;
    if (!ReadGuestBytes(&byte, reinterpret_cast<const void*>(base + reader->offset), 1)) {
        RaiseGuestFault(reader->caller, __FILE__, __LINE__);
    }
    ++reader->offset;
    character = byte;
    return 0;
}

struct FileReader {
    FileStream* file;
    char* buffer;
    std::size_t bufferSize;
    char* data;
    std::size_t filled;
    std::size_t position;
    const char* caller;
};

int APS5_VABI ReadFile(char& character, void* context) {
    auto* reader = static_cast<FileReader*>(context);
    if (reader->file == nullptr) return ErrorFileOpen;
    if (reader->position == reader->filled) {
        const std::size_t count = fread_nid_postfix(reader->buffer, 1, reader->bufferSize, reader->file);
        if (count == 0) {
            character = '\0';
            return 0;
        }
        reader->position = 0;
        reader->filled = count;
    }
    char byte = 0;
    if (!ReadGuestBytes(&byte, reader->data + reader->position, 1)) {
        RaiseGuestFault(reader->caller, __FILE__, __LINE__);
    }
    ++reader->position;
    character = byte;
    return 0;
}

struct GuestInputStreamScope {
    InputStream* guest;
    InputStream local;
    const char* caller;
    bool committed = false;

    static constexpr std::size_t StateOffset = offsetof(InputStream, character);
    static constexpr std::size_t StateSize = offsetof(InputStream, pushedBack) + sizeof(bool) - StateOffset;

    void SyncToGuest() {
        if (guest == nullptr || !WriteGuestBytes(MemberAddress<char>(guest, StateOffset), MemberAddress<const char>(&local, StateOffset), StateSize)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
    }

    static int APS5_VABI ReadProxy(char& character, void* context) {
        auto* scope = static_cast<GuestInputStreamScope*>(context);
        const InputStream before = RequireGuestRead(scope->guest, scope->caller);
        if (before.read == nullptr) RaiseGuestFault(scope->caller, __FILE__, __LINE__);
        const int status = before.read(character, before.context);
        const InputStream after = RequireGuestRead(scope->guest, scope->caller);
        scope->local.pushedBack = after.pushedBack;
        return status;
    }

    GuestInputStreamScope(InputStream* stream, const char* callerName)
        : guest(stream), local(RequireGuestRead(stream, callerName)), caller(callerName) {
        RequireGuestWritable(guest, caller);
        local.read = ReadProxy;
        local.context = this;
    }
    GuestInputStreamScope(const GuestInputStreamScope&) = delete;
    GuestInputStreamScope& operator=(const GuestInputStreamScope&) = delete;

    void Commit() {
        SyncToGuest();
        committed = true;
    }

    ~GuestInputStreamScope() {
        if (committed) return;
        try {
            (void)WriteGuestBytes(MemberAddress<char>(guest, StateOffset), MemberAddress<const char>(&local, StateOffset), StateSize);
        } catch (...) {
        }
    }
};

int Get(InputStream& stream, const char* caller) {
    if (stream.pushedBack) {
        stream.pushedBack = false;
        if (stream.read == GuestInputStreamScope::ReadProxy) {
            static_cast<GuestInputStreamScope*>(stream.context)->SyncToGuest();
        }
        return stream.character;
    }
    if (stream.read == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    char character = static_cast<char>(0xff);
    stream.status = stream.read(character, stream.context);
    stream.character = static_cast<unsigned char>(character);
    if (stream.read == GuestInputStreamScope::ReadProxy) {
        static_cast<GuestInputStreamScope*>(stream.context)->SyncToGuest();
    }
    return stream.character;
}

void Unget(InputStream& stream) {
    stream.pushedBack = true;
    if (stream.read == GuestInputStreamScope::ReadProxy) {
        static_cast<GuestInputStreamScope*>(stream.context)->SyncToGuest();
    }
}

bool BufferExhausted(const InputStream& stream) {
    if (stream.read != ReadBuffer || stream.pushedBack) return false;
    const auto* reader = static_cast<const BufferReader*>(stream.context);
    return reader->offset == reader->size;
}

void SkipWhitespace(InputStream& stream, const char* caller) {
    for (;;) {
        const int character = Get(stream, caller);
        if (stream.status < 0) return;
        if (character != ' ' && character != '\t' && character != '\n' && character != '\r') {
            Unget(stream);
            return;
        }
    }
}

bool Expect(InputStream& stream, int expected, const char* caller) {
    SkipWhitespace(stream, caller);
    if (stream.status < 0) return false;
    const int character = Get(stream, caller);
    if (stream.status < 0) return false;
    if (character != expected) {
        Unget(stream);
        return false;
    }
    return true;
}

bool ExpectLiteral(InputStream& stream, const char* literal, const char* caller) {
    for (; *literal != '\0'; ++literal) {
        const int character = Get(stream, caller);
        if (stream.status < 0) return false;
        if (character != *literal) {
            Unget(stream);
            return false;
        }
    }
    return true;
}

int ParseQuadHex(InputStream& stream, const char* caller) {
    int result = 0;
    for (int index = 0; index < 4; ++index) {
        int digit = Get(stream, caller);
        if (stream.status < 0) return -1;
        if (digit == -1) return -1;
        if (digit >= '0' && digit <= '9') {
            digit -= '0';
        } else if (digit >= 'A' && digit <= 'F') {
            digit -= 'A' - 10;
        } else if (digit >= 'a' && digit <= 'f') {
            digit -= 'a' - 10;
        } else {
            Unget(stream);
            return -1;
        }
        result = result * 16 + digit;
    }
    return result;
}

bool ParseCodePointToWriter(ChunkedStringWriter& writer, InputStream& stream, const char* caller) {
    int codePoint = ParseQuadHex(stream, caller);
    if (codePoint == -1) return false;
    if (codePoint >= 0xd800 && codePoint <= 0xdfff) {
        if (codePoint >= 0xdc00) return false;
        if (Get(stream, caller) != '\\' || Get(stream, caller) != 'u') {
            Unget(stream);
            return false;
        }
        const int low = ParseQuadHex(stream, caller);
        if (low < 0xdc00 || low > 0xdfff) return false;
        codePoint = ((codePoint & 0x3ff) << 10) + 0x10000 + (low & 0x3ff);
    }
    if (codePoint < 0x80) {
        writer.Push(static_cast<char>(codePoint));
    } else if (codePoint < 0x800) {
        const char utf8[2] = {
            static_cast<char>(0xc0 | ((codePoint >> 6) & 0x1f)),
            static_cast<char>(0x80 | (codePoint & 0x3f)),
        };
        writer.Append(utf8, sizeof(utf8));
    } else if (codePoint < 0x10000) {
        const char utf8[3] = {
            static_cast<char>(0xe0 | ((codePoint >> 12) & 0xf)),
            static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)),
            static_cast<char>(0x80 | (codePoint & 0x3f)),
        };
        writer.Append(utf8, sizeof(utf8));
    } else {
        const char utf8[4] = {
            static_cast<char>(0xf0 | ((codePoint >> 18) & 0x7)),
            static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f)),
            static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)),
            static_cast<char>(0x80 | (codePoint & 0x3f)),
        };
        writer.Append(utf8, sizeof(utf8));
    }
    return true;
}

bool ParseCodePoint(String* out, InputStream& stream, const char* caller) {
    (void)RequireGuestRead(out, caller);
    RequireGuestWritable(out, caller);
    ChunkedStringWriter writer {out, caller, true, {}, 0};
    if (!ParseCodePointToWriter(writer, stream, caller)) return false;
    writer.Flush();
    return true;
}

bool ParseString(String* out, InputStream& stream, const char* caller, bool outVerified = false) {
    if (!outVerified) {
        (void)RequireGuestRead(out, caller);
        RequireGuestWritable(out, caller);
    }
    ChunkedStringWriter writer {out, caller, true, {}, 0};
    for (;;) {
        if (BufferExhausted(stream)) AllocationFailed();
        const int character = Get(stream, caller);
        if (stream.status < 0) {
            writer.Flush();
            return false;
        }
        if (character < 0x20) {
            Unget(stream);
            writer.Flush();
            return false;
        }
        if (character == '"') {
            writer.Flush();
            return true;
        }
        if (character != '\\') {
            writer.Push(static_cast<char>(character));
            continue;
        }
        const int escape = Get(stream, caller);
        if (stream.status < 0) {
            writer.Flush();
            return false;
        }
        switch (escape) {
        case '"':
            writer.Push('"');
            break;
        case '\\':
            writer.Push('\\');
            break;
        case '/':
            writer.Push('/');
            break;
        case 'b':
            writer.Push('\b');
            break;
        case 'f':
            writer.Push('\f');
            break;
        case 'n':
            writer.Push('\n');
            break;
        case 'r':
            writer.Push('\r');
            break;
        case 't':
            writer.Push('\t');
            break;
        case 'u':
            if (!ParseCodePointToWriter(writer, stream, caller)) {
                writer.Flush();
                return false;
            }
            break;
        default:
            writer.Flush();
            return false;
        }
    }
}

bool ParseValue(Value* value, InputStream& stream, Value* parent, std::size_t depth, const char* caller, bool valueVerified = false);

bool ParseStringValue(Value* value, InputStream& stream, Value* parent, const char* caller, bool valueVerified = false) {
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    SetType(value, TypeString, caller, true);
    SetParent(value, parent, caller, true);
    const Value local = RequireGuestRead(value, caller);
    return ParseString(Required(local.type == TypeString ? local.payload.string : nullptr), stream, caller, true);
}

bool ParseArray(Value* value, InputStream& stream, Value* parent, std::size_t depth, const char* caller, bool valueVerified = false) {
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    SetType(value, TypeArray, caller, true);
    SetParent(value, parent, caller, true);
    const Value local = RequireGuestRead(value, caller);
    Array* array = local.type == TypeArray ? local.payload.array : nullptr;
    if (Expect(stream, ']', caller)) return true;
    for (;;) {
        Array* targetArray = Required(array);
        const Array arrayLocal = RequireGuestRead(targetArray, caller);
        ListNode* lastNode = InsertBefore(targetArray, arrayLocal.head, nullptr, caller);
        if (!ParseValue(MemberAddress<Value>(lastNode, offsetof(ListNode, value)), stream, value, depth, caller, true)) return false;
        if (!Expect(stream, ',', caller)) return Expect(stream, ']', caller);
    }
}

bool ParseObject(Value* value, InputStream& stream, Value* parent, std::size_t depth, const char* caller, bool valueVerified = false) {
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    SetType(value, TypeObject, caller, true);
    SetParent(value, parent, caller, true);
    const Value local = RequireGuestRead(value, caller);
    Object* object = local.type == TypeObject ? local.payload.object : nullptr;
    if (Expect(stream, '}', caller)) return true;
    LocalString key(caller);
    for (;;) {
        if (!Expect(stream, '"', caller) || !ParseString(&key.value, stream, caller, true) || !Expect(stream, ':', caller)) return false;
        Value* member = Subscript(Required(object), &key.value, caller);
        if (!ParseValue(member, stream, value, depth, caller, true)) return false;
        key.Clear();
        if (!Expect(stream, ',', caller)) return Expect(stream, '}', caller);
    }
}

double ParseReal(const LocalString& text, const char* caller) {
    const char* point = std::localeconv()->decimal_point;
    const bool customPoint = point != nullptr && point[0] != '\0' && (point[0] != '.' || point[1] != '\0');
    const std::size_t pointLen = customPoint ? std::strlen(point) : 1;
    const char* data = StringDataAddress(&text.value, text.value);
    const int savedErrno = errno;
    double result = 0.0;
    if (text.value.size <= ScratchChunkSize) {
        char raw[ScratchChunkSize + 1]{};
        if (text.value.size > 0 && !ReadGuestBytes(raw, data, text.value.size)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        raw[text.value.size] = '\0';
        if (customPoint) {
            char localized[ScratchChunkSize + 32]{};
            std::size_t dst = 0;
            for (std::size_t i = 0; i < text.value.size; ++i) {
                if (raw[i] == '.') {
                    if (dst + pointLen >= sizeof(localized)) break;
                    std::memcpy(localized + dst, point, pointLen);
                    dst += pointLen;
                } else {
                    if (dst + 1 >= sizeof(localized)) break;
                    localized[dst++] = raw[i];
                }
            }
            localized[dst] = '\0';
            result = std::strtod(localized, nullptr);
        } else {
            result = std::strtod(raw, nullptr);
        }
        errno = savedErrno;
        return result;
    }
    constexpr std::size_t MaxSigDigits = 780;
    constexpr std::int64_t ExpClamp = 1000000;
    constexpr std::int64_t WideExpLimit = 1000000000000000000LL;
    char norm[1024]{};
    std::size_t outLen = 0;
    auto emitChar = [&](char ch) {
        if (outLen + 1 < sizeof(norm)) norm[outLen++] = ch;
    };
    auto emitPoint = [&]() {
        if (customPoint) {
            if (outLen + pointLen < sizeof(norm)) {
                std::memcpy(norm + outLen, point, pointLen);
                outLen += pointLen;
            }
        } else {
            emitChar('.');
        }
    };
    bool started = false;
    bool seenDot = false;
    bool seenNonZero = false;
    bool seenAnyDigit = false;
    bool stickyNonZero = false;
    bool inExp = false;
    bool expSignSeen = false;
    bool expNegative = false;
    bool expHasDigit = false;
    bool done = false;
    std::size_t sigDigits = 0;
    std::int64_t extraExp = 0;
    std::int64_t parsedExp = 0;
    char chunk[CopyChunkSize]{};
    std::size_t offset = 0;
    while (offset < text.value.size && !done) {
        const std::size_t step = std::min(text.value.size - offset, sizeof(chunk));
        if (!ReadGuestBytes(chunk, data + offset, step)) RaiseGuestFault(caller, __FILE__, __LINE__);
        for (std::size_t i = 0; i < step; ++i) {
            const char ch = chunk[i];
            if (!started) {
                started = true;
                if (ch == '-' || ch == '+') {
                    emitChar(ch);
                    continue;
                }
            }
            if (inExp) {
                if (!expSignSeen && !expHasDigit && (ch == '-' || ch == '+')) {
                    expSignSeen = true;
                    expNegative = ch == '-';
                    continue;
                }
                if (ch >= '0' && ch <= '9') {
                    expHasDigit = true;
                    const std::int64_t digit = ch - '0';
                    if (parsedExp < WideExpLimit) {
                        if (parsedExp > (WideExpLimit - digit) / 10) {
                            parsedExp = WideExpLimit;
                        } else {
                            parsedExp = parsedExp * 10 + digit;
                        }
                    }
                    continue;
                }
                done = true;
                break;
            }
            if (ch >= '0' && ch <= '9') {
                seenAnyDigit = true;
                if (!seenNonZero) {
                    if (ch == '0') {
                        if (seenDot && extraExp > -WideExpLimit) --extraExp;
                        continue;
                    }
                    seenNonZero = true;
                    if (seenDot && extraExp > -WideExpLimit) --extraExp;
                    emitChar(ch);
                    sigDigits = 1;
                    continue;
                }
                if (!seenDot && extraExp < WideExpLimit) ++extraExp;
                if (sigDigits < MaxSigDigits) {
                    if (sigDigits == 1) emitPoint();
                    emitChar(ch);
                    ++sigDigits;
                } else if (ch != '0') {
                    stickyNonZero = true;
                }
            } else if (ch == '.') {
                if (seenDot) {
                    done = true;
                    break;
                }
                seenDot = true;
            } else if (ch == 'e' || ch == 'E') {
                if (!seenAnyDigit) {
                    done = true;
                    break;
                }
                inExp = true;
            } else {
                done = true;
                break;
            }
        }
        offset += step;
    }
    if (!seenAnyDigit) {
        errno = savedErrno;
        return 0.0;
    }
    if (!seenNonZero) {
        emitChar('0');
    } else {
        if (stickyNonZero) {
            if (sigDigits == 1) emitPoint();
            emitChar('1');
        }
        const std::int64_t signedExp = expHasDigit ? (expNegative ? -parsedExp : parsedExp) : 0;
        const std::int64_t totalExp = std::clamp(extraExp + signedExp, -ExpClamp, ExpClamp);
        if (totalExp != 0) {
            emitChar('e');
            char expBuf[32]{};
            const auto expRes = std::to_chars(expBuf, expBuf + sizeof(expBuf), totalExp);
            const std::size_t expLen = static_cast<std::size_t>(expRes.ptr - expBuf);
            if (outLen + expLen < sizeof(norm)) {
                std::memcpy(norm + outLen, expBuf, expLen);
                outLen += expLen;
            }
        }
    }
    norm[outLen] = '\0';
    result = std::strtod(norm, nullptr);
    errno = savedErrno;
    return result;
}

bool ParseNumber(Value* value, InputStream& stream, Value* parent, const char* caller, bool valueVerified = false) {
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    LocalString text(caller);
    ChunkedStringWriter writer {&text.value, caller, true, {}, 0};
    bool hasChars = false;
    bool real = false;
    for (;;) {
        const int character = Get(stream, caller);
        if (stream.status < 0) return false;
        if (character >= '0' && character <= '9') {
            hasChars = true;
            writer.Push(static_cast<char>(character));
        } else if (character == '-' || character == '+' || character == '.' || character == 'e' || character == 'E') {
            if (hasChars) real = true;
            hasChars = true;
            writer.Push(static_cast<char>(character));
        } else {
            Unget(stream);
            break;
        }
    }
    writer.Flush();
    if (!real) {
        const char* data = StringDataAddress(&text.value, text.value);
        char first = '\0';
        if (text.value.size > 0 && !ReadGuestBytes(&first, data, 1)) {
            RaiseGuestFault(caller, __FILE__, __LINE__);
        }
        std::size_t offset = first == '-' ? 1 : 0;
        std::uint64_t magnitude = 0;
        char chunk[CopyChunkSize]{};
        while (offset < text.value.size) {
            const std::size_t step = std::min(text.value.size - offset, sizeof(chunk));
            if (!ReadGuestBytes(chunk, data + offset, step)) RaiseGuestFault(caller, __FILE__, __LINE__);
            for (std::size_t i = 0; i < step; ++i) {
                const std::uint64_t next = magnitude * 10 + static_cast<std::uint64_t>(static_cast<std::int64_t>(chunk[i] - '0'));
                if (next < magnitude) {
                    real = true;
                    break;
                }
                magnitude = next;
            }
            if (real) break;
            offset += step;
        }
        if (!real) {
            if (first == '-') {
                if (magnitude < 0x8000000000000000ull) {
                    SetInteger(value, static_cast<std::int64_t>(0 - magnitude), caller, true);
                    SetParent(value, parent, caller, true);
                    return true;
                }
            } else {
                SetUInteger(value, magnitude, caller, true);
                SetParent(value, parent, caller, true);
                return true;
            }
        }
    }
    SetReal(value, ParseReal(text, caller), caller, true);
    SetParent(value, parent, caller, true);
    return true;
}

bool ParseValue(Value* value, InputStream& stream, Value* parent, std::size_t depth, const char* caller, bool valueVerified) {
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    SkipWhitespace(stream, caller);
    if (stream.status < 0) return false;
    const int character = Get(stream, caller);
    if (stream.status < 0) return false;
    switch (character) {
    case 'n':
        if (!ExpectLiteral(stream, "ull", caller)) return false;
        SetType(value, TypeNull, caller, true);
        SetParent(value, parent, caller, true);
        return true;
    case 'f':
        if (!ExpectLiteral(stream, "alse", caller)) return false;
        SetBoolean(value, false, caller, true);
        SetParent(value, parent, caller, true);
        return true;
    case 't':
        if (!ExpectLiteral(stream, "rue", caller)) return false;
        SetBoolean(value, true, caller, true);
        SetParent(value, parent, caller, true);
        return true;
    case '"':
        return ParseStringValue(value, stream, parent, caller, true);
    case '[':
        if (depth >= MaxNestingDepth) return false;
        return ParseArray(value, stream, parent, depth + 1, caller, true);
    case '{':
        if (depth >= MaxNestingDepth) return false;
        return ParseObject(value, stream, parent, depth + 1, caller, true);
    default:
        Unget(stream);
        if ((character >= '0' && character <= '9') || character == '-') return ParseNumber(value, stream, parent, caller, true);
        return false;
    }
}

int Parse(Value* value, ParserReadCallback read, void* context, const char* caller, bool valueVerified = false) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    if (!valueVerified) {
        (void)RequireGuestRead(value, caller);
        RequireGuestWritable(value, caller);
    }
    if (read == nullptr) RaiseGuestFault(caller, __FILE__, __LINE__);
    InputStream stream {read, context, -1, 0, false};
    try {
        ParseCatchScope scope;
        if (ParseValue(value, stream, nullptr, 0, caller, true)) return 0;
        return stream.status < 0 ? stream.status : ErrorParse;
    } catch (const GuestFaultSignal& fault) {
        try {
            SetType(value, TypeNull, caller);
        } catch (...) {
        }
        RaiseGuestFault(fault.function, fault.file, fault.line);
    } catch (...) {
        SetType(value, TypeNull, caller);
        return ErrorNoMemory;
    }
}

void ReleaseShared(const char* caller) {
    if (_ZN3sce4Json5Value12s_nullstringE_nid_no_patch != nullptr) {
        DestroyString(_ZN3sce4Json5Value12s_nullstringE_nid_no_patch, caller);
        Release(_ZN3sce4Json5Value12s_nullstringE_nid_no_patch, caller);
        _ZN3sce4Json5Value12s_nullstringE_nid_no_patch = nullptr;
    }
    if (_ZN3sce4Json5Value11s_nullarrayE_nid_no_patch != nullptr) {
        DestroyArray(_ZN3sce4Json5Value11s_nullarrayE_nid_no_patch, caller);
        Release(_ZN3sce4Json5Value11s_nullarrayE_nid_no_patch, caller);
        _ZN3sce4Json5Value11s_nullarrayE_nid_no_patch = nullptr;
    }
    if (_ZN3sce4Json5Value12s_nullobjectE_nid_no_patch != nullptr) {
        DestroyObject(_ZN3sce4Json5Value12s_nullobjectE_nid_no_patch, caller);
        Release(_ZN3sce4Json5Value12s_nullobjectE_nid_no_patch, caller);
        _ZN3sce4Json5Value12s_nullobjectE_nid_no_patch = nullptr;
    }
    if (_ZN3sce4Json11s_initparamE_nid_no_patch != nullptr) {
        Release(_ZN3sce4Json11s_initparamE_nid_no_patch, caller);
        _ZN3sce4Json11s_initparamE_nid_no_patch = nullptr;
    }
}

int TerminateInitializer(Initializer* self, const char* caller) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    Initializer local = RequireGuestRead(self, caller);
    if (!local.initialized) return ErrorNotInitialized;
    RequireGuestWritable(self, caller);
    ReleaseShared(caller);
    local.initialized = false;
    RequireGuestWrite(self, local, caller);
    return 0;
}

int ParseFile(Value* value, const char* path, const char* caller) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    const InitParameter initParam = RequireGuestRead(_ZN3sce4Json11s_initparamE_nid_no_patch, caller);
    if (initParam.fileBufferSize == 0) return ErrorFileBufferSize;
    (void)RequireGuestRead(value, caller);
    RequireGuestWritable(value, caller);
    std::string hostPath;
    int pathError = 0;
    {
        ErrnoGuard guard;
        pathError = CopyGuestPath_nid_no_patch(path, hostPath);
    }
    if (pathError == 14) RaiseGuestFault(caller, __FILE__, __LINE__);
    if (pathError != 0) return ErrorFileOpen;
    try {
        ParseCatchScope scope;
        FileReader reader {};
        const std::size_t size = initParam.fileBufferSize;
        reader.buffer = static_cast<char*>(Allocate(size, caller));
        reader.caller = caller;
        if (reader.buffer != nullptr) {
            reader.bufferSize = size;
            reader.data = reader.buffer;
            reader.file = fopen_nid_postfix(hostPath.c_str(), "rb");
        }
        int result = 0;
        try {
            result = Parse(value, ReadFile, &reader, caller, true);
        } catch (...) {
            if (reader.file != nullptr) fclose_nid_postfix(reader.file);
            Release(reader.buffer, caller);
            throw;
        }
        if (reader.file != nullptr) fclose_nid_postfix(reader.file);
        Release(reader.buffer, caller);
        return result;
    } catch (const GuestFaultSignal& fault) {
        RaiseGuestFault(fault.function, fault.file, fault.line);
    } catch (...) {
        return ErrorNoMemory;
    }
}

}

extern "C" {

void* APS5_VABI _ZN3sce4Json6MallocEm_nid_no_patch(std::size_t size) {
    return Allocate(size, __func__);
}
APS5_EXPORT("Xzy0onDzSAc", _ZN3sce4Json6MallocEm_nid_no_patch);

void APS5_VABI _ZN3sce4Json4FreeEPv_nid_no_patch(void* pointer) {
    Release(pointer, __func__);
}
APS5_EXPORT("bnk+edDbqMk", _ZN3sce4Json4FreeEPv_nid_no_patch);

void APS5_VABI _ZN3sce4Json9RootParamC1Ev_nid_no_patch(RootParam* self) {
    ConstructRootParam(self, __func__);
}
APS5_EXPORT("Xkq8nvo4tKg", _ZN3sce4Json9RootParamC1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json9RootParamC2Ev_nid_no_patch(RootParam* self) {
    ConstructRootParam(self, __func__);
}
APS5_EXPORT("qDu+t28zExY", _ZN3sce4Json9RootParamC2Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json9RootParamD1Ev_nid_no_patch(RootParam* self) {
    DestroyRootParam(self, __func__);
}
APS5_EXPORT("vOTH9Iec7Yc", _ZN3sce4Json9RootParamD1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json9RootParamD2Ev_nid_no_patch(RootParam* self) {
    DestroyRootParam(self, __func__);
}
APS5_EXPORT("gyz287utQ6c", _ZN3sce4Json9RootParamD2Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json11InitializerC1Ev_nid_no_patch(Initializer* self) {
    const Initializer local {false};
    RequireGuestWrite(self, local, __func__);
}
APS5_EXPORT("cK6bYHf-Q5E", _ZN3sce4Json11InitializerC1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json11InitializerC2Ev_nid_no_patch(Initializer* self) {
    const Initializer local {false};
    RequireGuestWrite(self, local, __func__);
}
APS5_EXPORT("6qFqND4iwPA", _ZN3sce4Json11InitializerC2Ev_nid_no_patch);

int APS5_VABI _ZN3sce4Json11Initializer9terminateEv_nid_no_patch(Initializer* self) {
    return TerminateInitializer(self, __func__);
}
APS5_EXPORT("PR5k1penBLM", _ZN3sce4Json11Initializer9terminateEv_nid_no_patch);

void APS5_VABI _ZN3sce4Json11InitializerD1Ev_nid_no_patch(Initializer* self) {
    TerminateInitializer(self, __func__);
}
APS5_EXPORT("RujUxbr3haM", _ZN3sce4Json11InitializerD1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json11InitializerD2Ev_nid_no_patch(Initializer* self) {
    TerminateInitializer(self, __func__);
}
APS5_EXPORT("qQZGdYkEytk", _ZN3sce4Json11InitializerD2Ev_nid_no_patch);

int APS5_VABI _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch(Initializer* self, const InitParameter* parameter) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch != nullptr) return ErrorAlreadyInitialized;
    Initializer selfLocal = RequireGuestRead(self, __func__);
    if (selfLocal.initialized) return ErrorAlreadyInitialized;
    RequireGuestWritable(self, __func__);
    const InitParameter paramLocal = RequireGuestRead(parameter, __func__);
    auto* stored = static_cast<InitParameter*>(AllocateFrom(paramLocal, sizeof(InitParameter), __func__));
    InitParameter* requiredStored = Required(stored);
    void* pending = nullptr;
    try {
        RequireGuestWrite(requiredStored, paramLocal, __func__);
        _ZN3sce4Json11s_initparamE_nid_no_patch = requiredStored;
        auto* text = static_cast<String*>(pending = AllocateFrom(paramLocal, sizeof(String), __func__));
        ConstructString(Required(text), __func__);
        _ZN3sce4Json5Value12s_nullstringE_nid_no_patch = text;
        pending = nullptr;
        auto* array = static_cast<Array*>(pending = AllocateFrom(paramLocal, sizeof(Array), __func__));
        ConstructArray(Required(array), __func__);
        _ZN3sce4Json5Value11s_nullarrayE_nid_no_patch = array;
        pending = nullptr;
        auto* object = static_cast<Object*>(pending = AllocateFrom(paramLocal, sizeof(Object), __func__));
        ConstructObject(Required(object), __func__);
        _ZN3sce4Json5Value12s_nullobjectE_nid_no_patch = object;
        pending = nullptr;
        selfLocal.initialized = true;
        RequireGuestWrite(self, selfLocal, __func__);
    } catch (...) {
        try {
            if (pending != nullptr) Release(pending, __func__);
            if (_ZN3sce4Json11s_initparamE_nid_no_patch != nullptr) {
                ReleaseShared(__func__);
            } else {
                ReleaseFrom(paramLocal, requiredStored, __func__);
            }
        } catch (...) {
        }
        throw;
    }
    return 0;
}
APS5_EXPORT("Cxwy7wHq4J0", _ZN3sce4Json11Initializer10initializeEPKNS0_13InitParameterE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueD1Ev_nid_no_patch(Value* self) {
    DestroyValue(self, __func__);
}
APS5_EXPORT("WTtYf+cNnXI", _ZN3sce4Json5ValueD1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueD2Ev_nid_no_patch(Value* self) {
    DestroyValue(self, __func__);
}
APS5_EXPORT("0eUrW9JAxM0", _ZN3sce4Json5ValueD2Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1Ev_nid_no_patch(Value* self) {
    InitValue(self, __func__);
}
APS5_EXPORT("qBMjqyBn3OM", _ZN3sce4Json5ValueC1Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2Ev_nid_no_patch(Value* self) {
    InitValue(self, __func__);
}
APS5_EXPORT("-wa17B7TGnw", _ZN3sce4Json5ValueC2Ev_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1ENS0_9ValueTypeE_nid_no_patch(Value* self, ValueType type) {
    InitValue(self, __func__);
    SetType(self, type, __func__);
}
APS5_EXPORT("CbrT3dwDILo", _ZN3sce4Json5ValueC1ENS0_9ValueTypeE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2ENS0_9ValueTypeE_nid_no_patch(Value* self, ValueType type) {
    InitValue(self, __func__);
    SetType(self, type, __func__);
}
APS5_EXPORT("PWm9MyJJVqU", _ZN3sce4Json5ValueC2ENS0_9ValueTypeE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1Eb_nid_no_patch(Value* self, bool value) {
    InitValue(self, __func__);
    SetBoolean(self, value, __func__);
}
APS5_EXPORT("UeuWT+yNdCQ", _ZN3sce4Json5ValueC1Eb_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2Eb_nid_no_patch(Value* self, bool value) {
    InitValue(self, __func__);
    SetBoolean(self, value, __func__);
}
APS5_EXPORT("OK4Ot0ue7J0", _ZN3sce4Json5ValueC2Eb_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1El_nid_no_patch(Value* self, std::int64_t value) {
    InitValue(self, __func__);
    SetInteger(self, value, __func__);
}
APS5_EXPORT("0lLK8+kDqmE", _ZN3sce4Json5ValueC1El_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2El_nid_no_patch(Value* self, std::int64_t value) {
    InitValue(self, __func__);
    SetInteger(self, value, __func__);
}
APS5_EXPORT("EjxUpzR2Yx8", _ZN3sce4Json5ValueC2El_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1Em_nid_no_patch(Value* self, std::uint64_t value) {
    InitValue(self, __func__);
    SetUInteger(self, value, __func__);
}
APS5_EXPORT("x4AUdbhpRB0", _ZN3sce4Json5ValueC1Em_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2Em_nid_no_patch(Value* self, std::uint64_t value) {
    InitValue(self, __func__);
    SetUInteger(self, value, __func__);
}
APS5_EXPORT("cqucBPSeVDA", _ZN3sce4Json5ValueC2Em_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1Ed_nid_no_patch(Value* self, double value) {
    InitValue(self, __func__);
    SetReal(self, value, __func__);
}
APS5_EXPORT("sOmU4vnx3s0", _ZN3sce4Json5ValueC1Ed_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2Ed_nid_no_patch(Value* self, double value) {
    InitValue(self, __func__);
    SetReal(self, value, __func__);
}
APS5_EXPORT("23nm4oXHlfI", _ZN3sce4Json5ValueC2Ed_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1ERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(Value* self, const String* value) {
    RequireGuestWritable(self, __func__);
    const String srcCheck = RequireGuestRead(value, __func__);
    ValidateStringSnapshot(srcCheck, __func__);
    InitValue(self, __func__);
    SetString(self, value, __func__, true);
}
APS5_EXPORT("geskGcdamVE", _ZN3sce4Json5ValueC1ERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2ERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(Value* self, const String* value) {
    RequireGuestWritable(self, __func__);
    const String srcCheck = RequireGuestRead(value, __func__);
    ValidateStringSnapshot(srcCheck, __func__);
    InitValue(self, __func__);
    SetString(self, value, __func__, true);
}
APS5_EXPORT("QaLXUjWq5uw", _ZN3sce4Json5ValueC2ERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1ERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(Value* self, const Array* value) {
    RequireGuestWritable(self, __func__);
    (void)RequireGuestRead(value, __func__);
    InitValue(self, __func__);
    SetArray(self, value, __func__, true);
}
APS5_EXPORT("JGF+59cTHl0", _ZN3sce4Json5ValueC1ERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2ERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(Value* self, const Array* value) {
    RequireGuestWritable(self, __func__);
    (void)RequireGuestRead(value, __func__);
    InitValue(self, __func__);
    SetArray(self, value, __func__, true);
}
APS5_EXPORT("qwP9U9HsZ6k", _ZN3sce4Json5ValueC2ERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1ERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(Value* self, const Object* value) {
    RequireGuestWritable(self, __func__);
    (void)RequireGuestRead(value, __func__);
    InitValue(self, __func__);
    SetObject(self, value, __func__, true);
}
APS5_EXPORT("xxZjYrZssiI", _ZN3sce4Json5ValueC1ERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2ERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(Value* self, const Object* value) {
    RequireGuestWritable(self, __func__);
    (void)RequireGuestRead(value, __func__);
    InitValue(self, __func__);
    SetObject(self, value, __func__, true);
}
APS5_EXPORT("iATcGLFMLw4", _ZN3sce4Json5ValueC2ERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC1ERKS1__nid_no_patch(Value* self, const Value* value) {
    CopyValue(self, value, __func__);
}
APS5_EXPORT("fSb2oQTNrgA", _ZN3sce4Json5ValueC1ERKS1__nid_no_patch);

void APS5_VABI _ZN3sce4Json5ValueC2ERKS1__nid_no_patch(Value* self, const Value* value) {
    CopyValue(self, value, __func__);
}
APS5_EXPORT("TZyuFeGuw9Y", _ZN3sce4Json5ValueC2ERKS1__nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch(Value* self, ValueType type) {
    SetType(self, type, __func__);
}
APS5_EXPORT("IKQimvG9Wqs", _ZN3sce4Json5Value3setENS0_9ValueTypeE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setEb_nid_no_patch(Value* self, bool value) {
    SetBoolean(self, value, __func__);
}
APS5_EXPORT("5yHuiWXo2gg", _ZN3sce4Json5Value3setEb_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setEl_nid_no_patch(Value* self, std::int64_t value) {
    SetInteger(self, value, __func__);
}
APS5_EXPORT("QxVVYhP-mvg", _ZN3sce4Json5Value3setEl_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setEm_nid_no_patch(Value* self, std::uint64_t value) {
    SetUInteger(self, value, __func__);
}
APS5_EXPORT("SIe1ZmW7e7s", _ZN3sce4Json5Value3setEm_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setEd_nid_no_patch(Value* self, double value) {
    SetReal(self, value, __func__);
}
APS5_EXPORT("BSmWDIkV4w4", _ZN3sce4Json5Value3setEd_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(Value* self, const String* value) {
    SetString(self, value, __func__);
}
APS5_EXPORT("pcLFw6F9XHo", _ZN3sce4Json5Value3setERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch(Value* self, const Array* value) {
    SetArray(self, value, __func__);
}
APS5_EXPORT("I8H3EdOu8cw", _ZN3sce4Json5Value3setERKSt4listIS1_NS0_8StlAllocIS1_EEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch(Value* self, const Object* value) {
    SetObject(self, value, __func__);
}
APS5_EXPORT("kLzq1bVqeWg", _ZN3sce4Json5Value3setERKSt3mapISbIcSt11char_traitsIcENS0_8StlAllocIcEEES1_St4lessIS7_ENS5_ISt4pairIS7_S1_EEEE_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value3setERKS1__nid_no_patch(Value* self, const Value* value) {
    SetValue(self, value, __func__);
}
APS5_EXPORT("XL8+BUqjB1w", _ZN3sce4Json5Value3setERKS1__nid_no_patch);

Value* APS5_VABI _ZN3sce4Json5ValueaSERKS1__nid_no_patch(Value* self, const Value* value) {
    SetValue(self, value, __func__);
    return self;
}
APS5_EXPORT("4zrm6VrgIAw", _ZN3sce4Json5ValueaSERKS1__nid_no_patch);

bool APS5_VABI _ZNK3sce4Json5ValuecvbEv_nid_no_patch(const Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    switch (local.type) {
    case TypeNull:
        return false;
    case TypeBoolean:
        return local.payload.boolean;
    case TypeInteger:
        return local.payload.integer != 0;
    case TypeUInteger:
        return local.payload.uinteger != 0;
    case TypeReal:
        return local.payload.real != 0.0;
    case TypeString:
        return RequireGuestRead(Required(local.payload.string), __func__).size != 0;
    default:
        return true;
    }
}
APS5_EXPORT("a-aMMUXqrN0", _ZNK3sce4Json5ValuecvbEv_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value4swapERS1__nid_no_patch(Value* self, Value* other) {
    Value selfLocal = RequireGuestRead(self, __func__);
    Value otherLocal = RequireGuestRead(other, __func__);
    RequireGuestWritable(self, __func__);
    if (self == other) return;
    RequireGuestWritable(other, __func__);
    const ValueType type = selfLocal.type;
    selfLocal.type = otherLocal.type;
    otherLocal.type = type;
    const auto payload = selfLocal.payload;
    selfLocal.payload = otherLocal.payload;
    otherLocal.payload = payload;
    RequireGuestWrite(self, selfLocal, __func__);
    RequireGuestWrite(other, otherLocal, __func__);
}
APS5_EXPORT("9PqrCLfKZZI", _ZN3sce4Json5Value4swapERS1__nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value5clearEv_nid_no_patch(Value* self) {
    SetType(self, TypeNull, __func__);
}
APS5_EXPORT("FIjXN2TkuTs", _ZN3sce4Json5Value5clearEv_nid_no_patch);

int APS5_VABI _ZNK3sce4Json5Value5countEv_nid_no_patch(const Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    if (local.type == TypeArray) return static_cast<int>(RequireGuestRead(Required(local.payload.array), __func__).size);
    if (local.type == TypeObject) return static_cast<int>(RequireGuestRead(Required(local.payload.object), __func__).size);
    return 0;
}
APS5_EXPORT("RBw+4NukeGQ", _ZNK3sce4Json5Value5countEv_nid_no_patch);

ValueType APS5_VABI _ZNK3sce4Json5Value7getTypeEv_nid_no_patch(const Value* self) {
    return RequireGuestRead(self, __func__).type;
}
APS5_EXPORT("SHtAad20YYM", _ZNK3sce4Json5Value7getTypeEv_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5Value7getRootEv_nid_no_patch(const Value* self) {
    return RootOf(self, __func__);
}
APS5_EXPORT("47s0O9-6E-0", _ZNK3sce4Json5Value7getRootEv_nid_no_patch);

void APS5_VABI _ZN3sce4Json5Value9setParentEPKS1__nid_no_patch(Value* self, const Value* parent) {
    SetParent(self, parent, __func__);
}
APS5_EXPORT("M-tWavI4cgg", _ZN3sce4Json5Value9setParentEPKS1__nid_no_patch);

int APS5_VABI _ZN3sce4Json5Value21setNullAccessCallBackEPFRKS1_NS0_9ValueTypeEPS2_PvES6__nid_no_patch(Value* self, NullAccessCallback callback, void* context) {
    const Value local = RequireGuestRead(self, __func__);
    if (local.parent != nullptr || local.root == nullptr) return ErrorNotRoot;
    RootParam rootLocal = RequireGuestRead(local.root, __func__);
    rootLocal.callback = callback;
    rootLocal.context = context;
    RequireGuestWrite(local.root, rootLocal, __func__);
    return 0;
}
APS5_EXPORT("Xbl-LYVFNEE", _ZN3sce4Json5Value21setNullAccessCallBackEPFRKS1_NS0_9ValueTypeEPS2_PvES6__nid_no_patch);

void APS5_VABI _ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(const Value* self, String* out) {
    ToString(self, out, __func__);
}
APS5_EXPORT("RQpBshscViM", _ZNK3sce4Json5Value8toStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

int APS5_VABI _ZN3sce4Json5Value18serialize_internalERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8_PS1__nid_no_patch(Value* self, String* out, SerializeCallback callback, void* context, Value* parent) {
    return Serialize(self, out, callback, context, parent, __func__);
}
APS5_EXPORT("bkVdWPESKhQ", _ZN3sce4Json5Value18serialize_internalERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8_PS1__nid_no_patch);

int APS5_VABI _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8__nid_no_patch(Value* self, String* out, SerializeCallback callback, void* context) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    return Serialize(self, out, callback, context, nullptr, __func__);
}
APS5_EXPORT("HlDiu7tCnh8", _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEEPFiS7_PvES8__nid_no_patch);

int APS5_VABI _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(Value* self, String* out) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    return Serialize(self, out, DiscardSerialized, nullptr, nullptr, __func__);
}
APS5_EXPORT("GAccTNWvZ8o", _ZN3sce4Json5Value9serializeERSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

String* APS5_VABI _ZN3sce4Json5Value11referStringEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeString ? local.payload.string : nullptr;
}
APS5_EXPORT("m5J28iw-QPs", _ZN3sce4Json5Value11referStringEv_nid_no_patch);

Array* APS5_VABI _ZN3sce4Json5Value10referArrayEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeArray ? local.payload.array : nullptr;
}
APS5_EXPORT("nM5XqdeXFPw", _ZN3sce4Json5Value10referArrayEv_nid_no_patch);

Object* APS5_VABI _ZN3sce4Json5Value11referObjectEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeObject ? local.payload.object : nullptr;
}
APS5_EXPORT("-NxEk7XLkDY", _ZN3sce4Json5Value11referObjectEv_nid_no_patch);

std::int64_t* APS5_VABI _ZN3sce4Json5Value12referIntegerEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeInteger || local.type == TypeUInteger ? PayloadAddress<std::int64_t>(self) : nullptr;
}
APS5_EXPORT("R0ac5QOdlpo", _ZN3sce4Json5Value12referIntegerEv_nid_no_patch);

std::uint64_t* APS5_VABI _ZN3sce4Json5Value13referUIntegerEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeUInteger || local.type == TypeInteger ? PayloadAddress<std::uint64_t>(self) : nullptr;
}
APS5_EXPORT("Nx5tez4siL4", _ZN3sce4Json5Value13referUIntegerEv_nid_no_patch);

double* APS5_VABI _ZN3sce4Json5Value9referRealEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeReal ? PayloadAddress<double>(self) : nullptr;
}
APS5_EXPORT("t7UEJrhojhk", _ZN3sce4Json5Value9referRealEv_nid_no_patch);

bool* APS5_VABI _ZN3sce4Json5Value12referBooleanEv_nid_no_patch(Value* self) {
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeBoolean ? PayloadAddress<bool>(self) : nullptr;
}
APS5_EXPORT("QxjfcfBhEdc", _ZN3sce4Json5Value12referBooleanEv_nid_no_patch);

Value* APS5_VABI _ZN3sce4Json5Value10referValueEm_nid_no_patch(Value* self, std::size_t index) {
    return const_cast<Value*>(ValueAt(self, index, __func__));
}
APS5_EXPORT("gLzCc67aTbw", _ZN3sce4Json5Value10referValueEm_nid_no_patch);

Value* APS5_VABI _ZN3sce4Json5Value10referValueERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(Value* self, const String* key) {
    return const_cast<Value*>(ValueFor(self, key, __func__));
}
APS5_EXPORT("Z3mrBp7y1Lc", _ZN3sce4Json5Value10referValueERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

const String* APS5_VABI _ZNK3sce4Json5Value9getStringEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeString, __func__)) return _ZNK3sce4Json5Value9getStringEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeString ? local.payload.string : _ZN3sce4Json5Value12s_nullstringE_nid_no_patch;
}
APS5_EXPORT("epJ6x2LV0kU", _ZNK3sce4Json5Value9getStringEv_nid_no_patch);

const Array* APS5_VABI _ZNK3sce4Json5Value8getArrayEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeArray, __func__)) return _ZNK3sce4Json5Value8getArrayEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeArray ? local.payload.array : _ZN3sce4Json5Value11s_nullarrayE_nid_no_patch;
}
APS5_EXPORT("ONT8As5R1ug", _ZNK3sce4Json5Value8getArrayEv_nid_no_patch);

const Object* APS5_VABI _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeObject, __func__)) return _ZNK3sce4Json5Value9getObjectEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeObject ? local.payload.object : _ZN3sce4Json5Value12s_nullobjectE_nid_no_patch;
}
APS5_EXPORT("IlsmvBtMkak", _ZNK3sce4Json5Value9getObjectEv_nid_no_patch);

const std::int64_t* APS5_VABI _ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeInteger, __func__)) return _ZNK3sce4Json5Value10getIntegerEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeInteger || local.type == TypeUInteger ? PayloadAddress<std::int64_t>(self) : &_ZN3sce4Json5Value13s_nullintegerE_nid_no_patch;
}
APS5_EXPORT("DIxvoy7Ngvk", _ZNK3sce4Json5Value10getIntegerEv_nid_no_patch);

const std::uint64_t* APS5_VABI _ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeUInteger, __func__)) return _ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeUInteger || local.type == TypeInteger ? PayloadAddress<std::uint64_t>(self) : &_ZN3sce4Json5Value14s_nulluintegerE_nid_no_patch;
}
APS5_EXPORT("sn4HNCtNRzY", _ZNK3sce4Json5Value11getUIntegerEv_nid_no_patch);

const double* APS5_VABI _ZNK3sce4Json5Value7getRealEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeReal, __func__)) return _ZNK3sce4Json5Value7getRealEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeReal ? PayloadAddress<double>(self) : &_ZN3sce4Json5Value10s_nullrealE_nid_no_patch;
}
APS5_EXPORT("3qrge7L-AU4", _ZNK3sce4Json5Value7getRealEv_nid_no_patch);

const bool* APS5_VABI _ZNK3sce4Json5Value10getBooleanEv_nid_no_patch(const Value* self) {
    if (const Value* redirected = NullAccess(self, TypeBoolean, __func__)) return _ZNK3sce4Json5Value10getBooleanEv_nid_no_patch(redirected);
    const Value local = RequireGuestRead(self, __func__);
    return local.type == TypeBoolean ? PayloadAddress<bool>(self) : &_ZN3sce4Json5Value10s_nullboolE_nid_no_patch;
}
APS5_EXPORT("zTwZdI8AZ5Y", _ZNK3sce4Json5Value10getBooleanEv_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5Value8getValueEm_nid_no_patch(const Value* self, std::size_t index) {
    if (const Value* found = ValueAt(self, index, __func__)) return found;
    return Missing(self, __func__);
}
APS5_EXPORT("0YqYAoO-+Uo", _ZNK3sce4Json5Value8getValueEm_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5Value8getValueERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(const Value* self, const String* key) {
    if (const Value* found = ValueFor(self, key, __func__)) return found;
    return Missing(self, __func__);
}
APS5_EXPORT("1sKGLPtkdow", _ZNK3sce4Json5Value8getValueERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5ValueixEm_nid_no_patch(const Value* self, std::size_t index) {
    if (const Value* found = ValueAt(self, index, __func__)) return found;
    return Missing(self, __func__);
}
APS5_EXPORT("XlWbvieLj2M", _ZNK3sce4Json5ValueixEm_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5ValueixERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch(const Value* self, const String* key) {
    if (const Value* found = ValueFor(self, key, __func__)) return found;
    return Missing(self, __func__);
}
APS5_EXPORT("F-bQmUqmTpI", _ZNK3sce4Json5ValueixERKSbIcSt11char_traitsIcENS0_8StlAllocIcEEE_nid_no_patch);

const Value* APS5_VABI _ZNK3sce4Json5ValueixEPKc_nid_no_patch(const Value* self, const char* key) {
    (void)RequireGuestRead(self, __func__);
    const std::size_t keySize = ValidateGuestCString(key, __func__);
    if (const Value* found = ValueForGuestBytes(self, key, keySize, __func__)) return found;
    return Missing(self, __func__);
}
APS5_EXPORT("HwDt5lD9Bfo", _ZNK3sce4Json5ValueixEPKc_nid_no_patch);

int APS5_VABI _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch(InputStream* stream) {
    GuestInputStreamScope scope(stream, __func__);
    const int result = ParseQuadHex(scope.local, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("hjDFaEWCV20", _ZN3sce4Json6Parser12parseQuadHexERNS0_11InputStreamE_nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser14parseCodePointERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch(String* out, InputStream* stream) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseCodePoint(out, scope.local, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("6mTvUfQJa1I", _ZN3sce4Json6Parser14parseCodePointERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser11parseStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch(String* out, InputStream* stream) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseString(out, scope.local, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("QXUHGgXn4JA", _ZN3sce4Json6Parser11parseStringERSbIcSt11char_traitsIcENS0_8StlAllocIcEEERNS0_11InputStreamE_nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser11parseStringERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(Value* value, InputStream* stream, Value* parent) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseStringValue(value, scope.local, parent, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("bglw6PJL4nw", _ZN3sce4Json6Parser11parseStringERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser10parseArrayERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(Value* value, InputStream* stream, Value* parent) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseArray(value, scope.local, parent, 1, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("cYDA0oEX5Y4", _ZN3sce4Json6Parser10parseArrayERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(Value* value, InputStream* stream, Value* parent) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseValue(value, scope.local, parent, 0, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("vR3+bfUo-Qo", _ZN3sce4Json6Parser10parseValueERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser11parseObjectERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(Value* value, InputStream* stream, Value* parent) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseObject(value, scope.local, parent, 1, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("HwBrtLl-5IY", _ZN3sce4Json6Parser11parseObjectERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch);

bool APS5_VABI _ZN3sce4Json6Parser11parseNumberERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch(Value* value, InputStream* stream, Value* parent) {
    GuestInputStreamScope scope(stream, __func__);
    const bool result = ParseNumber(value, scope.local, parent, __func__);
    scope.Commit();
    return result;
}
APS5_EXPORT("PpR7I7RCsY0", _ZN3sce4Json6Parser11parseNumberERNS0_5ValueERNS0_11InputStreamEPS2__nid_no_patch);

int APS5_VABI _ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch(Value* value, ParserReadCallback read, void* context) {
    return Parse(value, read, context, __func__);
}
APS5_EXPORT("itqj2YmuAa8", _ZN3sce4Json6Parser5parseERNS0_5ValueEPFiRcPvES5__nid_no_patch);

int APS5_VABI _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch(Value* value, const char* text, std::size_t size) {
    if (_ZN3sce4Json11s_initparamE_nid_no_patch == nullptr) return ErrorNotInitialized;
    (void)RequireGuestRead(value, __func__);
    RequireGuestWritable(value, __func__);
    if (size > 0 && text == nullptr) RaiseGuestFault(__func__, __FILE__, __LINE__);
    BufferReader reader {text, 0, size, __func__, {}, 0, 0, 0};
    return Parse(value, ReadBuffer, &reader, __func__, true);
}
APS5_EXPORT("S5JxQnoGF3E", _ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm_nid_no_patch);

int APS5_VABI _ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch(Value* value, const char* path) {
    return ParseFile(value, path, __func__);
}
APS5_EXPORT("LB3jxppxyKU", _ZN3sce4Json6Parser5parseERNS0_5ValueEPKc_nid_no_patch);

}
